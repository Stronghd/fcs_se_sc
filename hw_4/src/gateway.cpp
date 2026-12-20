#include "http.hpp"

namespace {
void forward(const std::string& target, const httplib::Request& request, httplib::Response& response) {
    httplib::Client upstream(target);
    upstream.set_connection_timeout(2);
    upstream.set_read_timeout(10);
    httplib::Headers headers;
    if (request.has_header("X-User-Id")) {
        headers.emplace("X-User-Id", request.get_header_value("X-User-Id"));
    }

    httplib::Result result = request.method == "POST"
        ? upstream.Post(request.path, headers, request.body, request.get_header_value("Content-Type"))
        : upstream.Get(request.path, headers);
    if (!result) {
        send(response, {{"error", "service_unavailable"}}, 502);
        return;
    }

    response.status = result->status;
    if (result->has_header("Location")) {
        response.set_header("Location", result->get_header_value("Location"));
    }
    response.set_content(result->body, result->get_header_value("Content-Type"));
}
}

int main() {
    try {
        const std::string orders = setting("ORDERS_URL", "http://127.0.0.1:8081");
        const std::string payments = setting("PAYMENTS_URL", "http://127.0.0.1:8082");
        int port = std::stoi(setting("PORT", "8080"));
        httplib::Server server;
        configureHttp(server);

        auto toOrders = [&](const auto& request, auto& response) { forward(orders, request, response); };
        auto toPayments = [&](const auto& request, auto& response) { forward(payments, request, response); };
        server.Post("/orders", toOrders);
        server.Get("/orders", toOrders);
        server.Get(R"(/orders/(\d+))", toOrders);
        server.Post("/accounts", toPayments);
        server.Post("/accounts/top-up", toPayments);
        server.Get("/accounts/balance", toPayments);

        if (!server.listen("0.0.0.0", port)) {
            throw std::runtime_error("cannot listen on Gateway HTTP port");
        }
        return 0;
    } catch (const std::exception& ex) {
        logError("gateway", ex);
        return 1;
    }
}
