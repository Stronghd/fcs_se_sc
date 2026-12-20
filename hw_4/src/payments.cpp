#include "database.hpp"
#include "http.hpp"
#include "messaging.hpp"

#include <chrono>
#include <optional>
#include <thread>

namespace {
void initialize(const std::string& path) {
    Database db(path);
    db.exec("PRAGMA journal_mode = WAL");
    db.exec(R"(
        CREATE TABLE IF NOT EXISTS accounts (
            user_id TEXT PRIMARY KEY NOT NULL,
            balance INTEGER NOT NULL DEFAULT 0 CHECK (balance >= 0)
        );
        CREATE TABLE IF NOT EXISTS inbox (
            order_id INTEGER PRIMARY KEY,
            user_id TEXT NOT NULL,
            amount INTEGER NOT NULL CHECK (amount > 0),
            processed INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS inbox_pending ON inbox(order_id) WHERE processed = 0;
    )");
    db.exec(OutboxSchema);
}

std::optional<std::int64_t> readBalance(const Database& db, const std::string& user) {
    Statement select(db, "SELECT balance FROM accounts WHERE user_id = ?");
    select.bind(1, user);
    if (select.step()) {
        return select.number(0);
    }
    return std::nullopt;
}

std::int64_t topUp(const Database& db, const std::string& user, std::int64_t amount) {
    Transaction transaction(db);
    Statement update(db, "UPDATE accounts SET balance = balance + ? WHERE user_id = ? AND balance <= ?");
    update.bind(1, amount);
    update.bind(2, user);
    update.bind(3, std::numeric_limits<std::int64_t>::max() - amount);
    update.step();
    std::optional<std::int64_t> balance = readBalance(db, user);
    if (!balance) {
        throw HttpError(404, "account_not_found");
    }
    if (db.changes() == 0) {
        throw HttpError(409, "balance_overflow");
    }
    transaction.commit();
    return *balance;
}

void savePaymentRequest(const Database& db, const std::string& message) {
    Json event = Json::parse(message, nullptr, false);
    if (!event.is_object()) {
        throw InvalidMessage("invalid payment request JSON");
    }
    std::int64_t id = positiveInteger(event.value("order_id", Json{}));
    std::int64_t amount = positiveInteger(event.value("amount", Json{}));
    Json user = event.value("user_id", Json{});
    if (id == 0 || amount == 0 || !user.is_string() || !validUserId(user.get<std::string>())) {
        throw InvalidMessage("invalid payment request fields");
    }

    Statement insert(db, R"(
        INSERT INTO inbox(order_id, user_id, amount) VALUES (?, ?, ?)
        ON CONFLICT(order_id) DO NOTHING
    )");
    insert.bind(1, id);
    insert.bind(2, user.get<std::string>());
    insert.bind(3, amount);
    insert.step();
}

bool processPayment(const Database& db) {
    Transaction transaction(db);
    std::int64_t id;
    std::int64_t amount;
    std::string user;
    {
        Statement next(db, R"(
            SELECT order_id, user_id, amount FROM inbox
            WHERE processed = 0 ORDER BY order_id LIMIT 1
        )");
        if (!next.step()) {
            return false;
        }
        id = next.number(0);
        user = next.text(1);
        amount = next.number(2);
    }

    Statement debit(db, "UPDATE accounts SET balance = balance - ? WHERE user_id = ? AND balance >= ?");
    debit.bind(1, amount);
    debit.bind(2, user);
    debit.bind(3, amount);
    debit.step();

    Json result = {{"order_id", id}, {"status", "FINISHED"}};
    if (db.changes() == 0) {
        result["status"] = "CANCELLED";
        result["payment_error"] = readBalance(db, user) ? "insufficient_funds" : "account_not_found";
    }

    // Списание, отметка обработки и результат сохраняются вместе.
    Statement outbox(db, "INSERT INTO outbox(order_id, body) VALUES (?, ?)");
    outbox.bind(1, id);
    outbox.bind(2, result.dump());
    outbox.step();
    Statement done(db, "UPDATE inbox SET processed = 1 WHERE order_id = ?");
    done.bind(1, id);
    done.step();
    transaction.commit();
    return true;
}

void processInbox(const std::atomic<bool>& running, const std::string& path) {
    while (running) {
        try {
            Database db(path);
            while (running) {
                if (!processPayment(db)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                }
            }
        } catch (const std::exception& ex) {
            logError("inbox", ex);
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
}
}

int main() {
    try {
        const std::string path = setting("DB_PATH", "payments.db");
        int port = std::stoi(setting("PORT", "8082"));
        initialize(path);

        httplib::Server server;
        configureHttp(server);
        server.Post("/accounts", [&](const auto& request, auto& response) {
            std::string user = userId(request);
            Database db(path);
            Statement insert(db, "INSERT INTO accounts(user_id) VALUES (?) ON CONFLICT(user_id) DO NOTHING");
            insert.bind(1, user);
            insert.step();
            bool created = db.changes() == 1;
            send(response, {{"user_id", user}, {"balance", *readBalance(db, user)}}, created ? 201 : 200);
        });
        server.Post("/accounts/top-up", [&](const auto& request, auto& response) {
            std::string user = userId(request);
            std::int64_t amount = amountFrom(readBody(request));
            Database db(path);
            send(response, {{"user_id", user}, {"balance", topUp(db, user, amount)}});
        });
        server.Get("/accounts/balance", [&](const auto& request, auto& response) {
            std::string user = userId(request);
            Database db(path);
            std::optional<std::int64_t> balance = readBalance(db, user);
            if (!balance) {
                throw HttpError(404, "account_not_found");
            }
            send(response, {{"user_id", user}, {"balance", *balance}});
        });

        if (!server.bind_to_port("0.0.0.0", port)) {
            throw std::runtime_error("cannot bind Payments HTTP port");
        }
        std::atomic<bool> running{true};
        std::thread publisher(publishOutbox, std::cref(running), path, PaymentResults);
        std::thread consumer([&] {
            consumeQueue(running, PaymentRequests, [&](const std::string& body) {
                Database db(path);
                savePaymentRequest(db, body);
            });
        });
        std::thread worker(processInbox, std::cref(running), path);
        bool ok = server.listen_after_bind();
        running = false;
        publisher.join();
        consumer.join();
        worker.join();
        return ok ? 0 : 1;
    } catch (const std::exception& ex) {
        logError("payments", ex);
        return 1;
    }
}
