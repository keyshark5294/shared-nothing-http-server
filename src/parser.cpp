#include "http.hpp"

#include <sstream>
#include <stdexcept>
#include <algorithm>
#include <cctype>
#include <limits>

namespace {

// Удаляем пробелы и табуляции по краям строки
std::string trim(const std::string& value) {
    const std::string whitespace = " \t";

    const std::size_t first = value.find_first_not_of(whitespace);

    if (first == std::string::npos) {
        return "";
    }

    const std::size_t last = value.find_last_not_of(whitespace);

    return value.substr(first, last - first + 1);
}

// Преобразуем имя заголовка к нижнему регистру
std::string toLower(std::string value) {
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        }
    );

    return value;
}

bool isToken(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char ch) {
        return std::isalnum(ch) || std::string_view("!#$%&'*+-.^_~|`").find(ch) != std::string_view::npos;
    });
}

constexpr std::size_t maxHeaders = 16 * 1024;
constexpr std::size_t maxBody = 1024 * 1024;

ParseResult parseFrame(std::string_view raw) {
    Request request;
    const auto headerEnd = raw.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos) {
        if (raw.size() >= maxHeaders || raw.find("\n\n") != std::string_view::npos) {
            return {ParseStatus::Error};
        }
        return {ParseStatus::NeedMore};
    }
    if (headerEnd + 4 > maxHeaders) {
        return {ParseStatus::Error};
    }

    // 2. Получаем строку запроса
    std::istringstream stream{std::string(raw.substr(0, headerEnd))};

    std::string requestLine;

    if (!std::getline(stream, requestLine)) {
        throw std::runtime_error("Invalid HTTP request: empty request line");
    }

    if (!requestLine.empty() && requestLine.back() == '\r') {
        requestLine.pop_back();
    }

    // 3. Разбираем METHOD PATH VERSION
    std::string version;
    std::string extra;

    std::istringstream requestLineStream(requestLine);

    if (!(requestLineStream >> request.method >> request.path >> version) ||
        (requestLineStream >> extra)) {
        throw std::runtime_error("Invalid HTTP request line");
    }

    if (version != "HTTP/1.1" || !isToken(request.method) || !request.path.starts_with('/')) {
        throw std::runtime_error("Unsupported HTTP version");
    }

    // 4. Разбираем заголовки
    std::string line;

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        const std::size_t colon = line.find(':');

        if (colon == std::string::npos || colon == 0) {
            throw std::runtime_error("Invalid HTTP header");
        }

        std::string name = toLower(line.substr(0, colon));
        std::string value = trim(line.substr(colon + 1));

        if (!isToken(name) || std::any_of(value.begin(), value.end(), [](unsigned char ch) {
                return (ch < 32 && ch != '\t') || ch == 127;
            })) {
            throw std::runtime_error("Invalid HTTP header");
        }

        if (request.headers.count(name) != 0) {
            throw std::runtime_error("Duplicate HTTP header");
        }

        request.headers[name] = value;
    }

    // 5. Пока не поддерживаем chunked encoding
    if (request.headers.count("transfer-encoding") != 0) {
        throw std::runtime_error("Transfer-Encoding is not supported");
    }

    // 6. Определяем размер тела
    std::size_t contentLength = 0;

    if (request.headers.count("content-length") != 0) {
        const std::string& value = request.headers.at("content-length");

        if (value.empty()) {
            throw std::runtime_error("Invalid Content-Length");
        }

        std::size_t parsedLength = 0;

        for (char c : value) {
            if (c < '0' || c > '9') {
                throw std::runtime_error("Invalid Content-Length");
            }

            const std::size_t digit = static_cast<std::size_t>(c - '0');

            if (parsedLength >
                (std::numeric_limits<std::size_t>::max() - digit) / 10) {
                throw std::runtime_error("Content-Length is too large");
            }

            parsedLength = parsedLength * 10 + digit;
        }

        contentLength = parsedLength;
    }

    // 7. Получаем тело запроса
    const std::size_t bodyStart = headerEnd + 4;
    const std::size_t availableBodySize = raw.size() - bodyStart;

    if (contentLength > maxBody) {
        return {ParseStatus::Error};
    }
    if (availableBodySize < contentLength) {
        return {ParseStatus::NeedMore};
    }

    request.body = raw.substr(bodyStart, contentLength);
    return {ParseStatus::Complete, std::move(request), bodyStart + contentLength};
}

} // namespace

ParseResult parseNext(std::string_view raw) {
    try {
        return parseFrame(raw);
    } catch (const std::runtime_error&) {
        return {ParseStatus::Error};
    }
}

Request parseRequest(const std::string& raw) {
    auto result = parseNext(raw);
    if (result.status != ParseStatus::Complete || result.consumed != raw.size()) {
        throw std::runtime_error("Expected exactly one complete HTTP request");
    }
    return std::move(result.request);
}

bool keepAlive(const Request& request) {
    auto it = request.headers.find("connection");
    if (it == request.headers.end()) {
        return true;
    }
    std::istringstream tokens(it->second);
    std::string token;
    while (std::getline(tokens, token, ',')) {
        if (toLower(trim(token)) == "close") {
            return false;
        }
    }
    return true;
}

// Формирование HTTP-ответа
std::string serializeResponse(const Response& response, bool persistent) {
    std::ostringstream result;

    std::string reason;

    switch (response.status) {
        case 200: reason = "OK"; break;
        case 201: reason = "Created"; break;
        case 204: reason = "No Content"; break;
        case 400: reason = "Bad Request"; break;
        case 404: reason = "Not Found"; break;
        case 405: reason = "Method Not Allowed"; break;
        case 409: reason = "Conflict"; break;
        case 500: reason = "Internal Server Error"; break;
        default: reason = "Unknown"; break;
    }

    result << "HTTP/1.1 "
           << response.status << " "
           << reason << "\r\n";

    for (const auto& header : response.headers) {
        const std::string name = toLower(header.first);

        if (name == "content-length" || name == "connection" || name == "content-type") {
            continue;
        }

        result << header.first << ": "
               << header.second << "\r\n";
    }

    if (response.status != 204) {
        result << "Content-Type: application/json\r\n";
        result << "Content-Length: " << response.body.size() << "\r\n";
    }
    result << "Connection: " << (persistent ? "keep-alive" : "close") << "\r\n\r\n";
    if (response.status != 204) {
        result << response.body;
    }
    return result.str();
}
