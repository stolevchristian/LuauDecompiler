local function scan(n, y)
    local ok = false
    for i = 1, n do
        ok = true
        if y then print(i) end
    end
    return ok
end
print(scan(2, false), scan(0, false), scan(1, true))
local flag = false
local i = 0
while i < 3 do
    i += 1
    flag = true
    if i == 10 then print("never") end
end
print(flag)
