-- 40 nested ifs on call results: decompiling this used to take exponential time
local function f(x) return x end
local n = 0
if f(0) then
    n += 1
    if f(1) then
        n += 1
        if f(2) then
            n += 1
            if f(3) then
                n += 1
                if f(4) then
                    n += 1
                    if f(5) then
                        n += 1
                        if f(6) then
                            n += 1
                            if f(7) then
                                n += 1
                                if f(8) then
                                    n += 1
                                    if f(9) then
                                        n += 1
                                        if f(10) then
                                            n += 1
                                            if f(11) then
                                                n += 1
                                                if f(12) then
                                                    n += 1
                                                    if f(13) then
                                                        n += 1
                                                        if f(14) then
                                                            n += 1
                                                            if f(15) then
                                                                n += 1
                                                                if f(16) then
                                                                    n += 1
                                                                    if f(17) then
                                                                        n += 1
                                                                        if f(18) then
                                                                            n += 1
                                                                            if f(19) then
                                                                                n += 1
                                                                                if f(20) then
                                                                                    n += 1
                                                                                    if f(21) then
                                                                                        n += 1
                                                                                        if f(22) then
                                                                                            n += 1
                                                                                            if f(23) then
                                                                                                n += 1
                                                                                                if f(24) then
                                                                                                    n += 1
                                                                                                    if f(25) then
                                                                                                        n += 1
                                                                                                        if f(26) then
                                                                                                            n += 1
                                                                                                            if f(27) then
                                                                                                                n += 1
                                                                                                                if f(28) then
                                                                                                                    n += 1
                                                                                                                    if f(29) then
                                                                                                                        n += 1
                                                                                                                        if f(30) then
                                                                                                                            n += 1
                                                                                                                            if f(31) then
                                                                                                                                n += 1
                                                                                                                                if f(32) then
                                                                                                                                    n += 1
                                                                                                                                    if f(33) then
                                                                                                                                        n += 1
                                                                                                                                        if f(34) then
                                                                                                                                            n += 1
                                                                                                                                            if f(35) then
                                                                                                                                                n += 1
                                                                                                                                                if f(36) then
                                                                                                                                                    n += 1
                                                                                                                                                    if f(37) then
                                                                                                                                                        n += 1
                                                                                                                                                        if f(38) then
                                                                                                                                                            n += 1
                                                                                                                                                            if f(39) then
                                                                                                                                                                n += 1
                                                                                                                                                            end
                                                                                                                                                        end
                                                                                                                                                    end
                                                                                                                                                end
                                                                                                                                            end
                                                                                                                                        end
                                                                                                                                    end
                                                                                                                                end
                                                                                                                            end
                                                                                                                        end
                                                                                                                    end
                                                                                                                end
                                                                                                            end
                                                                                                        end
                                                                                                    end
                                                                                                end
                                                                                            end
                                                                                        end
                                                                                    end
                                                                                end
                                                                            end
                                                                        end
                                                                    end
                                                                end
                                                            end
                                                        end
                                                    end
                                                end
                                            end
                                        end
                                    end
                                end
                            end
                        end
                    end
                end
            end
        end
    end
end
print(n)
