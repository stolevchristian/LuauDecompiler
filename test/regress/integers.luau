-- integer constants need the i suffix to stay integers
local a, b = 5i, -7i
print(a, b, type(a), type(b), 0x7fffffffffffffffi, 0x8000000000000000i, type(0i))
local t = {1i, 2i, x = 3i}
print(t[1], t[2], t.x, type(t.x))
