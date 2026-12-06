#pragma once

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using Json = nlohmann::json;

constexpr std::size_t maxFileSize = 5 * 1024 * 1024;
constexpr auto idPattern = R"(([1-9][0-9]{0,17}))";
constexpr auto assignmentPattern = R"(([A-Za-z0-9_-]{1,64}))";

struct ApiError {
    int status;
    Json body;
};

inline std::string environment(const char* key, const char* fallback) {
    const char* value = std::getenv(key);
    return value != nullptr && *value != '\0' ? value : fallback;
}

inline void reply(httplib::Response& response, const Json& data, int status = 200) {
    response.status = status;
    response.set_content(data.dump(), "application/json; charset=utf-8");
}

inline bool validKey(const std::string& value) {
    return !value.empty() && value.size() <= 64 &&
           value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
               std::string::npos;
}

inline bool validFilename(const std::string& filename) {
    if (filename.empty() || filename.size() > 255 || filename == "." || filename == ".." ||
        filename.find_first_of("/\\") != std::string::npos) {
        return false;
    }
    for (unsigned char character : filename) {
        if (character < 32 || character == 127) {
            return false;
        }
    }
    try {
        Json(filename).dump();
        return true;
    } catch (const Json::type_error&) {
        return false;
    }
}

struct Upload {
    std::string studentId;
    std::string assignmentId;
    httplib::MultipartFormData file;
};

inline Upload readUpload(const httplib::Request& request) {
    if (!request.is_multipart_form_data() || request.files.count("student_id") != 1 ||
        request.files.count("assignment_id") != 1 || request.files.count("file") != 1) {
        throw ApiError{400, {{"error", "Поля multipart: student_id, assignment_id, file"}}};
    }
    Upload upload{request.get_file_value("student_id").content,
                  request.get_file_value("assignment_id").content,
                  request.get_file_value("file")};
    if (!validKey(upload.studentId) || !validKey(upload.assignmentId)) {
        throw ApiError{400, {{"error", "ID должны содержать от 1 до 64 символов A–Z, a–z, 0–9, _ или -"}}};
    }
    if (!validFilename(upload.file.filename)) {
        throw ApiError{400, {{"error", "Укажите корректное имя файла"}}};
    }
    if (upload.file.content.size() > maxFileSize) {
        throw ApiError{413, {{"error", "Лимит файла — 5 МиБ"}}};
    }
    return upload;
}

inline void configureServer(httplib::Server& server) {
    server.new_task_queue = [] { return new httplib::ThreadPool(8); };
    server.set_payload_max_length(maxFileSize + 64 * 1024);
    server.set_read_timeout(8);
    server.set_error_handler([](const httplib::Request&, httplib::Response& response) {
        if (!response.body.empty()) {
            return;
        }
        if (response.status == 413) {
            reply(response, {{"error", "Лимит файла — 5 МиБ"}}, 413);
        } else if (response.status == 404) {
            reply(response, {{"error", "Маршрут не найден"}}, 404);
        } else {
            reply(response, {{"error", "Ошибка HTTP-запроса"}}, response.status);
        }
    });
    server.set_exception_handler([](const httplib::Request&, httplib::Response& response,
                                    std::exception_ptr error) {
        try {
            std::rethrow_exception(error);
        } catch (const ApiError& apiError) {
            reply(response, apiError.body, apiError.status);
        } catch (const std::exception& exception) {
            std::cerr << exception.what() << '\n';
            reply(response, {{"error", "Внутренняя ошибка сервиса"}}, 500);
        }
    });
    server.Get("/health", [](const httplib::Request&, httplib::Response& response) {
        reply(response, {{"ok", true}});
    });
}

inline void configureClient(httplib::Client& client, int readTimeout) {
    client.set_connection_timeout(1);
    client.set_read_timeout(readTimeout);
    client.set_write_timeout(2);
}

inline const httplib::Response& upstream(const httplib::Result& result, const std::string& service,
                                         bool allowNotFound = false) {
    if (!result) {
        const bool timedOut = result.error() == httplib::Error::ConnectionTimeout ||
                              result.error() == httplib::Error::Read ||
                              result.error() == httplib::Error::Write;
        throw ApiError{timedOut ? 504 : 502,
                       {{"service", service},
                        {"error", timedOut ? "Истекло время ожидания ответа" : "Сервис недоступен"}}};
    }
    if ((result->status >= 200 && result->status < 300) ||
        (allowNotFound && result->status == 404)) {
        return *result;
    }
    if (result->status == 502 || result->status == 504) {
        Json body = Json::parse(result->body, nullptr, false);
        if (body.is_object() && body.contains("service") && body.contains("error")) {
            throw ApiError{result->status, body};
        }
    }
    throw ApiError{502, {{"service", service}, {"error", "Сервис вернул ошибку"},
                         {"upstream_status", result->status}}};
}

inline Json upstreamJson(const httplib::Result& result, const std::string& service) {
    const auto& response = upstream(result, service);
    Json body = Json::parse(response.body, nullptr, false);
    if (body.is_discarded()) {
        throw ApiError{502, {{"service", service}, {"error", "Сервис вернул некорректный JSON"}}};
    }
    return body;
}

inline int listen(httplib::Server& server, const char* defaultPort) {
    int port = std::stoi(environment("PORT", defaultPort));
    std::cout << "HTTP port: " << port << std::endl;
    return server.listen(environment("BIND_HOST", "127.0.0.1"), port) ? 0 : 1;
}
