#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

class Database {
public:
    explicit Database(const std::string& path) {
        sqlite3* connection = nullptr;
        int result = sqlite3_open_v2(path.c_str(), &connection,
                                     SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        connection_.reset(connection);
        check(result);
        check(sqlite3_busy_timeout(get(), 5000));
        exec("PRAGMA synchronous = FULL");
    }

    sqlite3* get() const { return connection_.get(); }
    int changes() const { return sqlite3_changes(get()); }
    std::int64_t lastId() const { return sqlite3_last_insert_rowid(get()); }

    void check(int result) const {
        if (result != SQLITE_OK) {
            throw std::runtime_error(get() ? sqlite3_errmsg(get()) : sqlite3_errstr(result));
        }
    }

    void exec(const char* sql) const {
        check(sqlite3_exec(get(), sql, nullptr, nullptr, nullptr));
    }

private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection_{nullptr, sqlite3_close};
};

class Statement {
public:
    Statement(const Database& db, const char* sql) : db_(db) {
        sqlite3_stmt* statement = nullptr;
        int result = sqlite3_prepare_v2(db_.get(), sql, -1, &statement, nullptr);
        statement_.reset(statement);
        db_.check(result);
    }

    void bind(int index, std::int64_t value) {
        db_.check(sqlite3_bind_int64(statement_.get(), index, value));
    }

    void bind(int index, const std::string& value) {
        db_.check(sqlite3_bind_text(statement_.get(), index, value.data(), value.size(), SQLITE_TRANSIENT));
    }

    bool step() {
        int result = sqlite3_step(statement_.get());
        if (result == SQLITE_ROW) {
            return true;
        }
        if (result != SQLITE_DONE) {
            db_.check(result);
        }
        return false;
    }

    std::int64_t number(int column) const {
        return sqlite3_column_int64(statement_.get(), column);
    }

    std::string text(int column) const {
        const auto* value = sqlite3_column_text(statement_.get(), column);
        if (value == nullptr) {
            return {};
        }
        return {reinterpret_cast<const char*>(value),
                static_cast<std::size_t>(sqlite3_column_bytes(statement_.get(), column))};
    }

private:
    const Database& db_;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement_{nullptr, sqlite3_finalize};
};

class Transaction {
public:
    explicit Transaction(const Database& db) : db_(db) { db_.exec("BEGIN IMMEDIATE"); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    ~Transaction() {
        if (!committed_) {
            sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        }
    }

    void commit() {
        db_.exec("COMMIT");
        committed_ = true;
    }

private:
    const Database& db_;
    bool committed_ = false;
};
