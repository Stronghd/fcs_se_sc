cmake_minimum_required(VERSION 3.20)
project(vyshbuild LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(HTTPLIB REQUIRED IMPORTED_TARGET cpp-httplib)
find_package(nlohmann_json REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(LibArchive REQUIRED)

foreach(service store analyze gateway)
    add_executable(${service} src/${service}.cpp)
    target_link_libraries(${service} PRIVATE PkgConfig::HTTPLIB nlohmann_json::nlohmann_json)
    target_compile_options(${service} PRIVATE -Wall -Wextra -Wpedantic)
endforeach()

target_link_libraries(store PRIVATE SQLite::SQLite3)
target_link_libraries(analyze PRIVATE SQLite::SQLite3 LibArchive::LibArchive)
