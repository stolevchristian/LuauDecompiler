-- variables captured by closures must not be reused for later locals
local function pair() return 1, 2 end
local function pair2() return 3, 4 end
local get
do
    local x, y = pair()
    get = function() return x + y end
end
local p, q = pair2()
print(get(), p, q)
local fs = {}
for i = 1, 3 do
    local a, b = pair()
    fs[i] = function() return a + b + i end
end
local c, d = pair2()
print(fs[1](), fs[3](), c, d)
local f = 1
local f = function() return f end
print(f())
