-- inlined calls that share a result register after a debug local of the inlined body ended
local function clamp(x, lo, hi)
    if x < lo then return lo end
    if x > hi then return hi end
    return x
end

local function firstNegative(values)
    for i = 1, 3 do
        if values[i] < 0 then
            return i
        end
    end
    return nil
end

local data = { 4, -2, 9 }
print(clamp(data[1], 0, 3), clamp(data[3], 0, 3), firstNegative(data))
