#pragma once

#include "http.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

using Id = std::uint64_t;
struct Item {
    Id id;
    std::string name;
    std::int64_t value;
    std::uint64_t version;
};

enum class Operation { Create, Get, Replace, Patch, Delete, Increment };
struct Command {
    Operation op;
    Id id;
    std::optional<std::string> name;
    std::optional<std::int64_t> value;
    std::optional<Id> version;
};

struct Page {
    std::size_t offset = 0;
    std::size_t limit = 100;
};

class Shard {
public:
    Response handle(const Command& command);
    std::vector<Item> list(Page page) const;

private:
    std::map<Id, Item> items;
};

Response mergeList(Page page, std::vector<Item> items);
Response errorResponse(int status);
