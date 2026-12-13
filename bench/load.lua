-- Fresh server with a preloaded range of ids. Four wrk threads.
local worker = 0
function setup(thread)
    thread:set("lane", worker)
    worker = worker + 1
end

local step, deleted = 0, 0
local profile = os.getenv("PROFILE") or "A"
local headers = {["Content-Type"] = "application/json"}
local create = wrk.format("POST", "/items", headers, '{"name":"load","value":0}')
local health = wrk.format("GET", "/health")
local hot = wrk.format("POST", "/items/1/increment", headers, '{"delta":1}')

local function remove()
    -- Disjoint delete streams. Reserve 1..1000 for reads and updates.
    local id = 1001 + lane + 4 * deleted
    deleted = deleted + 1
    return wrk.format("DELETE", "/items/" .. id)
end

function request()
    if profile == "A" then return health end
    if profile == "D" then return hot end
    local i = step
    step = step + 1
    local path = "/items/" .. (1 + (i + lane * 37) % 1000)
    if profile == "B" then
        if i % 10 < 9 then return wrk.format("GET", path) end
        return wrk.format("PATCH", path, headers, '{"value":7}')
    end
    if profile == "C" then
        local slot = i % 10
        if slot < 5 then return create end
        if slot == 5 then return wrk.format("PUT", path, headers, '{"name":"load","value":1}') end
        if slot < 8 then return wrk.format("PATCH", path, headers, '{"value":2}') end
        return remove()
    end
    local slot = i % 10
    if slot == 0 then return health end
    if slot == 1 then return wrk.format("GET", "/items?limit=10") end
    if slot < 4 then return wrk.format("GET", path) end
    if slot < 6 then return create end
    if slot == 6 then return wrk.format("PUT", path, headers, '{"name":"load","value":1}') end
    if slot == 7 then return wrk.format("PATCH", path, headers, '{"value":2}') end
    if slot == 8 then return remove() end
    return hot
end

function done(summary, latency, requests)
    local e = summary.errors
    local errors = e.connect + e.read + e.write + e.status + e.timeout
    io.write(string.format("RESULT %d %.1f %d %d %d %d\n", summary.requests,
             summary.requests * 1e6 / summary.duration, latency:percentile(50),
             latency:percentile(99), latency:percentile(99.9), errors))
end
