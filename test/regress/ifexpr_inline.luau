local function f(...) return select("#", ...), ... end
local c = true
print(f(1, if c then "a" else "b", 3))
local t = { if c then 1 else 2, if not c then 3 else 4 }
print(t[1], t[2])
local function g(x) return if x > 1 then "big" elseif x > 0 then "small" else "neg" end
print(g(2), g(1), g(-1))
