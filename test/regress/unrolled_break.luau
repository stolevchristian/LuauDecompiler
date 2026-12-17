local function k(a, y)
    local out = {}
    for i = 1, 3 do
        if i == y then
            if a then else break end
        end
        out[#out + 1] = i
    end
    return table.concat(out, ",")
end
print(k(true, 2), k(false, 2), k(nil, 5), k(false, 1))
-- through a table the calls are not inlined: the unrolled body itself runs
local T = {k = k}
print(T.k(true, 2), T.k(false, 2), T.k(nil, 5), T.k(false, 1))
