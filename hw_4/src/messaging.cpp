#include "messaging.hpp"

#include "database.hpp"
#include "settings.hpp"

#include <amqp.h>
#include <amqp_tcp_socket.h>

#include <chrono>
#include <memory>
#include <thread>

namespace {
constexpr amqp_channel_t channel = 1;
const timeval connectTimeout{5, 0};
const timeval idleTimeout{0, 200000};

void checkAmqp(int status, const char* operation) {
    if (status != AMQP_STATUS_OK) {
        throw std::runtime_error(std::string(operation) + ": " + amqp_error_string2(status));
    }
}

void checkAmqp(amqp_rpc_reply_t reply, const char* operation) {
    if (reply.reply_type == AMQP_RESPONSE_LIBRARY_EXCEPTION) {
        checkAmqp(reply.library_error, operation);
    }
    if (reply.reply_type != AMQP_RESPONSE_NORMAL) {
        throw std::runtime_error(std::string(operation) + ": invalid broker reply");
    }
}

class Broker {
public:
    explicit Broker(const char* queue) : queue_(amqp_cstring_bytes(queue)) {
        if (!connection_) {
            throw std::runtime_error("cannot create RabbitMQ connection");
        }
        amqp_socket_t* socket = amqp_tcp_socket_new(get());
        if (!socket) {
            throw std::runtime_error("cannot create RabbitMQ socket");
        }
        std::string host = setting("RABBITMQ_HOST", "127.0.0.1");
        std::string user = setting("RABBITMQ_USER", "market");
        std::string password = setting("RABBITMQ_PASSWORD", "market");
        int port = std::stoi(setting("RABBITMQ_PORT", "5672"));
        checkAmqp(amqp_socket_open_noblock(socket, host.c_str(), port, &connectTimeout), "connect");
        checkAmqp(amqp_set_handshake_timeout(get(), &connectTimeout), "set handshake timeout");
        checkAmqp(amqp_set_rpc_timeout(get(), &connectTimeout), "set RPC timeout");
        checkAmqp(amqp_login(get(), "/", 0, 131072, 15, AMQP_SASL_METHOD_PLAIN,
                             user.c_str(), password.c_str()), "login");
        amqp_channel_open(get(), channel);
        checkReply("open channel");
        amqp_queue_declare(get(), channel, queue_, 0, 1, 0, 0, amqp_empty_table);
        checkReply("declare queue");
    }

    void enableConfirms() {
        amqp_confirm_select(get(), channel);
        checkReply("enable publisher confirms");
    }

    void publish(const std::string& body) {
        amqp_basic_properties_t properties{};
        properties._flags = AMQP_BASIC_CONTENT_TYPE_FLAG | AMQP_BASIC_DELIVERY_MODE_FLAG;
        properties.content_type = amqp_cstring_bytes("application/json");
        properties.delivery_mode = 2;
        amqp_bytes_t bytes{body.size(), const_cast<char*>(body.data())};
        checkAmqp(amqp_basic_publish(get(), channel, amqp_empty_bytes, queue_, 1, 0,
                                     &properties, bytes), "publish");

        // Отправляем по одному сообщению и ждём подтверждения перед удалением из outbox.
        amqp_frame_t frame{};
        checkAmqp(amqp_simple_wait_frame_noblock(get(), &frame, &connectTimeout), "wait for confirm");
        if (frame.channel != channel || frame.frame_type != AMQP_FRAME_METHOD ||
            frame.payload.method.id != AMQP_BASIC_ACK_METHOD) {
            throw std::runtime_error("RabbitMQ did not confirm the message");
        }
        amqp_maybe_release_buffers(get());
    }

    void waitWhileIdle() {
        // В ожидании строк outbox соединение всё равно обрабатывает heartbeat.
        amqp_frame_t frame{};
        int status = amqp_simple_wait_frame_noblock(get(), &frame, &idleTimeout);
        if (status != AMQP_STATUS_TIMEOUT) {
            checkAmqp(status, "wait for broker");
            throw std::runtime_error("unexpected broker frame");
        }
    }

    void subscribe() {
        amqp_basic_qos(get(), channel, 0, 1, 0);
        checkReply("set prefetch");
        amqp_basic_consume(get(), channel, queue_, amqp_empty_bytes, 0, 0, 0, amqp_empty_table);
        checkReply("subscribe");
    }

    void receive(const std::function<void(const std::string&)>& handle) {
        amqp_maybe_release_buffers(get());
        amqp_envelope_t envelope{};
        amqp_rpc_reply_t reply = amqp_consume_message(get(), &envelope, &idleTimeout, 0);
        if (reply.reply_type == AMQP_RESPONSE_LIBRARY_EXCEPTION && reply.library_error == AMQP_STATUS_TIMEOUT) {
            return;
        }
        checkAmqp(reply, "consume");
        struct EnvelopeGuard {
            amqp_envelope_t& envelope;
            ~EnvelopeGuard() { amqp_destroy_envelope(&envelope); }
        } guard{envelope};

        try {
            std::string body;
            if (envelope.message.body.len > 0) {
                body.assign(static_cast<const char*>(envelope.message.body.bytes), envelope.message.body.len);
            }
            handle(body);
        } catch (const InvalidMessage& ex) {
            logError("discard invalid event", ex);
            checkAmqp(amqp_basic_reject(get(), channel, envelope.delivery_tag, 0), "reject");
            return;
        }
        checkAmqp(amqp_basic_ack(get(), channel, envelope.delivery_tag, 0), "ack");
    }

private:
    amqp_connection_state_t get() const { return connection_.get(); }
    void checkReply(const char* operation) { checkAmqp(amqp_get_rpc_reply(get()), operation); }

    std::unique_ptr<amqp_connection_state_t_, decltype(&amqp_destroy_connection)>
        connection_{amqp_new_connection(), amqp_destroy_connection};
    amqp_bytes_t queue_;
};

struct OutboxMessage {
    std::int64_t orderId = 0;
    std::string body;
};

OutboxMessage nextMessage(const Database& db) {
    Statement row(db, "SELECT order_id, body FROM outbox ORDER BY order_id LIMIT 1");
    if (row.step()) {
        return {row.number(0), row.text(1)};
    }
    return {};
}
}

void publishOutbox(const std::atomic<bool>& running, const std::string& path, const char* queue) {
    while (running) {
        try {
            Database db(path);
            Broker broker(queue);
            broker.enableConfirms();
            while (running) {
                OutboxMessage message = nextMessage(db);
                if (message.orderId == 0) {
                    broker.waitWhileIdle();
                    continue;
                }
                broker.publish(message.body);
                Statement remove(db, "DELETE FROM outbox WHERE order_id = ?");
                remove.bind(1, message.orderId);
                remove.step();
            }
        } catch (const std::exception& ex) {
            logError("outbox", ex);
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
}

void consumeQueue(const std::atomic<bool>& running, const char* queue,
                  const std::function<void(const std::string&)>& handle) {
    while (running) {
        try {
            Broker broker(queue);
            broker.subscribe();
            while (running) {
                broker.receive(handle);
            }
        } catch (const std::exception& ex) {
            logError("consumer", ex);
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
}
