#pragma once

#include "settings.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <stdexcept>

using Json = nlohmann::json;

struct HttpError : std::runtime_error {
    HttpError(int status, const char* message) : std::runtime_error(message), status(status) {}
    int status;
};

inline void send(httplib::Response& response, const Json& body, int status = 200) {
    response.status = status;
    response.set_content(body.dump(), "application/json");
}

inline void configureHttp(httplib::Server& server) {
    server.new_task_queue = [] { return new httplib::ThreadPool(8); };
    server.set_payload_max_length(16 * 1024);
    server.set_exception_handler([](const auto&, auto& response, std::exception_ptr error) {
        try {
            std::rethrow_exception(error);
        } catch (const HttpError& ex) {
            send(response, {{"error", ex.what()}}, ex.status);
        } catch (const std::exception& ex) {
            logError("HTTP", ex);
            send(response, {{"error", "internal_error"}}, 500);
        } catch (...) {
            send(response, {{"error", "internal_error"}}, 500);
        }
    });
    server.Get("/health", [](const auto&, auto& response) {
        send(response, {{"ok", true}});
    });
}

inline bool validUserId(const std::string& id) {
    return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
               (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
    });
}

inline std::string userId(const httplib::Request& request) {
    std::string id = request.get_header_value("X-User-Id");
    if (!validUserId(id)) {
        throw HttpError(400, "invalid_user_id");
    }
    return id;
}

inline Json readBody(const httplib::Request& request) {
    Json body = Json::parse(request.body, nullptr, false);
    if (!body.is_object()) {
        throw HttpError(400, "invalid_json");
    }
    return body;
}

inline std::int64_t positiveInteger(const Json& value) {
    if (!value.is_number_integer()) {
        return 0;
    }
    if (value.is_number_unsigned() &&
        value.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return 0;
    }
    std::int64_t number = value.get<std::int64_t>();
    return number > 0 ? number : 0;
}

inline std::int64_t amountFrom(const Json& body) {
    std::int64_t amount = positiveInteger(body.value("amount", Json{}));
    if (amount == 0) {
        throw HttpError(400, "invalid_amount");
    }
    return amount;
}

inline std::int64_t orderId(const httplib::Request& request) {
    std::string id = request.matches[1].str();
    std::int64_t value = 0;
    auto result = std::from_chars(id.data(), id.data() + id.size(), value);
    if (result.ec != std::errc{} || value <= 0) {
        throw HttpError(400, "invalid_order_id");
    }
    return value;
}
