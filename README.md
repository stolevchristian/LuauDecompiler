# luaudec

A decompiler for [Luau](https://luau.org) bytecode, written in C++17.

luaudec turns compiled Luau bytecode (`.luauc`, bytecode versions 3–14) back into readable Luau source. The
goal is **semantic equivalence**: the decompiled script must compile and behave exactly like the original.
This is checked automatically. Every test program is compiled, decompiled, recompiled and run, and its output
is compared with the original's, at every optimization and debug level.

| | |
|---|---|
| Bytecode versions | 3 – 14 (current default: 14), standard and Roblox opcode encoding |
| Optimization levels | `-O0`, `-O1`, `-O2` (including inlined functions and unrolled loops) |
| Debug levels | `-g0`, `-g1`, `-g2` (uses local and function names when present) |
| Local test suite | 450 / 450 round trips pass (50 programs × 9 compiler configurations) |
| Luau conformance suite | 453 / 513 round trips pass; none of the remaining failures is a decompiler bug ([details](#luau-conformance-suite)) |

Opcode numbers, instruction encodings and constant tags are taken directly from upstream
`third_party/luau/Common/include/Luau/Bytecode.h` and `BytecodeUtils.h`, so the decompiler tracks the
official definitions rather than a hand-maintained copy.

---

## Contents

- [Examples](#examples)
- [Features](#features)
- [Building](#building)
- [Usage](#usage)
- [Testing](#testing)
- [Architecture](#architecture)
- [Limitations and known issues](#limitations-and-known-issues)
- [Roadmap](#roadmap)

---

## Examples

All outputs below are real, unedited `luaudec --no-header` output.

### Object-oriented module (`-O1 -g1`, the `luau-compile` defaults: no local names)

<table>
<tr><th>Original source</th><th>Decompiled</th></tr>
<tr><td>

```lua
local Inventory = {}
Inventory.__index = Inventory

function Inventory.new(capacity)
    return setmetatable({ items = {}, capacity = capacity or 10 }, Inventory)
end

function Inventory:add(name, count)
    count = count or 1
    local slot = self.items[name]
    if slot then
        slot.count += count
    elseif #self:list() >= self.capacity then
        return false, "inventory full"
    else
        self.items[name] = { count = count, added = os.clock() }
    end
    return true
end

function Inventory:list()
    local names = {}
    for name, slot in pairs(self.items) do
        if slot.count > 0 then
            table.insert(names, name)
        end
    end
    table.sort(names)
    return names
end

local inv = Inventory.new(2)
print(inv:add("sword"), inv:add("shield", 2), inv:add("potion"))
print(table.concat(inv:list(), ", "))
```

</td><td>

```lua
local v1 = {}
v1.__index = v1
function v1.new(p1)
    return setmetatable({items = {}, capacity = p1 or 10}, v1)
end
function v1:add(p2, p3)
    p3 = p3 or 1
    local v2 = self.items[p2]
    if v2 then
        v2.count = v2.count + p3
    else
        if self.capacity <= #self:list() then
            return false, "inventory full"
        end
        self.items[p2] = {count = p3, added = os.clock()}
    end
    return true
end
function v1:list()
    local v3 = {}
    for k, v in pairs(self.items) do
        if v.count > 0 then
            table.insert(v3, k)
        end
    end
    table.sort(v3)
    return v3
end
local v4 = v1.new(2)
print(v4:add("sword"), v4:add("shield", 2), v4:add("potion"))
print(table.concat(v4:list(), ", "))
```

</td></tr>
</table>

Method definitions (`function v1:add`) are recovered because `add` and `list` are invoked with `:` elsewhere in
the module. The `self` parameter is restored and the table constructors are rebuilt in source order.

### Loops, early returns, if-expressions and string interpolation (`-O1`, with and without debug names)

<table>
<tr><th>Original source</th><th>Decompiled, <code>-g1</code></th><th>Decompiled, <code>-g2</code></th></tr>
<tr><td>

```lua
local function find(grid, target)
    for y = 1, #grid do
        local row = grid[y]
        for x = 1, #row do
            if row[x] == target then
                return x, y
            end
        end
    end
    return nil
end

local function describe(n)
    local kind = if n % 2 == 0
        then "even" else "odd"
    local sign = n < 0 and "negative"
        or "non-negative"
    return `{n} is {kind} and {sign}`
end
```

</td><td>

```lua
local function find(p1, p2)
    for i = 1, #p1 do
        local v1 = p1[i]
        for j = 1, #v1 do
            if v1[j] == p2 then
                return j, i
            end
        end
    end
    return nil
end
local function describe(p1)
    local v2 = if p1 % 2 == 0
        then "even" else "odd"
    local v3 = if p1 < 0
        then "negative" else "non-negative"
    return (("%* is %* and %*"):format(p1, v2, v3))
end
```

</td><td>

```lua
local function find(grid, target)
    for y = 1, #grid do
        local row = grid[y]
        for x = 1, #row do
            if row[x] == target then
                return x, y
            end
        end
    end
    return nil
end
local function describe(n)
    local kind = if n % 2 == 0
        then "even" else "odd"
    local sign = if n < 0
        then "negative" else "non-negative"
    return (("%* is %* and %*"):format(n, kind, sign))
end
```

</td></tr>
</table>

Local function names survive at `-g1`. With `-g2` every local, parameter and loop variable gets its source name
back. Interpolated strings compile to `string.format` calls with `%*` and are printed in that form. The
`a and b or c` value pattern compiles to the same bytecode as an if-expression, so it is printed as one.
Long lines are wrapped here for the table only.

### Optimized code: inlining and loop unrolling (`-O2`)

<table>
<tr><th>Original source</th><th>Decompiled</th></tr>
<tr><td>

```lua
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
print(clamp(data[1], 0, 3),
      clamp(data[3], 0, 3),
      firstNegative(data))
```

</td><td>

```lua
local function clamp(p1, p2, p3)
    if p1 < p2 then
        return p2
    end
    if p3 < p1 then
        return p3
    end
    return p1
end
local function firstNegative(p1)
    if p1[1] < 0 then
        return 1
    end
    if p1[2] < 0 then
        return 2
    end
    if p1[3] < 0 then
        return 3
    end
    return nil
end
local v1 = {4, -2, 9}
local v3 = print
local v2 = v1[1]
local v4 = if v2 < 0 then 0 else if v2 > 3 then 3 else v2
local v5 = v1[3]
v2 = if v5 < 0 then 0 else if v5 > 3 then 3 else v5
v5 = if v1[1] < 0 then 1 else if v1[2] < 0 then 2 else if v1[3] < 0 then 3 else nil
v3(v4, v2, v5)
```

</td></tr>
</table>

At `-O2` the compiler inlines both calls and unrolls the constant-bound loop. The bytecode no longer contains the
calls or the loop, so the decompiler reconstructs what the bytecode actually does: the inlined bodies become
if-expressions and the unrolled loop becomes a chain of checks. The result is equivalent and prints
`3 3 2`, like the original.

### Roblox scripts: names from values (`-O1 -g1`)

When the bytecode has no local names, variables are named after the values they hold:

```lua
local r_ReplicatedStorage = game:GetService("ReplicatedStorage")
local r_Players = game:GetService("Players")
local r_DefaultSoundEvents = r_ReplicatedStorage:FindFirstChild("DefaultSoundEvents")
local r_Sound = Instance.new("Sound")
local r_RemoteEvent = Instance.new("RemoteEvent", r_Sound)
local r_ConfigModule = require(script.Parent.Config)
local r_CurrentCamera = workspace.CurrentCamera
local r_Vector3 = Vector3.new(0, 5, 0)
local v12 = r_ReplicatedStorage:WaitForChild("First")
if v6 then
    v12 = r_ReplicatedStorage:WaitForChild("Second")
end
```

`v12` keeps a neutral name because it holds two different values.

---

## Features

### Control flow
- `if` / `elseif` / `else` with arbitrary `and` / `or` / `not` condition chains, including comparisons against
  constants (`JUMPXEQK*`).
- `while`, `repeat ... until` (the `until` condition may read body locals), `while true`, numeric `for`,
  generic `for` (`pairs`, `ipairs`, `next` fast paths and generalized iteration), `break`, `continue`.
- Early `return` from nested loops and blocks.
- Optimized-code shapes:
  - Jumps the compiler threaded through other jumps or onto copied `RETURN`s.
  - Dead jumps left behind after `if c then ... else break end`.
  - Unrolled loops whose `break`s become forward jumps (recovered with `repeat ... until true`).
  - Inlined `return`s that jump past a loop exit (recovered with an `escaped` flag).

### Expressions
- Single-use temporaries are folded back into the expression that consumes them, respecting evaluation order
  and side effects. A call is never moved past another call or into a short-circuited operand.
- Value forms of `a and b`, `a or b`, `c and x or y`, if-expressions, and boolean results materialized with
  `LOADB` skips.
- Correct operator precedence and parenthesization, compound assignment (`+=` etc.), multiple assignment and
  swaps, multi-value calls and varargs (`MULTRET`), table constructors in source order (`SETLIST`,
  `DUPTABLE`), vector constants, integer constants (`5i`), and exact string escaping (including `\0` and
  non-UTF-8 bytes).

### Variables and scoping
- Real locals are told apart from compiler temporaries by register liveness and reuse.
- Upvalues are handled whether captured by value or by reference.
- Recursive `local function`s are recognized, and `function t.a.b()` / `function t:m()` declarations are
  recovered.
- **Scope recovery:** without debug info the source's `do ... end` blocks are invisible. luaudec re-inserts them:
  - when a function would otherwise exceed Luau's limit of 200 active locals;
  - when a flattened local would shadow a global of the same name read later.
- Debug names (`-g2`) are used, then sanitized: invalid or keyword names, names that would shadow a live
  variable (common with inlined code), and names that would hide a global all get a fresh name.

### Naming without debug info
- Local functions keep the name the compiler recorded (available at the default `-g1`).
- Parameters are `p1, p2, …`.
- Numeric loop variables are `i, j, k` by depth; generic loops use `k, v` (`i, v` over `ipairs`); unused
  variables become `_`.
- Value-derived names: `r_<Service>` for `game:GetService`, `r_<Class>` for `Instance.new`,
  `r_<Name>` for `FindFirstChild` / `WaitForChild`, `require`, getters called with literal keys, and more.
  A variable gets such a name only if every value stored in it agrees.
- Generated names never shadow a global the module uses.

### Robustness
- Every length, count and index read from the bytecode is validated. Malformed input produces an error, never
  a crash. A mutation fuzzer (`luaudec-fuzz`) has been run over 300,000 inputs with no crashes or hangs.
- A function that cannot be fully structured still decompiles. The part that could not be expressed is marked
  with a `-- luaudec: ...` comment and the exit status is `3`. If a function cannot be lifted at all, its
  disassembly is emitted as comments and the rest of the module still decompiles.

### Other modes
- `--disasm`: text disassembly that matches `luau-compile --text` instruction for instruction.
- `--cfg`: basic blocks and control-flow edges.
- `--json`: machine-readable dump of instructions, blocks, edges and constants.
- `--info`: container summary.

### Roblox bytecode
Roblox multiplies every opcode byte by 227. luaudec detects this automatically. Pass `--roblox` to force the
decoding or `--standard` to disable detection. Data appended after the main proto (such as a dumper's hash) is
ignored. Compressed `RSB1` containers must be decompressed first.

---

## Building

Requirements: CMake ≥ 3.16 and a C++17 compiler (GCC, Clang or MSVC). Luau is included as a git submodule,
pinned to the version the decompiler is tested against:

```bash
git clone --recurse-submodules https://github.com/stolevchristian/LuauDecompiler.git
cd LuauDecompiler
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target luaudec
```

In an existing checkout, run `git submodule update --init --depth 1` first.

The upstream `luau-compile` and `luau` tools are needed to produce bytecode and to run the tests. They build in
the same tree:

```bash
cmake --build build --target Luau.Compile.CLI Luau.Repl.CLI
```

CMake options:

| Option | Default | Effect |
|---|---|---|
| `LUAUDEC_WITH_LUAU_TOOLS` | `ON` | Add `third_party/luau` so the `luau` and `luau-compile` tools can be built in the same tree |
| `LUAUDEC_FUZZ` | `ON` | Build the `luaudec-fuzz` mutation fuzzer |
| `LUAUDEC_SANITIZE` | `OFF` | Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC/Clang) |
| `LUAUDEC_WERROR` | `OFF` | Treat compiler warnings as errors |

---

## Usage

```bash
luau-compile --binary script.luau > script.luauc
luaudec script.luauc
```

```
Usage: luaudec [mode] [options] file.luauc

Modes:
  --decompile   print reconstructed Luau source (default)
  --disasm      print a text disassembly in luau-compile --text format
  --cfg         print basic blocks and control flow edges per function
  --json        print instructions, blocks, edges and constants per function as JSON
  --info        print container and proto summary

Options:
  -v            annotate decompiled output with diagnostics
  --no-header   omit the comment banner at the top of decompiled output
  --roblox      decode Roblox opcode encoding (opcode byte * 227); detected automatically otherwise
  --standard    never apply the Roblox opcode decoding
```

| Exit status | Meaning |
|---|---|
| `0` | Success |
| `1` | Error (unreadable or malformed input) |
| `3` | Decompiled, but some constructs could not be expressed and are marked with `-- luaudec:` comments |

---

## Testing

### Round-trip suite

```bash
bash test/run_all.sh            # every program in test/ at -O0..2 x -g0..2
bash test/run_all.sh -v FILE…   # specific files, printing diffs and errors
```

For each program and each of the 9 compiler configurations, the script:
1. compiles the original;
2. decompiles it;
3. recompiles the decompiled source;
4. runs both versions;
5. compares their output and exit status.

A run fails if:
- the original or the decompiled source does not compile;
- luaudec fails;
- the output contains a `-- luaudec:` fallback comment;
- the two programs' output or exit status differs.

Files are tested in parallel (`JOBS`, default: number of cores). The full suite takes about 20 seconds.

The programs live in:
- `test/samples/`: larger, realistic scripts.
- `test/probes/`: targeted edge cases.
- `test/regress/`: one minimal reproduction for every bug fixed so far.

Scripts that need Roblox globals are marked `-- luaudec-test: compile-only` and are only recompiled.

### Luau conformance suite

The upstream conformance tests make a demanding real-world corpus:

```bash
bash test/run_all.sh third_party/luau/tests/conformance/*.luau
```

453 of 513 configurations pass. The remaining 60 cannot pass with any decompiler:

| Failures | Tests | Reason |
|---|---|---|
| 18 | `iflocal`, `classes` | The original does not compile with this Luau build (experimental syntax) |
| 9 | `tmerror` | Asserts on source line numbers inside error messages |
| 9 | `sort` | Prints a comparison count over `math.random` data, which differs between runs |
| 9 | `native` | Prints a heap address that differs between runs |
| 15 | `pm`, `pcall`, `integers`, `integers_regspill`, `buffers` | `-g0` only: stack traces print function names, which `-g0` bytecode does not contain |

### Fuzzing

```bash
bash test/fuzz.sh 60 5000       # 60 seeds × 5000 mutations over the compiled test corpus
```

`luaudec-fuzz` mutates valid bytecode and runs the parser, disassembler and decompiler on every mutation.
Crashing or hanging inputs are saved to `build/fuzz/found/`. It also builds as a libFuzzer target with
`-DLUAUDEC_LIBFUZZER`.

---

## Architecture

```
src/
  bytecode/   container parser: Module / Proto / Constant, with bounds-checked reads
  disasm/     instruction decoding (ABC, AD, E, AUX) and luau-compile style text output
  cfg/        basic blocks and control-flow edges per function
  lift/       the decompiler proper: liveness analysis, expression folding,
              control-flow structuring, variable naming and scope recovery
  emit/       source printer: indentation, precedence, string escaping
  main.cpp    command-line driver
fuzz/         mutation fuzzer
test/         round-trip suite, samples, probes, regressions, fuzz driver
third_party/  upstream Luau (unmodified submodule)
```

The lifter keeps a *pending value* for each register: an expression that is not printed until something
forces it. That happens when the value is read more than once, when a statement with side effects must keep
its order, or when control flow merges. Structuring works on the instruction stream:
- Condition chains are matched against jump targets to rebuild `and`/`or`.
- Loops are found from back edges.
- Constructs that do not fit (for example threaded or escaping jumps) are reduced to the shapes above, or
  reported.

Before decompiling, debug information is sanitized so that hostile or inconsistent names cannot change what
the output means.

---

## Limitations and known issues

- **No `goto`.** Luau has no `goto`, so control flow that no structured form can express is reported with a
  `-- luaudec:` comment instead of being reconstructed. Bytecode from the official compiler fits these forms;
  hand-written or obfuscated bytecode may not.
- **Optimized code reflects the bytecode, not the source.** At `-O2`, inlined functions, unrolled loops and
  constant folding cannot be undone. The output is equivalent but shaped differently, and inlined bodies can
  leave redundant copies (`local res = 6; res = 6`).
- **Names at `-g0`.** Without debug info, function names cannot be recovered; stack traces from the decompiled
  code show generated names.
- **Source-level details are lost.** Comments, formatting, type annotations, attributes, and the choice
  between equivalent forms (`a and b or c` vs. an if-expression, `x += 1` vs. `x = x + 1`) are not in the
  bytecode.
- **Not yet supported:** experimental class bytecode (`NEWCLASS`, `NEWCLASSMEMBER`, class shape constants) and
  `CMPPROTO` call-feedback checks. `NATIVECALL`, `COVERAGE`, `BREAK` and `NOP` are ignored.
- **Re-lifting cost.** A function that needs the `repeat ... until true` wrapper is lifted a second time.
  Deeply nested cases cost more, though no test case is noticeably slow.
- **Wrapper and `while` loops.** A jump back to a `while` loop's header from inside a `repeat ... until true`
  wrapper is still reported as a fallback.

---

## Roadmap

- [ ] Read from stdin, write with `-o`, and batch-decompile a directory.
- [ ] Decompress Roblox `RSB1` (zstd) containers directly.
- [ ] `--function <name|index>` to decompile a single function.
- [ ] Continuous integration: build on Linux, macOS and Windows; run the round-trip suite, the conformance
      suite and a short fuzz pass on every push.
- [ ] Golden-output tests to catch unintended changes in output style (the round-trip suite only checks
      behaviour).
- [ ] Remove the redundant copies left by inlined functions at `-O2`.
- [ ] Make the `repeat ... until true` recovery single-pass and support jumps to `while` headers inside it.
- [ ] Print real labels instead of `L-1` in fallback comments.
- [ ] Experimental class bytecode once it stabilizes upstream.
