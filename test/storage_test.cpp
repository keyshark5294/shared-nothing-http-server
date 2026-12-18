#include "router.hpp"

#include <cassert>
#include <limits>

int main() {
    std::atomic<Id> nextId{1};
    Shard shards[2];
    auto call = [&](std::string method, std::string path, std::string body = "") {
        Route work = route({method, path, {}, body}, nextId);
        if (auto* response = std::get_if<Response>(&work)) return *response;
        const auto& cmd = std::get<Command>(work);
        return shards[cmd.id % 2].handle(cmd);
    };
    assert(call("GET", "/health").status == 200);
    assert(call("PATCH", "/health").status == 405);
    assert(call("POST", "/items", "{}").status == 400);
    assert(call("POST", "/items", R"({"name":"a","value":2})").status == 201);
    assert(call("POST", "/items", R"({"name":"b","value":0})").status == 201);
    assert(call("GET", "/items/1").body == R"({"id":1,"name":"a","value":2,"version":1})");
    assert(call("PUT", "/items/1", R"({"value":3})").status == 400);
    assert(call("PUT", "/items/1", R"({"name":"x","value":4,"version":1})").status == 200);
    assert(call("PATCH", "/items/1", R"({"name":"y","version":1})").status == 409);
    assert(call("PATCH", "/items/1", R"({"value":0,"version":2})").status == 200);
    auto inc = call("POST", "/items/1/increment", R"({"delta":-1})");
    assert(inc.body == R"({"id":1,"name":"x","value":-1,"version":4})");
    assert(call("POST", "/items/1/increment", R"({"delta":-9223372036854775808})").status == 400);
    assert(call("GET", "/items/1").body == inc.body);
    assert(call("GET", "/items?limit=-1").status == 400);
    assert(call("GET", "/items?offset=18446744073709551615&limit=1").status == 400);
    Page page{1, 1};
    auto items = shards[0].list(page);
    items.push_back(shards[1].list(page).at(0));
    assert(mergeList(page, items).body == "[" + call("GET", "/items/2").body + "]");
    assert(call("DELETE", "/items/1").status == 204);
    assert(call("GET", "/items/1").status == 404);
    assert(call("DELETE", "/items/1").status == 404);
}
