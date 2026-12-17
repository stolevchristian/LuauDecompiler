-- captured-by-reference locals initialized before a loop keep their initial values
local keys = {}
local candidate = 0
local nxt = 0
local t = {5, 3, 1, 4, 2}
for k in t do
  t[k] = t[k] * 2
end
table.sort(t, function(x, y)
  if keys[x] == nil then keys[x] = nxt; nxt += 1; candidate = x end
  return x < y
end)
print(table.concat(t, ","))
local n = 10
for i = 1, 3 do
  print(i)
end
local f = function() n += 1; return n end
print(f(), f())
