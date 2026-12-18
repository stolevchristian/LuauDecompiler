-- FORNPREP whose exit jump was threaded past the instruction after the loop (a jump or a copied RETURN)
local function a(b)
    local res = 0
    if b then
        for i = 1, 100 do
            res += i
        end
    else
        res += 100000
    end
    return res
end
print(a(true), a(false))

local function c(b, n)
    local res = 0
    if b then
        for i = 1, n do
            res += i
        end
    else
        res -= 1
    end
    res *= 2
    print("after", res)
    return res
end
print(c(true, 10))
print(c(true, 0))
print(c(false, 3))

local function d(b, n)
    local res = {}
    if b then
        for i = n, 1, -1 do
            table.insert(res, i)
        end
    elseif n > 2 then
        for i = 1, n do
            table.insert(res, -i)
        end
    else
        res = nil
    end
    return res and table.concat(res, ",")
end
print(d(true, 4), d(false, 4), d(false, 1), d(true, 0))
