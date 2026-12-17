-- inlined copies of a function leave debug locals of the same name whose values are read after the
-- copies (the call results): a later copy's local must not shadow an earlier one
local function f(lim)
    local acc = 1
    for i = 1, 4 do
        acc = acc * 2
        if acc > lim then acc = acc - lim end
    end
    return acc
end
print(f(5), f(100), f(3))
