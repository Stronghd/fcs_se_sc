#include "checks.hpp"
#include "database.hpp"
#include "http.hpp"

namespace {

Json report(const Statement& row) {
    return {{"submission_id", row.numberAt(0)}, {"passed", row.numberAt(1) != 0},
            {"details", row.textAt(2)}, {"checked_at", row.textAt(3)}};
}

Json findReport(Database& database, const std::string& id) {
    const std::lock_guard<std::mutex> lock(database.mutex);
    Statement query(database, "SELECT submission_id, passed, details, checked_at "
                              "FROM reports WHERE submission_id = ?");
    query.text(1, id);
    return query.next() ? report(query) : Json(nullptr);
}

}  // namespace

int main() {
    try {
        Database database(environment("DB_PATH", "analyze.sqlite"));
        database.execute(R"(
            CREATE TABLE IF NOT EXISTS reports (
                submission_id INTEGER PRIMARY KEY,
                assignment_id TEXT NOT NULL,
                passed INTEGER NOT NULL CHECK (passed IN (0, 1)),
                details TEXT NOT NULL,
                checked_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
            );
            CREATE INDEX IF NOT EXISTS reports_by_assignment ON reports(assignment_id, submission_id);
        )");

        const std::string storeUrl = environment("STORE_URL", "http://127.0.0.1:8081");
        httplib::Server server;
        configureServer(server);

        server.Put(std::string("/reports/") + idPattern,
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::string id = request.matches[1];
            const Json existing = findReport(database, id);
            if (!existing.is_null()) {
                reply(response, existing);
                return;
            }

            httplib::Client store(storeUrl);
            configureClient(store, 2);
            const std::string path = "/submissions/" + id;
            const auto metadata = store.Get(path);
            if (upstream(metadata, "store", true).status == 404) {
                reply(response, {{"error", "Сдача не найдена"}}, 404);
                return;
            }
            const Json submission = upstreamJson(metadata, "store");
            const auto artifact = store.Get(path + "/artifact");
            const auto& file = upstream(artifact, "store").body;
            const CheckResult result = checkArtifact(submission.at("filename"), file);

            {
                const std::lock_guard<std::mutex> lock(database.mutex);
                Statement insert(database, R"(
                    INSERT INTO reports(submission_id, assignment_id, passed, details)
                    VALUES (?, ?, ?, ?) ON CONFLICT(submission_id) DO NOTHING
                )");
                insert.text(1, id);
                insert.text(2, submission.at("assignment_id"));
                insert.number(3, result.passed);
                insert.text(4, result.message);
                insert.next();
            }
            reply(response, findReport(database, id));
        });

        server.Get(std::string("/reports/") + idPattern,
                   [&](const httplib::Request& request, httplib::Response& response) {
            const Json saved = findReport(database, request.matches[1]);
            if (saved.is_null()) {
                reply(response, {{"error", "Отчёт не найден"}}, 404);
                return;
            }
            reply(response, saved);
        });

        server.Get(std::string("/assignments/") + assignmentPattern + "/reports",
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::lock_guard<std::mutex> lock(database.mutex);
            Statement query(database, R"(
                SELECT submission_id, passed, details, checked_at FROM reports
                WHERE assignment_id = ? ORDER BY submission_id
            )");
            query.text(1, request.matches[1]);
            Json reports = Json::array();
            while (query.next()) {
                reports.push_back(report(query));
            }
            reply(response, reports);
        });

        return listen(server, "8082");
    } catch (const std::exception& exception) {
        std::cerr << "Analyze: " << exception.what() << '\n';
        return 1;
    }
}
