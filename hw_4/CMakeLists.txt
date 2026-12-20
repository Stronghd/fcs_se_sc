cmake_minimum_required(VERSION 3.20)
project(vyshmarket LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json REQUIRED)
pkg_check_modules(HTTP REQUIRED IMPORTED_TARGET cpp-httplib)
pkg_check_modules(RABBITMQ REQUIRED IMPORTED_TARGET librabbitmq)
pkg_check_modules(SQLITE REQUIRED IMPORTED_TARGET sqlite3)

add_library(messaging src/messaging.cpp)
target_link_libraries(messaging PRIVATE PkgConfig::RABBITMQ PkgConfig::SQLITE Threads::Threads)
target_compile_options(messaging PRIVATE -Wall -Wextra -Wpedantic)

foreach(service gateway orders payments)
    add_executable(${service} src/${service}.cpp)
    target_link_libraries(${service} PRIVATE PkgConfig::HTTP nlohmann_json::nlohmann_json Threads::Threads)
    target_compile_options(${service} PRIVATE -Wall -Wextra -Wpedantic)
endforeach()

target_link_libraries(orders PRIVATE messaging PkgConfig::SQLITE)
target_link_libraries(payments PRIVATE messaging PkgConfig::SQLITE)
