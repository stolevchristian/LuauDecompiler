-- a call must be evaluated exactly once
local calls = 0
local function f() calls += 1 return calls end
local function g(z)
    local x = f()
    return z or x
end
print(g(nil), g(7), calls)
local function h(z)
    local x = f()
    return z and x
end
print(h(true), h(false), calls)
