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

void testStream() {
    const std::string first = "POST /items HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}";
    const std::string second = "GET /health HTTP/1.1\r\nConnection: foo, CLOSE\r\n\r\n";
    for (std::size_t n = 0; n < first.size(); ++n) {
        assert(parseNext(first.substr(0, n)).status == ParseStatus::NeedMore);
    }
    const auto both = first + second;
    const auto result = parseNext(both);
    assert(result.status == ParseStatus::Complete && result.consumed == first.size());
    assert(result.request.body == "{}" && keepAlive(result.request));
    const auto next = parseNext(both.substr(result.consumed));
    assert(next.request.path == "/health" && !keepAlive(next.request));
    for (std::string header : {"Content-Length: -1", "Content-Length: 1048577",
                               "Content-Length: 1\r\nContent-Length: 1",
                               "Transfer-Encoding: chunked", "Bad Name: value"}) {
        assert(parseNext("POST / HTTP/1.1\r\n" + header + "\r\n\r\n").status == ParseStatus::Error);
    }
    assert(serializeResponse({409, "{}", {}}, true).starts_with("HTTP/1.1 409 Conflict\r\n"));
    assert(serializeResponse({204, "ignored", {}}).ends_with("\r\n\r\n"));
    std::cout << "[OK] Streaming, pipelining and framing\n";
}

int main() {
    testStream();
    testGetRequest();
    testPostRequest();
    testCaseInsensitiveHeaders();
    testInvalidRequest();
    testResponseSerialization();

    std::cout << "\nAll tests passed!\n";

    return 0;
}
