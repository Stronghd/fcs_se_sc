#include "http.hpp"

#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>

namespace {

Json resultEntry(const Json& submission, const Json& report) {
    const std::string status = report.is_null() ? "not_analyzed" :
                               report.at("passed").get<bool>() ? "passed" : "failed";
    return {{"submission", submission}, {"status", status}, {"report", report}};
}

Json loadSubmission(httplib::Client& store, const std::string& id) {
    const auto result = store.Get("/submissions/" + id);
    if (upstream(result, "store", true).status == 404) {
        throw ApiError{404, {{"error", "Сдача не найдена"}}};
    }
    return upstreamJson(result, "store");
}

Json runAnalysis(const std::string& analyzeUrl, const Json& submission) {
    const auto id = submission.at("id").get<std::int64_t>();
    httplib::Client analyze(analyzeUrl);
    configureClient(analyze, 7);
    try {
        return upstreamJson(analyze.Put("/reports/" + std::to_string(id), std::string(),
                                        "application/json"), "analyze");
    } catch (ApiError& error) {
        error.body["submission_id"] = id;
        throw;
    }
}

}  // namespace

int main() {
    try {
        const std::string storeUrl = environment("STORE_URL", "http://127.0.0.1:8081");
        const std::string analyzeUrl = environment("ANALYZE_URL", "http://127.0.0.1:8082");
        std::ifstream pageFile(environment("PAGE_PATH", "web/index.html"));
        if (!pageFile) {
            throw std::runtime_error("Cannot open web/index.html");
        }
        const std::string page((std::istreambuf_iterator<char>(pageFile)),
                               std::istreambuf_iterator<char>());

        httplib::Server server;
        configureServer(server);
        server.Get("/", [&](const httplib::Request&, httplib::Response& response) {
            response.set_content(page, "text/html; charset=utf-8");
        });

        server.Post("/submissions", [&](const httplib::Request& request, httplib::Response& response) {
            const auto upload = readUpload(request);
            const httplib::MultipartFormDataItems fields{
                {"student_id", upload.studentId, "", ""},
                {"assignment_id", upload.assignmentId, "", ""},
                upload.file
            };
            httplib::Client store(storeUrl);
            configureClient(store, 2);
            const Json submission = upstreamJson(store.Post("/submissions", fields), "store");
            reply(response, resultEntry(submission, runAnalysis(analyzeUrl, submission)), 201);
        });

        server.Post(std::string("/submissions/") + idPattern + "/analyze",
                    [&](const httplib::Request& request, httplib::Response& response) {
            httplib::Client store(storeUrl);
            configureClient(store, 2);
            const Json submission = loadSubmission(store, request.matches[1]);
            reply(response, resultEntry(submission, runAnalysis(analyzeUrl, submission)));
        });

        server.Get(std::string("/submissions/") + idPattern + "/report",
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::string id = request.matches[1];
            httplib::Client store(storeUrl);
            configureClient(store, 2);
            const Json submission = loadSubmission(store, id);

            httplib::Client analyze(analyzeUrl);
            configureClient(analyze, 2);
            const auto result = analyze.Get("/reports/" + id);
            Json report = nullptr;
            if (upstream(result, "analyze", true).status != 404) {
                report = upstreamJson(result, "analyze");
            }
            reply(response, resultEntry(submission, report));
        });

        server.Get(std::string("/assignments/") + assignmentPattern + "/reports",
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::string assignment = request.matches[1];
            const std::string path = "/assignments/" + assignment;
            httplib::Client store(storeUrl);
            configureClient(store, 2);
            const Json submissions = upstreamJson(store.Get(path + "/submissions"), "store");

            httplib::Client analyze(analyzeUrl);
            configureClient(analyze, 2);
            const Json reports = upstreamJson(analyze.Get(path + "/reports"), "analyze");
            std::map<std::int64_t, Json> reportsById;
            for (const auto& report : reports) {
                reportsById.emplace(report.at("submission_id").get<std::int64_t>(), report);
            }

            Json items = Json::array();
            Json counts = {{"passed", 0}, {"failed", 0}, {"not_analyzed", 0}};
            for (const auto& submission : submissions) {
                const auto found = reportsById.find(submission.at("id").get<std::int64_t>());
                const Json item = resultEntry(submission, found == reportsById.end() ?
                                                          Json(nullptr) : found->second);
                const auto status = item.at("status").get<std::string>();
                counts[status] = counts[status].get<int>() + 1;
                items.push_back(item);
            }
            reply(response, {{"assignment_id", assignment}, {"total", items.size()},
                             {"counts", counts}, {"items", items}});
        });

        return listen(server, "8080");
    } catch (const std::exception& exception) {
        std::cerr << "Gateway: " << exception.what() << '\n';
        return 1;
    }
}
