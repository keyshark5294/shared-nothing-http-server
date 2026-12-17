cmake_minimum_required(VERSION 3.16)
project(shared_nothing_http_server CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_executable(parser_test test/parser_test.cpp src/parser.cpp)
add_executable(server src/main.cpp src/parser.cpp src/reactor.cpp)
target_link_libraries(server PRIVATE Threads::Threads)

target_include_directories(parser_test PRIVATE src)
