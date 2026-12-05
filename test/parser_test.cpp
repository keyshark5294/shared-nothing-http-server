#include "http.hpp"

#include <iostream>
#include <cassert>
#include <stdexcept>

void testGetRequest() {
    std::string raw =
        "GET /api/objects HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "\r\n";

    Request request = parseRequest(raw);

    assert(request.method == "GET");
    assert(request.path == "/api/objects");
    assert(request.body.empty());

    std::cout << "[OK] GET request\n";
}

void testPostRequest() {
    std::string raw =
        "POST /api/objects HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Content-Length: 12\r\n"
        "\r\n"
        "{\"id\":12345}";

    Request request = parseRequest(raw);

    assert(request.method == "POST");
    assert(request.path == "/api/objects");
    assert(request.body == "{\"id\":12345}");

    std::cout << "[OK] POST request\n";
}
void testCaseInsensitiveHeaders() {
    std::string raw =
        "POST /api HTTP/1.1\r\n"
        "hOsT: localhost\r\n"
        "content-length: 3\r\n"
        "\r\n"
        "abc";

    Request request = parseRequest(raw);

    assert(request.headers.count("host") == 1);
    assert(request.headers.count("content-length") == 1);
    assert(request.body == "abc");

    std::cout << "[OK] Case-insensitive headers\n";
}

void testInvalidRequest() {
    std::string raw =
        "GET /api HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Content-Length: 10\r\n"
        "\r\n"
        "abc";

    bool exceptionThrown = false;

    try {
        parseRequest(raw);
    }
    catch (const std::exception&) {
        exceptionThrown = true;
    }

    assert(exceptionThrown);

    std::cout << "[OK] Invalid request rejected\n";
}

void testResponseSerialization() {
    Response response;

    response.status = 200;
    response.body = "{\"message\":\"OK\"}";
    response.headers["Content-Type"] = "application/json";

    std::string raw = serializeResponse(response);

    assert(raw.find("HTTP/1.1 200 OK\r\n") == 0);
    assert(raw.find("Content-Type: application/json\r\n") != std::string::npos);
    assert(raw.find("Connection: close\r\n") != std::string::npos);

    std::cout << "[OK] Response serialization\n";
}

int main() {
    testGetRequest();
    testPostRequest();
    testCaseInsensitiveHeaders();
    testInvalidRequest();
    testResponseSerialization();

    std::cout << "\nAll tests passed!\n";

    return 0;
}