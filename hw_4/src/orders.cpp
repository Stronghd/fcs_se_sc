#include "database.hpp"
#include "http.hpp"
#include "messaging.hpp"

#include <thread>

namespace {
void initialize(const std::string& path) {
    Database db(path);
    db.exec("PRAGMA journal_mode = WAL");
    db.exec(R"(
        CREATE TABLE IF NOT EXISTS orders (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id TEXT NOT NULL,
            amount INTEGER NOT NULL CHECK (amount > 0),
            description TEXT NOT NULL,
            status TEXT NOT NULL DEFAULT 'NEW' CHECK (status IN ('NEW', 'FINISHED', 'CANCELLED')),
            payment_error TEXT
        );
        CREATE INDEX IF NOT EXISTS orders_by_user ON orders(user_id, id);
    )");
    db.exec(OutboxSchema);
}

std::int64_t createOrder(const Database& db, const std::string& user, std::int64_t amount,
                         const std::string& description) {
    Transaction transaction(db);
    Statement insert(db, "INSERT INTO orders(user_id, amount, description) VALUES (?, ?, ?)");
    insert.bind(1, user);
    insert.bind(2, amount);
    insert.bind(3, description);
    insert.step();
    std::int64_t id = db.lastId();

    Json event = {{"order_id", id}, {"user_id", user}, {"amount", amount}};
    Statement outbox(db, "INSERT INTO outbox(order_id, body) VALUES (?, ?)");
    outbox.bind(1, id);
    outbox.bind(2, event.dump());
    outbox.step();
    transaction.commit();
    return id;
}

Json orderJson(const Statement& row) {
    Json order = {{"id", row.number(0)}, {"user_id", row.text(1)}, {"amount", row.number(2)},
                  {"description", row.text(3)}, {"status", row.text(4)}};
    std::string error = row.text(5);
    if (!error.empty()) {
        order["payment_error"] = error;
    }
    return order;
}

void applyPayment(const Database& db, const std::string& message) {
    Json event = Json::parse(message, nullptr, false);
    if (!event.is_object()) {
        throw InvalidMessage("invalid payment result JSON");
    }
    std::int64_t id = positiveInteger(event.value("order_id", Json{}));
    Json status = event.value("status", Json{});
    Json error = event.value("payment_error", Json{});
    bool success = status == "FINISHED" && error.is_null();
    bool failure = status == "CANCELLED" && (error == "account_not_found" || error == "insufficient_funds");
    if (id == 0 || (!success && !failure)) {
        throw InvalidMessage("invalid payment result fields");
    }

    Statement update(db, R"(
        UPDATE orders SET status = ?, payment_error = NULLIF(?, '')
        WHERE id = ? AND status = 'NEW'
    )");
    update.bind(1, status.get<std::string>());
    update.bind(2, failure ? error.get<std::string>() : std::string{});
    update.bind(3, id);
    update.step();
}
}

int main() {
    try {
        const std::string path = setting("DB_PATH", "orders.db");
        int port = std::stoi(setting("PORT", "8081"));
        initialize(path);

        httplib::Server server;
        configureHttp(server);
        server.Post("/orders", [&](const auto& request, auto& response) {
            std::string user = userId(request);
            Json body = readBody(request);
            std::int64_t amount = amountFrom(body);
            Json field = body.value("description", Json{});
            if (!field.is_string()) {
                throw HttpError(400, "invalid_description");
            }
            std::string description = field.get<std::string>();
            if (description.empty() || description.size() > 500) {
                throw HttpError(400, "invalid_description");
            }

            Database db(path);
            std::int64_t id = createOrder(db, user, amount, description);
            response.set_header("Location", "/orders/" + std::to_string(id));
            send(response, {{"id", id}, {"user_id", user}, {"amount", amount},
                            {"description", description}, {"status", "NEW"}}, 201);
        });
        server.Get("/orders", [&](const auto& request, auto& response) {
            std::string user = userId(request);
            Database db(path);
            Statement rows(db, R"(
                SELECT id, user_id, amount, description, status, payment_error
                FROM orders WHERE user_id = ? ORDER BY id DESC
            )");
            rows.bind(1, user);
            Json orders = Json::array();
            while (rows.step()) {
                orders.push_back(orderJson(rows));
            }
            send(response, orders);
        });
        server.Get(R"(/orders/(\d+))", [&](const auto& request, auto& response) {
            std::string user = userId(request);
            std::int64_t id = orderId(request);
            Database db(path);
            Statement row(db, R"(
                SELECT id, user_id, amount, description, status, payment_error
                FROM orders WHERE id = ? AND user_id = ?
            )");
            row.bind(1, id);
            row.bind(2, user);
            if (!row.step()) {
                throw HttpError(404, "order_not_found");
            }
            send(response, orderJson(row));
        });

        if (!server.bind_to_port("0.0.0.0", port)) {
            throw std::runtime_error("cannot bind Orders HTTP port");
        }
        std::atomic<bool> running{true};
        std::thread publisher(publishOutbox, std::cref(running), path, PaymentRequests);
        std::thread consumer([&] {
            consumeQueue(running, PaymentResults, [&](const std::string& body) {
                Database db(path);
                applyPayment(db, body);
            });
        });
        bool ok = server.listen_after_bind();
        running = false;
        publisher.join();
        consumer.join();
        return ok ? 0 : 1;
    } catch (const std::exception& ex) {
        logError("orders", ex);
        return 1;
    }
}
