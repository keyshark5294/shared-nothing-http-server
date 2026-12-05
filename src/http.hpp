#pragma once

#include <string>
#include <map>

struct Request {
    std::string method;
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct Response {
    int status;
    std::string body;
    std::map<std::string, std::string> headers;
};

Request parseRequest(const std::string& raw);

std::string serializeResponse(const Response& response);