#pragma once

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

struct CheckResult {
    bool passed;
    std::string message;
};

inline bool hasText(const std::string& text) {
    return text.find_first_not_of(" \t\r\n\f\v") != std::string::npos;
}

inline std::string extension(const std::string& filename) {
    const auto dot = filename.find_last_of('.');
    if (dot == std::string::npos) {
        return {};
    }
    std::string result = filename.substr(dot);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char letter) { return std::tolower(letter); });
    return result;
}

inline bool isCpp(const std::string& suffix) {
    return suffix == ".cpp" || suffix == ".cc" || suffix == ".cxx";
}

inline bool isIdentifierChar(unsigned char character) {
    return std::isalnum(character) || character == '_';
}

inline bool hasCall(const std::string& code, const std::string& name) {
    for (auto pos = code.find(name); pos != std::string::npos; pos = code.find(name, pos + 1)) {
        if (pos > 0 && isIdentifierChar(code[pos - 1])) {
            continue;
        }
        const auto next = code.find_first_not_of(" \t\r\n", pos + name.size());
        if (next != std::string::npos && code[next] == '(') {
            return true;
        }
    }
    return false;
}

inline std::string withoutCppCommentsOrLiterals(const std::string& text) {
    std::string code;
    for (std::size_t index = 0; index < text.size();) {
        if (text.compare(index, 2, "//") == 0 || text.compare(index, 2, "/*") == 0) {
            code += ' ';
            const bool lineComment = text[index + 1] == '/';
            const auto end = text.find(lineComment ? "\n" : "*/", index + 2);
            index = end == std::string::npos ? text.size() : end + (lineComment ? 1 : 2);
        } else if (text[index] == '"' || text[index] == '\'') {
            code += ' ';
            const char quote = text[index++];
            while (index < text.size()) {
                const char next = text[index++];
                if (next == '\\' && index < text.size()) {
                    ++index;
                } else if (next == quote) {
                    break;
                }
            }
        } else {
            code += text[index++];
        }
    }
    return code;
}

inline bool hasProject(const std::string& text) {
    std::string commands;
    for (std::size_t index = 0; index < text.size();) {
        if (text[index] == '#') {
            const auto end = text.find('\n', index);
            index = end == std::string::npos ? text.size() : end;
        } else {
            commands += static_cast<char>(std::tolower(static_cast<unsigned char>(text[index++])));
        }
    }
    return hasCall(commands, "project") &&
           (hasCall(commands, "add_executable") || hasCall(commands, "add_library"));
}

inline CheckResult checkZip(const std::string& bytes) {
    constexpr std::int64_t maxUnpackedBytes = 25 * 1024 * 1024;
    constexpr int maxEntries = 500;

    std::unique_ptr<archive, decltype(&archive_read_free)> zip(archive_read_new(), archive_read_free);
    if (!zip) {
        throw std::runtime_error("Cannot allocate ZIP reader");
    }
    archive_read_support_format_zip_seekable(zip.get());
    if (archive_read_open_memory(zip.get(), bytes.data(), bytes.size()) != ARCHIVE_OK) {
        return {false, "Не удалось открыть ZIP-архив"};
    }

    bool hasSource = false;
    bool hasMain = false;
    bool hasCmake = false;
    std::int64_t unpackedBytes = 0;
    int entries = 0;
    archive_entry* entry = nullptr;

    while (true) {
        const int status = archive_read_next_header(zip.get(), &entry);
        if (status == ARCHIVE_EOF) {
            break;
        }
        if (status != ARCHIVE_OK || archive_entry_is_encrypted(entry) == 1) {
            return {false, "ZIP повреждён или защищён паролем"};
        }
        const auto size = archive_entry_size(entry);
        if (++entries > maxEntries || size < 0 || size > maxUnpackedBytes - unpackedBytes) {
            return {false, "В ZIP больше 500 записей или 25 МиБ после распаковки"};
        }
        unpackedBytes += size;

        const char* path = archive_entry_pathname(entry);
        const std::string filename = path ? path : "";
        const auto slash = filename.find_last_of("/\\");
        const auto basename = filename.substr(slash == std::string::npos ? 0 : slash + 1);
        const bool source = isCpp(extension(basename));
        const bool cmake = basename == "CMakeLists.txt";
        if (archive_entry_filetype(entry) != AE_IFREG || (!source && !cmake)) {
            if (archive_read_data_skip(zip.get()) != ARCHIVE_OK) {
                return {false, "Не удалось прочитать содержимое ZIP"};
            }
            continue;
        }

        std::string content;
        char buffer[8192];
        while (true) {
            const auto count = archive_read_data(zip.get(), buffer, sizeof(buffer));
            if (count == 0) {
                break;
            }
            if (count < 0 || content.size() + count > static_cast<std::size_t>(size)) {
                return {false, "Не удалось прочитать содержимое ZIP"};
            }
            content.append(buffer, count);
        }
        if (source && hasText(content)) {
            hasSource = true;
            if (!hasMain && hasCall(withoutCppCommentsOrLiterals(content), "main")) {
                hasMain = true;
            }
        }
        if (cmake && hasProject(content)) {
            hasCmake = true;
        }
    }

    if (!hasSource) {
        return {false, "В ZIP нет непустых исходников C++"};
    }
    if (!hasMain && !hasCmake) {
        return {false, "В ZIP не найдены main(...) или цель сборки в CMakeLists.txt"};
    }
    return {true, hasMain ? "В ZIP найден исходник C++ с main(...)"
                          : "В ZIP найдены исходник C++ и цель сборки в CMakeLists.txt"};
}

inline CheckResult checkArtifact(const std::string& filename, const std::string& bytes) {
    if (bytes.empty()) {
        return {false, "Файл пустой"};
    }
    const auto suffix = extension(filename);
    if (suffix == ".zip") {
        return checkZip(bytes);
    }
    if (!isCpp(suffix)) {
        return {false, "Поддерживаются файлы .cpp, .cc, .cxx и .zip"};
    }
    if (!hasCall(withoutCppCommentsOrLiterals(bytes), "main")) {
        return {false, "В исходнике не найдено main(...)"};
    }
    return {true, "В исходнике найдена точка входа main(...)"};
}
