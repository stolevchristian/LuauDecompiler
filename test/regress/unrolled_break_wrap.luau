-- unrolled loops (-O2) whose breaks cannot be expressed by nesting: `repeat ... until true` blocks
local T = {} -- calls go through T: the compiler cannot inline them and fold the constant arguments

-- a value computed in the body is live after the loop
local function live(a, y)
    local last, n = nil, 0
    for i = 1, 3 do
        n = n + i
        if i == y then
            if a then else break end
        end
        last = i * 10
    end
    print("after", last, n)
    return last, n
end
T.live = live
print(T.live(true, 2), T.live(false, 2), T.live(nil, 1), T.live(false, 3))

-- several distinct breaks with nested conditions and code after the loop
local function several(a, b, y)
    local out = {}
    for i = 1, 3 do
        if i == y then
            if a then else break end
            out[#out + 1] = "y"
        end
        if b then
            if i == b then
                if a then else break end
            end
        end
        out[#out + 1] = i
    end
    out[#out + 1] = "end"
    return table.concat(out, ",")
end
T.several = several
print(T.several(true, nil, 2), T.several(false, nil, 2), T.several(false, 3, 9), T.several(true, 1, 1), T.several(nil, 2, 1))

-- unrolled loop inside a real loop: the break leaves only the unrolled one
local function nested(rows, a)
    local out = {}
    for r = 1, #rows do
        local y = rows[r]
        for i = 1, 3 do
            if i == y then
                if a then else break end
            end
            out[#out + 1] = r * 10 + i
        end
        out[#out + 1] = "|"
    end
    return table.concat(out, " ")
end
T.nested = nested
print(T.nested({2, 9, 1}, false), T.nested({2, 1}, true))

-- the unrolled body contains a real loop that breaks out of both through a flag
local function inner(t, a, y)
    local out = {}
    for i = 1, 2 do
        local stop = false
        for _, v in ipairs(t) do
            if v == y then
                stop = true
                break
            end
            out[#out + 1] = v
        end
        if stop then
            if a then else break end
        end
        out[#out + 1] = "i" .. i
    end
    return table.concat(out, ",")
end
T.inner = inner
print(T.inner({1, 2, 3}, false, 2), T.inner({1, 2, 3}, true, 2), T.inner({4, 5}, false, 9))

-- a break whose condition depends on a value carried around the unrolled body
local function carried(a, lim)
    local acc = 1
    for i = 1, 4 do
        acc = acc * 2
        if acc > lim then
            if a then else break end
            acc = acc - lim
        end
    end
    return acc
end
T.carried = carried
-- one call site: inlined copies of the same function would share debug local names
for _, args in ipairs({{false, 5}, {true, 5}, {nil, 100}}) do
    print(T.carried(args[1], args[2]))
end

-- more shapes: several breaks, an unrolled loop inside real loops, a real loop inside the unrolled body,
-- continue next to break, return next to break
local function several(a, b, y)
    local n = 0
    for i = 1, 2 do
        if i == y then
            if a then else break end
            n = n + 1
        end
        if i == b then
            if a then else break end
        end
        n = n + i
    end
    return n
end
T.several = several
print(T.several(true, 1, 2), T.several(false, 9, 2), T.several(false, 1, 9), T.several(nil, 2, 1))

local function nested(rows, a)
    local s = 0
    for r = 1, #rows do
        local y = rows[r]
        for i = 1, 3 do
            if i == y then
                if a then else break end
            end
            s = s + r * i
        end
        s = s * 2
    end
    return s
end
T.nested = nested
print(T.nested({2, 9, 1}, false), T.nested({2, 1}, true))

local function inner(t, a, y)
    local s = 0
    for i = 1, 2 do
        local j = 0
        while j < #t do
            j = j + 1
            if t[j] == y then break end
        end
        s = s + j
        if i == y then
            if a then else break end
        end
        s = s + i
    end
    return s
end
T.inner = inner
print(T.inner({1, 2, 3}, false, 2), T.inner({1, 2, 3}, true, 2), T.inner({4, 5}, false, 1))

local function cont(a, y)
    local s = ""
    for i = 1, 3 do
        if i == y then
            if a then continue else break end
        end
        s = s .. i
    end
    return s
end
T.cont = cont
print(T.cont(true, 2), T.cont(false, 2), T.cont(nil, 3))

local function retinside(a, y)
    local s = 0
    for i = 1, 3 do
        if i == y then
            if a then return -i else break end
        end
        s = s + i
    end
    s = s * 100
    return s
end
T.retinside = retinside
print(T.retinside(true, 2), T.retinside(false, 2), T.retinside(nil, 7))

local function whilein(a, y)
    local s = 0
    local k = 0
    while k < 3 do
        k = k + 1
        for i = 1, 2 do
            if i + k == y then
                if a then else break end
            end
            s = s + i * k
        end
        if s > 20 then break end
    end
    return s, k
end
T.whilein = whilein
print(T.whilein(true, 3), T.whilein(false, 3), T.whilein(nil, 99))

-- direct calls with constant arguments are inlined at -O2: constant folding turns some breaks into
-- unconditional jumps and leaves unreachable code behind
print(live(false, 2), several(false, 9, 2), cont(true, 2))
