-- FORNPREP's exit is threaded past the instruction after FORNLOOP: to the target of the JUMP that
-- follows the loop, or to the RETURN that JUMP was replaced with
local f = function(b)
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
print(f(true), f(false))

function g(b, n)
    local res = 0
    if b then
        for i = 1, n do
            res += i * 2
        end
    else
        res = -1
    end
    res += 7
    print(res)
    return res
end
print(g(true, 10), g(true, 0), g(false, 3))
