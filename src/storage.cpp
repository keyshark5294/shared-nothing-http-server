#include "storage.hpp"

#include <algorithm>
#include <limits>
#include <nlohmann/json.hpp>

namespace {
using Json = nlohmann::json;
Json asJson(const Item& item) {
    return {{"id", item.id}, {"name", item.name},
            {"value", item.value}, {"version", item.version}};
}
} // namespace

Response errorResponse(int status) {
    return {status, Json{{"error", status}}.dump(), {}};
}

Response Shard::handle(const Command& cmd) {
    if (cmd.op == Operation::Create) {
        Item item{cmd.id, *cmd.name, *cmd.value, 1};
        auto [it, inserted] = items.emplace(cmd.id, std::move(item));
        if (!inserted) return errorResponse(409);
        return {201, asJson(it->second).dump(), {}};
    }

    const auto it = items.find(cmd.id);
    if (it == items.end()) return errorResponse(404);
    Item& item = it->second;
    if (cmd.op == Operation::Delete) {
        items.erase(it);
        return {204, {}, {}};
    }
    if (cmd.op == Operation::Get) return {200, asJson(item).dump(), {}};
    if (cmd.version && *cmd.version != item.version) return errorResponse(409);

    if (cmd.op == Operation::Increment) {
        const auto delta = *cmd.value;
        using Range = std::numeric_limits<std::int64_t>;
        if ((delta > 0 && item.value > Range::max() - delta) ||
            (delta < 0 && item.value < Range::min() - delta)) {
            return errorResponse(400);
        }
        item.value += delta;
    } else {
        if (cmd.name) item.name = *cmd.name;
        if (cmd.value) item.value = *cmd.value;
    }
    ++item.version;
    return {200, asJson(item).dump(), {}};
}

std::vector<Item> Shard::list(Page page) const {
    std::vector<Item> result;
    if (page.limit == 0) return result;
    const auto count = std::min(items.size(), page.offset + page.limit);
    result.reserve(count);
    for (const auto& [id, item] : items) {
        if (result.size() == count) break;
        result.push_back(item);
    }
    return result;
}

Response mergeList(Page page, std::vector<Item> items) {
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        return a.id < b.id;
    });
    Json result = Json::array();
    const auto end = std::min(items.size(), page.offset + page.limit);
    for (auto i = page.offset; i < end; ++i) result.push_back(asJson(items[i]));
    return {200, result.dump(), {}};
}
