-- a do-block local must not hide a global of the same name read after the block (needs -g2 names)
a = "global a"
fact = false
do
  local a, b = "local a", 2
  print(a, b)
end
print(a)

do
  local res = 1
  local function fact(n)
    if n == 0 then return res end
    return n * fact(n - 1)
  end
  print(fact(5))
end
print(fact)

-- a nested function's parameter of the same name is not a use of the local
do
  local x = 10
  print(x)
end
x = "global x"
function show(x) return x end
print(show(x), x)

-- inside a nested block and a loop
for i = 1, 2 do
  do
    local a = i * 100
    print(a)
  end
  print(a)
end

-- in a repeat body, the until condition reading the global
local n = 0
repeat
  do
    local fact = n
    n = fact + 1
  end
until fact == false and n >= 3
print(n)
