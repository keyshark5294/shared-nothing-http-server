#include "router.hpp"

#include <charconv>
#include <limits>
#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;

template<typename T>
bool number(std::string_view text, T& result) {
    if (text.empty()) return false;
    auto end = text.data() + text.size();
    auto [ptr, ec] = std::from_chars(text.data(), end, result);
    return ec == std::errc{} && ptr == end;
}

Route listRoute(std::string_view query) {
    Page page;
    bool offsetSeen = false;
    bool limitSeen = false;
    while (!query.empty()) {
        auto sep = query.find('&');
        auto part = query.substr(0, sep);
        if (part.starts_with("offset=") && !offsetSeen) {
            if (!number(part.substr(7), page.offset)) return errorResponse(400);
            offsetSeen = true;
        } else if (part.starts_with("limit=") && !limitSeen) {
            if (!number(part.substr(6), page.limit)) return errorResponse(400);
            limitSeen = true;
        } else {
            return errorResponse(400);
        }
        if (sep == query.npos) break;
        query.remove_prefix(sep + 1);
    }
    if (page.offset > std::numeric_limits<std::size_t>::max() - page.limit) {
        return errorResponse(400);
    }
    return page;
}

bool signedInteger(const Json& value) {
    if (!value.is_number_integer()) return false;
    return !value.is_number_unsigned() ||
           value.get<Id>() <= static_cast<Id>(std::numeric_limits<std::int64_t>::max());
}

bool fields(const std::string& body, Command& cmd) {
    // All supported request bodies are flat objects.
    auto checkDepth = [](int depth, Json::parse_event_t, Json&) {
        if (depth > 2) throw std::invalid_argument("nested JSON");
        return true;
    };
    Json data;
    try {
        data = Json::parse(body, checkDepth, false);
    } catch (const std::invalid_argument&) {
        return false;
    }
    if (!data.is_object()) return false;
    if (cmd.op == Operation::Increment) {
        if (!data.contains("delta") || !signedInteger(data["delta"])) return false;
        cmd.value = data["delta"].get<std::int64_t>();
        return true;
    }
    if (data.contains("name")) {
        if (!data["name"].is_string()) return false;
        cmd.name = data["name"].get<std::string>();
    }
    if (data.contains("value")) {
        if (!signedInteger(data["value"])) return false;
        cmd.value = data["value"].get<std::int64_t>();
    }
    if (cmd.op != Operation::Create && data.contains("version")) {
        if (!data["version"].is_number_unsigned()) return false;
        cmd.version = data["version"].get<Id>();
    }
    if (cmd.op == Operation::Patch) return cmd.name || cmd.value;
    return cmd.name && cmd.value;
}
} // namespace

Route route(const Request& request, std::atomic<Id>& nextId) {
    std::string_view path = request.path;
    const auto question = path.find('?');
    const auto query = question == path.npos ? std::string_view{} : path.substr(question + 1);
    path = path.substr(0, question);
    const auto& method = request.method;
    if (path == "/health") {
        if (method != "GET") return errorResponse(405);
        return Response{200, R"({"status":"ok"})", {}};
    }

    Command cmd{};
    if (path == "/items") {
        if (method == "GET") return listRoute(query);
        if (method != "POST") return errorResponse(405);
        cmd.op = Operation::Create;
    } else {
        if (!path.starts_with("/items/")) return errorResponse(404);
        path.remove_prefix(7);
        const auto slash = path.find('/');
        if (!number(path.substr(0, slash), cmd.id) || !cmd.id) return errorResponse(404);
        if (slash != path.npos) {
            if (path.substr(slash) != "/increment") return errorResponse(404);
            if (method != "POST") return errorResponse(405);
            cmd.op = Operation::Increment;
        } else if (method == "GET") {
            cmd.op = Operation::Get;
            return cmd;
        } else if (method == "DELETE") {
            cmd.op = Operation::Delete;
            return cmd;
        } else if (method == "PUT") {
            cmd.op = Operation::Replace;
        } else if (method == "PATCH") {
            cmd.op = Operation::Patch;
        } else {
            return errorResponse(405);
        }
    }

    if (!fields(request.body, cmd)) return errorResponse(400);
    if (cmd.op == Operation::Create) {
        cmd.id = nextId.fetch_add(1, std::memory_order_relaxed);
    }
    return cmd;
}
