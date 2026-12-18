-- `continue` inside repeat ... until jumps to the until condition; code after `do continue end` /
-- `do break end` in a repeat body is kept by the compiler but never runs
local function f(n)
	local c = 0
	repeat
		c += 1
		local x = tostring(c)
		do continue end
		local a1, a2 = 1, 2
		print(a1, a2, x)
	until c > n or pcall(function() print("cond", c) end) and c > 100
	return c
end
print(f(3))

local function g(t)
	local i, s = 0, 0
	repeat
		i += 1
		local v = t[i]
		if v == nil then
			print("nil at", i)
		elseif v < 0 then
			if v < -5 then
				print("very negative", v)
				continue
			end
			s -= v
		else
			s += v
		end
		print("step", i, s)
	until i >= #t or (s > 20 and t[i + 1] ~= 99)
	return s
end
print(g({1, -2, nil, 4, -10, 6}))
print(g({30, 99, 1}))

local function h(n)
	local k = 0
	repeat
		k += 1
		do break end
		print("dead", k)
	until k > n
	return k
end
print(h(5))

-- the until condition reads a body local declared before the continue
local function k(t)
	local i = 0
	repeat
		i += 1
		local v = t[i]
		if v % 2 == 0 then
			print("even", v)
			continue
		end
		print("odd", v)
	until v > 6 or i >= #t
	return i
end
print(k({1, 2, 3, 8, 5}))
