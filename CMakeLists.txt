cmake_minimum_required(VERSION 3.16)
project(shared_nothing_http_server CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_path(JSON_INCLUDE_DIR nlohmann/json.hpp)
if(NOT JSON_INCLUDE_DIR)
    set(JSON_INCLUDE_DIR "${CMAKE_BINARY_DIR}/include")
    file(DOWNLOAD
        https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
        "${JSON_INCLUDE_DIR}/nlohmann/json.hpp"
        EXPECTED_HASH SHA256=9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6
        TLS_VERIFY ON TIMEOUT 60)
endif()

add_library(http src/parser.cpp src/router.cpp src/storage.cpp)
target_include_directories(http PUBLIC src)
target_include_directories(http SYSTEM PRIVATE "${JSON_INCLUDE_DIR}")
add_executable(server src/main.cpp src/reactor.cpp)
target_link_libraries(server PRIVATE http Threads::Threads)

include(CTest)
if(BUILD_TESTING)
    foreach(test_name parser_test storage_test)
        add_executable(${test_name} test/${test_name}.cpp)
        target_link_libraries(${test_name} PRIVATE http)
        target_compile_options(${test_name} PRIVATE -UNDEBUG)
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME integration COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/integration.py" $<TARGET_FILE:server>)
        add_test(NAME reactor_shutdown COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/reactor_test.py" $<TARGET_FILE:server>)
        set_tests_properties(integration reactor_shutdown PROPERTIES TIMEOUT 60)
    endif()
endif()
