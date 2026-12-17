-- breaks in loops of the shapes the compiler unrolls at -O2 (when the body is cheap enough), where every
-- break becomes a jump past all copies of the body
local T = {} -- calls go through T: the compiler cannot inline them and fold the constant arguments

-- several breaks, nested ifs
local function several(a, b, y)
    local out = {}
    for i = 1, 4 do
        if i == y then
            if a then
                out[#out + 1] = "a"
            else
                break
            end
        elseif b and i > 2 then
            if b == i then break end
            out[#out + 1] = "b"
        end
        if i * 2 == y then break end
        out[#out + 1] = i
    end
    return table.concat(out, ",")
end
T.several = several
print(T.several(true, nil, 2), T.several(false, nil, 2), T.several(nil, 3, 9), T.several(nil, 4, 9), T.several(true, 4, 6), T.several(nil, nil, 4))

-- values computed in the loop are live after it
local function live(t, stop)
    local sum, last = 0, nil
    for i = 1, 3 do
        local v = t[i]
        if v == stop then
            last = i
            break
        end
        sum = sum + v
        last = v
    end
    return sum, last
end
T.live = live
print(T.live({1, 2, 3}, 2))
print(T.live({1, 2, 3}, 9))
print(T.live({5, 6, 7}, 5))

-- unrolled loop inside another (real) loop: break leaves only the inner one
local function outer(rows, lim)
    local res = {}
    for r = 1, #rows do
        local row = rows[r]
        for c = 1, 3 do
            if row[c] > lim then break end
            res[#res + 1] = row[c]
        end
        res[#res + 1] = "|"
    end
    return table.concat(res, " ")
end
T.outer = outer
print(T.outer({{1, 2, 3}, {4, 9, 1}, {9, 1, 1}}, 5))

-- an inner unrolled loop whose body continues or breaks the outer loop through flags
local function mixed(rows)
    local res = {}
    for r = 1, #rows do
        local row = rows[r]
        local skip = false
        for c = 1, 2 do
            if row[c] == 0 then
                skip = true
                break
            end
            if row[c] < 0 then
                return "neg at " .. r
            end
        end
        if not skip then
            res[#res + 1] = row[1] + row[2]
        end
    end
    return table.concat(res, ",")
end
T.mixed = mixed
print(T.mixed({{1, 2}, {0, 5}, {3, 4}}), T.mixed({{1, 2}, {3, -1}}))

-- break after a side effect in a nested condition
local function side(f)
    local n = 0
    for i = 1, 3 do
        n = n + 1
        if f(i) then
            if i ~= 2 then
                break
            end
            n = n + 10
        end
    end
    return n
end
T.side = side
print(T.side(function(i) return i == 2 end), T.side(function(i) return i == 1 end), T.side(function() return false end), T.side(function(i) return i >= 2 end))

-- while loop inside the unrolled body
local function inner_while(lim)
    local out = {}
    for i = 1, 3 do
        local k = 0
        while k < i do
            k = k + 1
            if k + i > lim then break end
        end
        if k + i > lim then break end
        out[#out + 1] = k
    end
    return table.concat(out, ",")
end
T.inner_while = inner_while
print(T.inner_while(10), T.inner_while(4), T.inner_while(2))
