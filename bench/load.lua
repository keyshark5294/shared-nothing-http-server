local profile = os.getenv("PROFILE")
local pool = {}
local counter = 0
local headers = {["Content-Type"]="application/json"}
local obj = '{"name":"load","value":0}'
local function req(m,path,body)
    return wrk.format(m,path,headers,body)
end
function init()
    if profile ~= "C" and profile ~= "E" then response = nil end
end
function response(status,headers,body)
    if status == 201 and #pool < 20000 then
        local id = body:match('"id":(%d+)')
        if id then pool[#pool+1] = id end
    end
end
function request()
    counter = counter + 1
    local path = "/items/" .. ((counter + math.floor(counter / 100)) % 100 + 1)
    if profile == "A" then return req("GET","/health") end
    if profile == "D" then return req("POST","/items/1/increment",'{"delta":1}') end
    local k = counter % 10
    if profile == "B" then
        if k == 0 then return req("PATCH",path,'{"value":7}') end
        return req("GET",path)
    end
    if profile == "E" then
        k = counter % 8
        if k == 0 then return req("GET","/health") end
        if k == 1 then return req("GET","/items?limit=10") end
        if k == 2 then return req("GET",path) end
        if k == 3 then return req("POST",path.."/increment",'{"delta":1}') end
        if k == 4 then return req("PUT",path,obj) end
        if k == 5 then return req("PATCH",path,'{"value":1}') end
        if k == 6 then return req("POST","/items",obj) end
    else
        if k < 5 then return req("POST","/items",obj) end
        if k < 7 then return req("PUT",path,obj) end
        if k == 7 then return req("PATCH",path,'{"value":1}') end
    end
    if #pool > 0 then return req("DELETE","/items/"..table.remove(pool)) end
    return req("POST","/items",obj)
end
function done(s,l,r)
    local e = s.errors
    print(string.format("DATA,%d,%.3f,%.1f,%d,%d,%d,%d,%d,%d,%d,%d",
        s.requests,s.duration/1e6,1e6*s.requests/s.duration,
        l:percentile(50),l:percentile(99),l:percentile(99.9),
        e.connect,e.read,e.write,e.timeout,e.status))
end
