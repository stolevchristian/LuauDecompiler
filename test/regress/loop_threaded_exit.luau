-- loop exits whose jump the compiler threaded past the instruction after the loop
-- (the jump over an else branch, or a RETURN copied there)
local function a(x, n)
	local c = 0
	if x then
		repeat
			c += 1
		until c >= n or x
	else
		c = -1
	end
	return c
end
print(a(true, 3))
print(a(false, 3))

local function b(t, stop)
	local s = 0
	if t then
		local i = 0
		while i < #t do
			i += 1
			if t[i] == stop then
				break
			end
			s += t[i]
		end
	else
		s = nil
	end
	print("s", s)
	return s
end
print(b({1, 2, 3, 4}, 3), b({5, 6}, 0), b(nil, 1))

local function c(t)
	local found
	if t then
		for _, v in ipairs(t) do
			if v > 10 then
				found = v
				break
			end
		end
	else
		found = 0
	end
	return found
end
print(c({1, 20, 30}), c({1}), c(nil))

local function d(x)
	local a
	if x then
		repeat until a or x
	else
		local b = `{a}`
		a = nil
	end
end
print(pcall(d, true), pcall(d, false))
