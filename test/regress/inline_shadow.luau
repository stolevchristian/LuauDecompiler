-- inlined functions redeclare their debug-named locals while an earlier copy is still needed
local function f(x)
    local res = x * 2
    return res
end
print(f(3), f(5))
local function g(x)
    local res = x + 1
    local other = res * 3
    return other
end
local a = g(1)
local b = g(a)
print(a, b, g(2) + g(4))
