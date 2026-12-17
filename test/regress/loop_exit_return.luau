-- a loop exit the compiler threads to the function's final RETURN (the jump after the loop became a RETURN)
local function f(a)
  if a then
    repeat until a
  else
    local b = `{a}`
    a = nil
  end
end
print(pcall(f), pcall(f, 1))

local function g(t, n)
  local s = 0
  if n > 0 then
    local i = 0
    repeat
      i += 1
      s += t[i]
    until i >= n
  else
    s = -1
    print("else", s)
  end
end
print(g({1, 2, 3}, 3), g({}, 0))

local function h(t)
  if #t > 0 then
    local i = 1
    while true do
      if t[i] == nil then break end
      print("item", t[i])
      i += 1
    end
  else
    print("empty")
  end
end
h({4, 5})
h({})
