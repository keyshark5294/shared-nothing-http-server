#pragma once

#include <string>
#include <string_view>
#include <cstddef>
#include <map>

struct Request {
    std::string method;
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct Response {
    int status = 500;
    std::string body;
    std::map<std::string, std::string> headers;
};

enum class ParseStatus { Complete, NeedMore, Error };

struct ParseResult {
    ParseStatus status;
    Request request{};
    std::size_t consumed = 0;
};

ParseResult parseNext(std::string_view buffer);
Request parseRequest(const std::string& raw);
bool keepAlive(const Request& request);
std::string serializeResponse(const Response& response, bool keepAlive = false);
