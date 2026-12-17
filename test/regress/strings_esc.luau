local s = "a\0001b\0\0" .. "\0009" .. "\1\0012"
print(#s, s:byte(1, -1))
local nan = 0/0
local x = 5
print(x / (0/0) ~= x / (0/0), x % (0/0), 1/0, -1/0, -(0/0) ~= -(0/0))
print(math.huge, -math.huge, x ^ -2, -x ^ 2, 2 ^ 3 ^ 2)
