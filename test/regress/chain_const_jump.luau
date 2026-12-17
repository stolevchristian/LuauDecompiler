-- `or nil` / `and false` in conditions compile to a plain JUMP that ends the condition chain
local function h(a, b, c, d, e)
    while (a >= b or c or (d and e) or nil) do return 1 end
    return 0
end
print(h(2, 1), h(1, 2, "a"), h(1, 2, nil, 1, "x"), h(1, 2, nil, nil, "x"), h(1, 2, nil, 1, nil))
local function g(a, b, c)
    if a and b or c or nil then return "yes" end
    return "no"
end
print(g(1, 1), g(1, nil), g(nil, nil, 1), g(nil, nil, nil))
local function k(a, y, n)
    local out = {}
    if a then else out[#out + 1] = "else" end
    if a and false then out[#out + 1] = "never" end
    for i = 1, n do
        if i == y then
            if a then else break end
        end
        out[#out + 1] = i
    end
    return table.concat(out, ",")
end
print(k(true, 2, 3), k(false, 2, 3), k(nil, 5, 3))
