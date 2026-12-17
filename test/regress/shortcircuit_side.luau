-- side effects defined before a condition must still run unconditionally
local log = {}
local function f(tag) table.insert(log, tag) return tag end
local function test(a, b)
    local v = f("v")
    if a and v then
        f("body")
    end
    local w = f("w")
    if a or w then f("body2") end
    if a then
        local u = f("u")
        if b then f(u) end
    end
end
test(false, false)
test(true, false)
test(true, true)
print(table.concat(log, " "))
local k = 0
local function tick() k += 1 return k end
while true do
    local v = tick()
    if not (k < 3) then break end
    f(v)
end
print(table.concat(log, " "), k)
