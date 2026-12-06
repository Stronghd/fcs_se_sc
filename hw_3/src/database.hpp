#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>

class Database {
public:
    explicit Database(const std::string& path) {
        if (sqlite3_open(path.c_str(), &connection_) != SQLITE_OK) {
            std::string error = sqlite3_errmsg(connection_);
            sqlite3_close(connection_);
            throw std::runtime_error(error);
        }
        sqlite3_busy_timeout(connection_, 1500);
    }

    ~Database() {
        sqlite3_close(connection_);
    }

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    void execute(const char* sql) {
        if (sqlite3_exec(connection_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(connection_));
        }
    }

    sqlite3* connection() const {
        return connection_;
    }

    std::mutex mutex;

private:
    sqlite3* connection_ = nullptr;
};

class Statement {
public:
    Statement(Database& database, const char* sql) : connection_(database.connection()) {
        check(sqlite3_prepare_v2(connection_, sql, -1, &query_, nullptr));
    }

    ~Statement() {
        sqlite3_finalize(query_);
    }

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void text(int index, const std::string& value) {
        check(sqlite3_bind_text(query_, index, value.data(), value.size(), SQLITE_TRANSIENT));
    }

    void number(int index, std::int64_t value) {
        check(sqlite3_bind_int64(query_, index, value));
    }

    void blob(int index, const std::string& value) {
        check(sqlite3_bind_blob(query_, index, value.data(), value.size(), SQLITE_TRANSIENT));
    }

    bool next() {
        const int status = sqlite3_step(query_);
        if (status != SQLITE_ROW && status != SQLITE_DONE) {
            check(status);
        }
        return status == SQLITE_ROW;
    }

    std::int64_t numberAt(int column) const {
        return sqlite3_column_int64(query_, column);
    }

    std::string textAt(int column) const {
        const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(query_, column));
        return value ? std::string(value, sqlite3_column_bytes(query_, column)) : std::string();
    }

    std::string blobAt(int column) const {
        const auto* value = static_cast<const char*>(sqlite3_column_blob(query_, column));
        return value ? std::string(value, sqlite3_column_bytes(query_, column)) : std::string();
    }

private:
    void check(int status) const {
        if (status != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(connection_));
        }
    }

    sqlite3* connection_;
    sqlite3_stmt* query_ = nullptr;
};
