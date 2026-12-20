#pragma once

#include <atomic>
#include <functional>
#include <stdexcept>
#include <string>

inline constexpr char PaymentRequests[] = "payment.requests";
inline constexpr char PaymentResults[] = "payment.results";
inline constexpr char OutboxSchema[] = R"(
    CREATE TABLE IF NOT EXISTS outbox (
        order_id INTEGER PRIMARY KEY,
        body TEXT NOT NULL
    );
)";

struct InvalidMessage : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void publishOutbox(const std::atomic<bool>& running, const std::string& path, const char* queue);
void consumeQueue(const std::atomic<bool>& running, const char* queue,
                  const std::function<void(const std::string&)>& handle);
