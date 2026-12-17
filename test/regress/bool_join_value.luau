-- a value jumps to the join of a boolean materialization before the false literal is loaded
local limit = 3
local a = {false, n = 3}
for i,v in pairs(a) do print(not v or i=='n' and v==limit) end
local function t(v, i) return not v or i == 1 and v == 2 end
print(t(false, 0), t(2, 1), t(2, 0), t(3, 1))
