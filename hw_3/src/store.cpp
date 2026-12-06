#include "database.hpp"
#include "http.hpp"

namespace {

Json submission(const Statement& row) {
    return {{"id", row.numberAt(0)}, {"student_id", row.textAt(1)},
            {"assignment_id", row.textAt(2)}, {"filename", row.textAt(3)},
            {"created_at", row.textAt(4)}, {"size_bytes", row.numberAt(5)}};
}

void missingSubmission(httplib::Response& response) {
    reply(response, {{"error", "Сдача не найдена"}}, 404);
}

}  // namespace

int main() {
    try {
        Database database(environment("DB_PATH", "store.sqlite"));
        database.execute(R"(
            CREATE TABLE IF NOT EXISTS submissions (
                id INTEGER PRIMARY KEY,
                student_id TEXT NOT NULL,
                assignment_id TEXT NOT NULL,
                filename TEXT NOT NULL,
                created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
                file BLOB NOT NULL
            );
            CREATE INDEX IF NOT EXISTS submissions_by_assignment ON submissions(assignment_id, id);
        )");

        httplib::Server server;
        configureServer(server);

        server.Post("/submissions", [&](const httplib::Request& request, httplib::Response& response) {
            const auto upload = readUpload(request);
            const std::lock_guard<std::mutex> lock(database.mutex);
            Statement insert(database, R"(
                INSERT INTO submissions(student_id, assignment_id, filename, file)
                VALUES (?, ?, ?, ?)
                RETURNING id, student_id, assignment_id, filename, created_at, length(file)
            )");
            insert.text(1, upload.studentId);
            insert.text(2, upload.assignmentId);
            insert.text(3, upload.file.filename);
            insert.blob(4, upload.file.content);
            insert.next();
            const Json saved = submission(insert);
            insert.next();
            reply(response, saved, 201);
        });

        server.Get(std::string("/submissions/") + idPattern,
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::lock_guard<std::mutex> lock(database.mutex);
            Statement query(database, R"(
                SELECT id, student_id, assignment_id, filename, created_at, length(file)
                FROM submissions WHERE id = ?
            )");
            query.text(1, request.matches[1]);
            if (query.next()) {
                reply(response, submission(query));
            } else {
                missingSubmission(response);
            }
        });

        server.Get(std::string("/submissions/") + idPattern + "/artifact",
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::lock_guard<std::mutex> lock(database.mutex);
            Statement query(database, "SELECT file FROM submissions WHERE id = ?");
            query.text(1, request.matches[1]);
            if (query.next()) {
                response.set_content(query.blobAt(0), "application/octet-stream");
            } else {
                missingSubmission(response);
            }
        });

        server.Get(std::string("/assignments/") + assignmentPattern + "/submissions",
                   [&](const httplib::Request& request, httplib::Response& response) {
            const std::lock_guard<std::mutex> lock(database.mutex);
            Statement query(database, R"(
                SELECT id, student_id, assignment_id, filename, created_at, length(file)
                FROM submissions WHERE assignment_id = ? ORDER BY id
            )");
            query.text(1, request.matches[1]);
            Json submissions = Json::array();
            while (query.next()) {
                submissions.push_back(submission(query));
            }
            reply(response, submissions);
        });

        return listen(server, "8081");
    } catch (const std::exception& exception) {
        std::cerr << "Store: " << exception.what() << '\n';
        return 1;
    }
}
