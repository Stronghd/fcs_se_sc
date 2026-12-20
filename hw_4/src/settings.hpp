#pragma once

#include <cstdlib>
#include <iostream>
#include <string>

inline std::string setting(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return value ? value : fallback;
}

inline void logError(const char* operation, const std::exception& error) {
    std::cerr << operation << ": " << error.what() << '\n';
}
