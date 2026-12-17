-- more than 200 short-lived locals in one function: the source's do blocks must be recovered
local keep = {}
do
  local a1 = 1 * 1
  local a2 = 1 * 2
  local a3 = 1 * 3
  local a4 = 1 * 4
  local a5 = 1 * 5
  local a6 = 1 * 6
  local a7 = 1 * 7
  local a8 = 1 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 2 * 1
  local a2 = 2 * 2
  local a3 = 2 * 3
  local a4 = 2 * 4
  local a5 = 2 * 5
  local a6 = 2 * 6
  local a7 = 2 * 7
  local a8 = 2 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 3 * 1
  local a2 = 3 * 2
  local a3 = 3 * 3
  local a4 = 3 * 4
  local a5 = 3 * 5
  local a6 = 3 * 6
  local a7 = 3 * 7
  local a8 = 3 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 4 * 1
  local a2 = 4 * 2
  local a3 = 4 * 3
  local a4 = 4 * 4
  local a5 = 4 * 5
  local a6 = 4 * 6
  local a7 = 4 * 7
  local a8 = 4 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 5 * 1
  local a2 = 5 * 2
  local a3 = 5 * 3
  local a4 = 5 * 4
  local a5 = 5 * 5
  local a6 = 5 * 6
  local a7 = 5 * 7
  local a8 = 5 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 6 * 1
  local a2 = 6 * 2
  local a3 = 6 * 3
  local a4 = 6 * 4
  local a5 = 6 * 5
  local a6 = 6 * 6
  local a7 = 6 * 7
  local a8 = 6 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 7 * 1
  local a2 = 7 * 2
  local a3 = 7 * 3
  local a4 = 7 * 4
  local a5 = 7 * 5
  local a6 = 7 * 6
  local a7 = 7 * 7
  local a8 = 7 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 8 * 1
  local a2 = 8 * 2
  local a3 = 8 * 3
  local a4 = 8 * 4
  local a5 = 8 * 5
  local a6 = 8 * 6
  local a7 = 8 * 7
  local a8 = 8 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 9 * 1
  local a2 = 9 * 2
  local a3 = 9 * 3
  local a4 = 9 * 4
  local a5 = 9 * 5
  local a6 = 9 * 6
  local a7 = 9 * 7
  local a8 = 9 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 10 * 1
  local a2 = 10 * 2
  local a3 = 10 * 3
  local a4 = 10 * 4
  local a5 = 10 * 5
  local a6 = 10 * 6
  local a7 = 10 * 7
  local a8 = 10 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 11 * 1
  local a2 = 11 * 2
  local a3 = 11 * 3
  local a4 = 11 * 4
  local a5 = 11 * 5
  local a6 = 11 * 6
  local a7 = 11 * 7
  local a8 = 11 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 12 * 1
  local a2 = 12 * 2
  local a3 = 12 * 3
  local a4 = 12 * 4
  local a5 = 12 * 5
  local a6 = 12 * 6
  local a7 = 12 * 7
  local a8 = 12 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 13 * 1
  local a2 = 13 * 2
  local a3 = 13 * 3
  local a4 = 13 * 4
  local a5 = 13 * 5
  local a6 = 13 * 6
  local a7 = 13 * 7
  local a8 = 13 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 14 * 1
  local a2 = 14 * 2
  local a3 = 14 * 3
  local a4 = 14 * 4
  local a5 = 14 * 5
  local a6 = 14 * 6
  local a7 = 14 * 7
  local a8 = 14 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 15 * 1
  local a2 = 15 * 2
  local a3 = 15 * 3
  local a4 = 15 * 4
  local a5 = 15 * 5
  local a6 = 15 * 6
  local a7 = 15 * 7
  local a8 = 15 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 16 * 1
  local a2 = 16 * 2
  local a3 = 16 * 3
  local a4 = 16 * 4
  local a5 = 16 * 5
  local a6 = 16 * 6
  local a7 = 16 * 7
  local a8 = 16 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 17 * 1
  local a2 = 17 * 2
  local a3 = 17 * 3
  local a4 = 17 * 4
  local a5 = 17 * 5
  local a6 = 17 * 6
  local a7 = 17 * 7
  local a8 = 17 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 18 * 1
  local a2 = 18 * 2
  local a3 = 18 * 3
  local a4 = 18 * 4
  local a5 = 18 * 5
  local a6 = 18 * 6
  local a7 = 18 * 7
  local a8 = 18 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 19 * 1
  local a2 = 19 * 2
  local a3 = 19 * 3
  local a4 = 19 * 4
  local a5 = 19 * 5
  local a6 = 19 * 6
  local a7 = 19 * 7
  local a8 = 19 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 20 * 1
  local a2 = 20 * 2
  local a3 = 20 * 3
  local a4 = 20 * 4
  local a5 = 20 * 5
  local a6 = 20 * 6
  local a7 = 20 * 7
  local a8 = 20 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 21 * 1
  local a2 = 21 * 2
  local a3 = 21 * 3
  local a4 = 21 * 4
  local a5 = 21 * 5
  local a6 = 21 * 6
  local a7 = 21 * 7
  local a8 = 21 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 22 * 1
  local a2 = 22 * 2
  local a3 = 22 * 3
  local a4 = 22 * 4
  local a5 = 22 * 5
  local a6 = 22 * 6
  local a7 = 22 * 7
  local a8 = 22 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 23 * 1
  local a2 = 23 * 2
  local a3 = 23 * 3
  local a4 = 23 * 4
  local a5 = 23 * 5
  local a6 = 23 * 6
  local a7 = 23 * 7
  local a8 = 23 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 24 * 1
  local a2 = 24 * 2
  local a3 = 24 * 3
  local a4 = 24 * 4
  local a5 = 24 * 5
  local a6 = 24 * 6
  local a7 = 24 * 7
  local a8 = 24 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 25 * 1
  local a2 = 25 * 2
  local a3 = 25 * 3
  local a4 = 25 * 4
  local a5 = 25 * 5
  local a6 = 25 * 6
  local a7 = 25 * 7
  local a8 = 25 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 26 * 1
  local a2 = 26 * 2
  local a3 = 26 * 3
  local a4 = 26 * 4
  local a5 = 26 * 5
  local a6 = 26 * 6
  local a7 = 26 * 7
  local a8 = 26 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 27 * 1
  local a2 = 27 * 2
  local a3 = 27 * 3
  local a4 = 27 * 4
  local a5 = 27 * 5
  local a6 = 27 * 6
  local a7 = 27 * 7
  local a8 = 27 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 28 * 1
  local a2 = 28 * 2
  local a3 = 28 * 3
  local a4 = 28 * 4
  local a5 = 28 * 5
  local a6 = 28 * 6
  local a7 = 28 * 7
  local a8 = 28 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 29 * 1
  local a2 = 29 * 2
  local a3 = 29 * 3
  local a4 = 29 * 4
  local a5 = 29 * 5
  local a6 = 29 * 6
  local a7 = 29 * 7
  local a8 = 29 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
do
  local a1 = 30 * 1
  local a2 = 30 * 2
  local a3 = 30 * 3
  local a4 = 30 * 4
  local a5 = 30 * 5
  local a6 = 30 * 6
  local a7 = 30 * 7
  local a8 = 30 * 8
  local s = a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8
  keep[#keep + 1] = s
  print(s, a1, a8)
end
print(#keep, keep[1], keep[30])
