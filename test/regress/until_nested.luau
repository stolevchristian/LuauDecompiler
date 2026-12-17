-- a break inside a nested if must not become the loop's `until`
local function run(xs, ys)
    local i, log = 0, {}
    while true do
        i += 1
        if xs[i] then
            table.insert(log, "x" .. i)
            if ys[i] then
                break
            end
        end
        if i > 6 then break end
    end
    return table.concat(log, ","), i
end
print(run({ true, false, true }, { false, true, true }))
print(run({ false, false, false, true }, { true, true, true, true }))
local n = 0
repeat
    n += 1
    if n % 2 == 0 then
        if n > 5 then break end
    end
until n > 20
print(n)
