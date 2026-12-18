-- an inlined function called twice in one statement: both copies declare the same debug local
local function c(b, n) local res = 0; if b then for i = 1, n do res += i end else res -= 1 end; res *= 2; print("after", res); return res end
print(c(true, 10), c(true, 0), c(false, 3))
