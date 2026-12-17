-- value-context `and true` / `or false` must not be simplified away
local function T(...) return ... end
local t = { x = 5, z = false }
local a = t.x and true or false
local b = t.z and true or false
local c = T(true) and t.y or false
local d = t.x and true
local e = t.y or false
local f = T(nil) or false
local g = T(3) and true or "no"
print(a, b, c, d, e, f, g)
print(t.x and true, t.y or false, (t.x and true) == true)
