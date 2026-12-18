#include "lift/Lift.h"

#include "cfg/CFG.h"
#include "disasm/Disasm.h"
#include "emit/Emit.h"

#include "Luau/Bytecode.h"

#include <algorithm>
#include <climits>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>

namespace luaudec
{

namespace
{

struct LiftError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

bool isCondJump(LuauOpcode op)
{
    switch (op)
    {
    case LOP_JUMPIF:
    case LOP_JUMPIFNOT:
    case LOP_JUMPIFEQ:
    case LOP_JUMPIFLE:
    case LOP_JUMPIFLT:
    case LOP_JUMPIFNOTEQ:
    case LOP_JUMPIFNOTLE:
    case LOP_JUMPIFNOTLT:
    case LOP_JUMPXEQKNIL:
    case LOP_JUMPXEQKB:
    case LOP_JUMPXEQKN:
    case LOP_JUMPXEQKS:
        return true;
    default:
        return false;
    }
}

bool isUncondJump(LuauOpcode op)
{
    return op == LOP_JUMP || op == LOP_JUMPBACK || op == LOP_JUMPX;
}

bool isFastCallOp(LuauOpcode op)
{
    switch (op)
    {
    case LOP_FASTCALL:
    case LOP_FASTCALL1:
    case LOP_FASTCALL2:
    case LOP_FASTCALL2K:
    case LOP_FASTCALL3:
    case LOP_FASTPCALL:
        return true;
    default:
        return false;
    }
}

// Builtins reachable through FASTCALL that always produce exactly one value (so a call to them in
// the last position of an expression list needs no truncating parentheses).
bool builtinReturnsOneValue(int id)
{
    switch (id)
    {
    case LBF_NONE:
    case LBF_ASSERT:
    case LBF_MATH_FREXP:
    case LBF_MATH_MODF:
    case LBF_STRING_BYTE:
    case LBF_TABLE_INSERT:
    case LBF_TABLE_UNPACK:
    case LBF_SELECT_VARARG:
    case LBF_BUFFER_WRITEU8:
    case LBF_BUFFER_WRITEU16:
    case LBF_BUFFER_WRITEU32:
    case LBF_BUFFER_WRITEF32:
    case LBF_BUFFER_WRITEF64:
    case LBF_BUFFER_WRITEINTEGER:
        return false;
    default:
        return true;
    }
}

// Instructions that never transfer control and can appear inside a condition chain block.
bool isSimpleInsn(const Insn& insn)
{
    switch (insn.op)
    {
    case LOP_RETURN:
    case LOP_JUMP:
    case LOP_JUMPBACK:
    case LOP_JUMPX:
    case LOP_FORNPREP:
    case LOP_FORNLOOP:
    case LOP_FORGPREP:
    case LOP_FORGPREP_NEXT:
    case LOP_FORGPREP_INEXT:
    case LOP_FORGLOOP:
    case LOP_CMPPROTO:
        return false;
    case LOP_LOADB:
        return insn.c == 0;
    default:
        return !isCondJump(insn.op);
    }
}

bool isPure(const ExprP& e)
{
    switch (e->kind)
    {
    case ExprKind::Nil:
    case ExprKind::True:
    case ExprKind::False:
    case ExprKind::Number:
    case ExprKind::Integer:
    case ExprKind::String:
    case ExprKind::Vector:
    case ExprKind::Vararg:
    case ExprKind::Local:
    case ExprKind::Function:
        return true;
    default:
        return false;
    }
}

bool isLiteral(const ExprP& e)
{
    switch (e->kind)
    {
    case ExprKind::Nil:
    case ExprKind::True:
    case ExprKind::False:
    case ExprKind::Number:
    case ExprKind::Integer:
    case ExprKind::String:
    case ExprKind::Vector:
        return true;
    default:
        return false;
    }
}

bool exprReadsReg(const ExprP& e, int reg)
{
    if (!e)
        return false;
    if (e->kind == ExprKind::Local && e->reg == reg)
        return true;
    if (exprReadsReg(e->a, reg) || exprReadsReg(e->b, reg))
        return true;
    for (const ExprP& arg : e->args)
        if (exprReadsReg(arg, reg))
            return true;
    for (const TableItem& item : e->items)
        if (exprReadsReg(item.key, reg) || exprReadsReg(item.value, reg))
            return true;
    return false;
}

bool stmtsReadName(const std::vector<StmtP>& stmts, const std::string& name);

// Does e (including the bodies of functions in it) refer to a variable called name?
bool exprReadsName(const ExprP& e, const std::string& name)
{
    if (!e)
        return false;
    if ((e->kind == ExprKind::Local || e->kind == ExprKind::Upvalue) && e->str == name)
        return true;
    if (exprReadsName(e->a, name) || exprReadsName(e->b, name))
        return true;
    for (const ExprP& arg : e->args)
        if (exprReadsName(arg, name))
            return true;
    for (const TableItem& item : e->items)
        if (exprReadsName(item.key, name) || exprReadsName(item.value, name))
            return true;
    if (e->func && stmtsReadName(e->func->body, name))
        return true;
    return false;
}

bool stmtsReadName(const std::vector<StmtP>& stmts, const std::string& name)
{
    for (const StmtP& s : stmts)
    {
        if (!s)
            continue;
        for (const ExprP& x : s->targets)
            if (exprReadsName(x, name))
                return true;
        for (const ExprP& x : s->values)
            if (exprReadsName(x, name))
                return true;
        if (exprReadsName(s->expr, name))
            return true;
        if (s->func && stmtsReadName(s->func->body, name))
            return true;
        for (const IfClause& c : s->clauses)
            if (exprReadsName(c.cond, name) || stmtsReadName(c.body, name))
                return true;
        if (stmtsReadName(s->elseBody, name) || stmtsReadName(s->body, name))
            return true;
    }
    return false;
}

// ----- local scoping -----
//
// Without debug info the lifter cannot see the source's `do ... end` blocks, so all of their locals
// end up in the enclosing block. Luau allows 200 active locals (registers) per function: a block that
// declares too many is split into runs of statements whose locals are never referenced after the run,
// and groups of those runs are wrapped in `do ... end`. Nothing outside a group can see its locals, so
// the wrapping changes no meaning.

// Names of the locals and upvalues an expression or statements reference, leaving out those that refer to
// a local declared inside them (a nested function's parameters, a loop's variables, a nested block's own
// locals from their declaration on).
static void collectNames(const ExprP& e, std::set<std::string>& out, const std::set<std::string>& bound);
static void collectNames(const std::vector<StmtP>& stmts, std::set<std::string>& out, std::set<std::string> bound);

static void collectFunctionNames(const FunctionP& fn, std::set<std::string>& out, std::set<std::string> bound)
{
    if (!fn)
        return;
    bound.insert(fn->params.begin(), fn->params.end());
    collectNames(fn->body, out, std::move(bound));
}

static void collectNames(const ExprP& e, std::set<std::string>& out, const std::set<std::string>& bound)
{
    if (!e)
        return;
    if ((e->kind == ExprKind::Local || e->kind == ExprKind::Upvalue) && !bound.count(e->str))
        out.insert(e->str);
    collectNames(e->a, out, bound);
    collectNames(e->b, out, bound);
    for (const ExprP& arg : e->args)
        collectNames(arg, out, bound);
    for (const TableItem& item : e->items)
    {
        collectNames(item.key, out, bound);
        collectNames(item.value, out, bound);
    }
    if (e->func)
        collectFunctionNames(e->func, out, bound);
}

static void collectNames(const std::vector<StmtP>& stmts, std::set<std::string>& out, std::set<std::string> bound)
{
    for (const StmtP& s : stmts)
    {
        if (!s)
            continue;
        for (const ExprP& x : s->targets)
            collectNames(x, out, bound);
        for (const ExprP& x : s->values)
            collectNames(x, out, bound);
        if (s->kind == StmtKind::LocalFunction)
            bound.insert(s->names.begin(), s->names.end());
        if (s->kind != StmtKind::Repeat)
            collectNames(s->expr, out, bound);
        if (s->func)
            collectFunctionNames(s->func, out, bound);
        for (const IfClause& c : s->clauses)
        {
            collectNames(c.cond, out, bound);
            collectNames(c.body, out, bound);
        }
        collectNames(s->elseBody, out, bound);
        if (s->kind == StmtKind::Repeat)
        {
            // the until condition sees the body's locals
            std::vector<StmtP> withCond = s->body;
            StmtP cond = mkStmt(StmtKind::Call);
            cond->expr = s->expr;
            withCond.push_back(cond);
            collectNames(withCond, out, bound);
        }
        else if (s->kind == StmtKind::NumFor || s->kind == StmtKind::GenFor)
        {
            std::set<std::string> inner = bound;
            inner.insert(s->names.begin(), s->names.end());
            collectNames(s->body, out, std::move(inner));
        }
        else
            collectNames(s->body, out, bound);
        if (s->kind == StmtKind::Local)
            bound.insert(s->names.begin(), s->names.end());
    }
}

static void collectNames(const ExprP& e, std::set<std::string>& out)
{
    collectNames(e, out, std::set<std::string>());
}

static void collectNames(const std::vector<StmtP>& stmts, std::set<std::string>& out)
{
    collectNames(stmts, out, std::set<std::string>());
}

static int declaredBy(const StmtP& s)
{
    if (s->kind == StmtKind::Local || s->kind == StmtKind::LocalFunction)
        return std::max<int>(1, int(s->names.size()));
    return 0;
}

// Reach of each statement of a block: the last statement referencing a local it declares (itself if it
// declares none; n for the tail expression). Uses are resolved by name.
static std::vector<int> reachOfDecls(const std::vector<StmtP>& block, const ExprP& tail)
{
    const int n = int(block.size());
    // statements referencing each name, in order (n for the tail expression)
    std::map<std::string, std::vector<int>> refsTo;
    for (int j = 0; j < n; ++j)
    {
        std::set<std::string> refs;
        collectNames(std::vector<StmtP>{block[j]}, refs);
        for (const std::string& name : refs)
            refsTo[name].push_back(j);
    }
    if (tail)
    {
        std::set<std::string> refs;
        collectNames(tail, refs);
        for (const std::string& name : refs)
            refsTo[name].push_back(n);
    }
    // declarations of each name in this block: a later one shadows the earlier, so the earlier's uses
    // end at the redeclaring statement (whose value may still read it)
    std::map<std::string, std::vector<int>> declsOf;
    for (int j = 0; j < n; ++j)
        if (block[j]->kind == StmtKind::Local || block[j]->kind == StmtKind::LocalFunction)
            for (const std::string& name : block[j]->names)
                declsOf[name].push_back(j);

    // reach of each statement: the last statement referencing a local it declares (itself if none)
    std::vector<int> reachOf(n);
    for (int j = 0; j < n; ++j)
    {
        reachOf[j] = j;
        if (block[j]->kind != StmtKind::Local && block[j]->kind != StmtKind::LocalFunction)
            continue;
        for (const std::string& name : block[j]->names)
        {
            const std::vector<int>& decls = declsOf[name];
            auto next = std::upper_bound(decls.begin(), decls.end(), j);
            int limit = next == decls.end() ? n : *next;
            auto it = refsTo.find(name);
            if (it == refsTo.end())
                continue;
            auto last = std::upper_bound(it->second.begin(), it->second.end(), limit);
            if (last != it->second.begin())
                reachOf[j] = std::max(reachOf[j], *std::prev(last));
        }
    }
    return reachOf;
}

static constexpr int kLocalBudget = 150; // leaves room for temporaries below Luau's limit of 200
static constexpr int kDoGroup = 40;

static void scopeLocalsIn(std::vector<StmtP>& block, int outer, const ExprP& tail);

static void scopeLocalsInFunction(const FunctionP& fn)
{
    if (fn)
        scopeLocalsIn(fn->body, int(fn->params.size()), nullptr);
}

static void scopeLocalsInExpr(const ExprP& e)
{
    if (!e)
        return;
    if (e->kind == ExprKind::Function)
        scopeLocalsInFunction(e->func);
    scopeLocalsInExpr(e->a);
    scopeLocalsInExpr(e->b);
    for (const ExprP& arg : e->args)
        scopeLocalsInExpr(arg);
    for (const TableItem& item : e->items)
    {
        scopeLocalsInExpr(item.key);
        scopeLocalsInExpr(item.value);
    }
}

// tail: an expression evaluated after the block that still sees its locals (`until` of a repeat)
static void scopeLocalsIn(std::vector<StmtP>& block, int outer, const ExprP& tail)
{
    int own = 0;
    for (const StmtP& s : block)
        own += declaredBy(s);

    // splitting only helps when this block declares more than one group holds (otherwise each `do` body
    // would be over the budget again and be wrapped again)
    if (outer + own > kLocalBudget && own > kDoGroup)
    {
        const int n = int(block.size());
        const std::vector<int> reachOf = reachOfDecls(block, tail);

        // Plan with declarations living longer than `span` statements kept in this block; the statements
        // between them are cut into the shortest runs whose locals die inside the run, and consecutive runs
        // are grouped into `do` blocks. Returns the most locals active at once.
        auto plan = [&](int span, std::vector<StmtP>& result) {
            int kept = outer, peak = outer;
            std::vector<StmtP> group;
            int groupDecls = 0;
            auto closeGroup = [&]() {
                if (groupDecls > 0)
                {
                    StmtP d = mkStmt(StmtKind::Do);
                    d->body = std::move(group);
                    result.push_back(d);
                }
                else
                    result.insert(result.end(), group.begin(), group.end());
                group.clear();
                groupDecls = 0;
            };
            int j = 0;
            while (j < n)
            {
                if (declaredBy(block[j]) > 0 && reachOf[j] - j > span)
                {
                    closeGroup();
                    result.push_back(block[j]);
                    kept += declaredBy(block[j]);
                    peak = std::max(peak, kept);
                    j++;
                    continue;
                }
                // the shortest run from j that closes before the next kept declaration
                int reach = j, end = -1;
                for (int k = j; k < n; ++k)
                {
                    if (k > j && declaredBy(block[k]) > 0 && reachOf[k] - k > span)
                        break;
                    reach = std::max(reach, reachOf[k]);
                    if (reach <= k)
                    {
                        end = k;
                        break;
                    }
                }
                if (end < 0)
                {
                    // cannot close: the statement stays in this block with its locals
                    closeGroup();
                    result.push_back(block[j]);
                    kept += declaredBy(block[j]);
                    peak = std::max(peak, kept);
                    j++;
                    continue;
                }
                int decls = 0;
                for (int k = j; k <= end; ++k)
                    decls += declaredBy(block[k]);
                if (groupDecls > 0 && groupDecls + decls > kDoGroup)
                    closeGroup();
                for (int k = j; k <= end; ++k)
                    group.push_back(block[k]);
                groupDecls += decls;
                peak = std::max(peak, kept + groupDecls);
                j = end + 1;
            }
            closeGroup();
            return peak;
        };

        std::vector<StmtP> best;
        int bestPeak = INT_MAX;
        for (int span : {n, 256, 128, 64, 32, 16, 8, 4, 2, 1, 0})
        {
            std::vector<StmtP> result;
            int peak = plan(span, result);
            if (peak < bestPeak)
            {
                bestPeak = peak;
                best = std::move(result);
            }
            if (bestPeak <= kLocalBudget)
                break;
        }
        bool wrapsAll = best.size() == 1 && best[0]->kind == StmtKind::Do && best[0]->body.size() == block.size();
        if (!wrapsAll && bestPeak < outer + own)
            block = std::move(best);
    }

    int active = outer;
    for (const StmtP& s : block)
    {
        for (const ExprP& x : s->targets)
            scopeLocalsInExpr(x);
        for (const ExprP& x : s->values)
            scopeLocalsInExpr(x);
        scopeLocalsInExpr(s->expr);
        if (s->func)
            scopeLocalsInFunction(s->func);
        for (IfClause& c : s->clauses)
        {
            scopeLocalsInExpr(c.cond);
            scopeLocalsIn(c.body, active, nullptr);
        }
        scopeLocalsIn(s->elseBody, active, nullptr);
        int loopRegs = s->kind == StmtKind::NumFor || s->kind == StmtKind::GenFor ? int(s->names.size()) + 3 : 0;
        scopeLocalsIn(s->body, active + loopRegs, s->kind == StmtKind::Repeat ? s->expr : nullptr);
        active += declaredBy(s);
    }
}

static void scopeLocals(const FunctionP& fn)
{
    scopeLocalsInFunction(fn);
}

// ----- globals hidden by a local of the same name -----
//
// The source's `do ... end` blocks are not in the bytecode, so their locals end up in the enclosing block.
// With debug info a local keeps its source name, and a global of that name referenced after the source's
// block ended would be read through the local instead (`do local a = 1 end; print(a)`). Such a local is
// closed again: the shortest run of statements from its declaration whose locals are not referenced
// after the run is wrapped in `do ... end`.

static void collectGlobals(const ExprP& e, std::set<std::string>& out);
static void collectGlobals(const std::vector<StmtP>& stmts, std::set<std::string>& out);

static void collectGlobals(const ExprP& e, std::set<std::string>& out)
{
    if (!e)
        return;
    if (e->kind == ExprKind::Global)
        out.insert(e->str);
    collectGlobals(e->a, out);
    collectGlobals(e->b, out);
    for (const ExprP& arg : e->args)
        collectGlobals(arg, out);
    for (const TableItem& item : e->items)
    {
        collectGlobals(item.key, out);
        collectGlobals(item.value, out);
    }
    if (e->func)
        collectGlobals(e->func->body, out);
}

static void collectGlobals(const std::vector<StmtP>& stmts, std::set<std::string>& out)
{
    for (const StmtP& s : stmts)
    {
        if (!s)
            continue;
        for (const ExprP& x : s->targets)
            collectGlobals(x, out);
        for (const ExprP& x : s->values)
            collectGlobals(x, out);
        collectGlobals(s->expr, out);
        if (s->func)
            collectGlobals(s->func->body, out);
        for (const IfClause& c : s->clauses)
        {
            collectGlobals(c.cond, out);
            collectGlobals(c.body, out);
        }
        collectGlobals(s->elseBody, out);
        collectGlobals(s->body, out);
    }
}

static void unshadowGlobalsIn(std::vector<StmtP>& block, const ExprP& tail);

static void unshadowGlobalsInExpr(const ExprP& e)
{
    if (!e)
        return;
    if (e->kind == ExprKind::Function && e->func)
        unshadowGlobalsIn(e->func->body, nullptr);
    unshadowGlobalsInExpr(e->a);
    unshadowGlobalsInExpr(e->b);
    for (const ExprP& arg : e->args)
        unshadowGlobalsInExpr(arg);
    for (const TableItem& item : e->items)
    {
        unshadowGlobalsInExpr(item.key);
        unshadowGlobalsInExpr(item.value);
    }
}

// tail: an expression evaluated after the block that still sees its locals (`until` of a repeat)
static void unshadowGlobalsIn(std::vector<StmtP>& block, const ExprP& tail)
{
    for (const StmtP& s : block)
    {
        for (const ExprP& x : s->targets)
            unshadowGlobalsInExpr(x);
        for (const ExprP& x : s->values)
            unshadowGlobalsInExpr(x);
        if (s->kind != StmtKind::Repeat)
            unshadowGlobalsInExpr(s->expr);
        if (s->func)
            unshadowGlobalsIn(s->func->body, nullptr);
        for (IfClause& c : s->clauses)
        {
            unshadowGlobalsInExpr(c.cond);
            unshadowGlobalsIn(c.body, nullptr);
        }
        unshadowGlobalsIn(s->elseBody, nullptr);
        unshadowGlobalsIn(s->body, s->kind == StmtKind::Repeat ? s->expr : nullptr);
        if (s->kind == StmtKind::Repeat)
            unshadowGlobalsInExpr(s->expr);
    }

    // each wrap removes statements from this block, so this terminates
    for (;;)
    {
        const int n = int(block.size());
        // globals referenced by each statement (n: the tail expression)
        std::vector<std::set<std::string>> globals(n + 1);
        bool any = false;
        for (int j = 0; j < n; ++j)
        {
            collectGlobals(std::vector<StmtP>{block[j]}, globals[j]);
            any |= !globals[j].empty();
        }
        if (tail)
        {
            collectGlobals(tail, globals[n]);
            any |= !globals[n].empty();
        }
        if (!any)
            return;

        const std::vector<int> reachOf = reachOfDecls(block, tail);
        bool wrapped = false;
        // the latest declaration of each name so far
        std::map<std::string, int> visible;
        for (int j = 0; j <= n && !wrapped; ++j)
        {
            for (const std::string& name : globals[j])
            {
                auto it = visible.find(name);
                if (it == visible.end())
                    continue;
                const int d = it->second;
                int reach = d;
                for (int k = d; k <= reach && k < n; ++k)
                    reach = std::max(reach, reachOf[k]);
                if (reach >= j)
                    continue; // still referenced: cannot close before the global is read
                StmtP doStmt = mkStmt(StmtKind::Do);
                doStmt->body.assign(block.begin() + d, block.begin() + reach + 1);
                block.erase(block.begin() + d, block.begin() + reach + 1);
                block.insert(block.begin() + d, doStmt);
                wrapped = true;
                break;
            }
            if (!wrapped && j < n && (block[j]->kind == StmtKind::Local || block[j]->kind == StmtKind::LocalFunction))
                for (const std::string& name : block[j]->names)
                    visible[name] = j;
        }
        if (!wrapped)
            return;
    }
}

static void unshadowGlobals(const FunctionP& fn)
{
    if (fn)
        unshadowGlobalsIn(fn->body, nullptr);
}

ExprP negate(const ExprP& e)
{
    if (e->kind == ExprKind::UnOp && e->str == "not")
        return e->a;
    if (e->kind == ExprKind::True)
        return mkExpr(ExprKind::False);
    if (e->kind == ExprKind::False || e->kind == ExprKind::Nil)
        return mkExpr(ExprKind::True);
    if (e->kind == ExprKind::BinOp)
    {
        if (e->str == "==")
            return mkBinOp("~=", e->a, e->b);
        if (e->str == "~=")
            return mkBinOp("==", e->a, e->b);
        // De Morgan: only truthiness matters for the result of `not`
        if (e->str == "and")
            return mkBinOp("or", negate(e->a), negate(e->b));
        if (e->str == "or")
            return mkBinOp("and", negate(e->a), negate(e->b));
    }
    return mkUnOp("not", e);
}

// Does e always evaluate to true or false (never another value)?
bool isBooleanValued(const ExprP& e)
{
    switch (e->kind)
    {
    case ExprKind::True:
    case ExprKind::False:
        return true;
    case ExprKind::UnOp:
        return e->str == "not";
    case ExprKind::BinOp:
        if (e->str == "==" || e->str == "~=" || e->str == "<" || e->str == "<=" || e->str == ">" || e->str == ">=")
            return true;
        if (e->str == "and" || e->str == "or")
            return isBooleanValued(e->a) && isBooleanValued(e->b);
        return false;
    default:
        return false;
    }
}

// mkAnd/mkOr simplify by truthiness and are only valid where the result is used as a condition.
// The value forms keep the exact result: `x and true` is not `x` unless x is a boolean.
ExprP mkAndValue(const ExprP& a, const ExprP& b)
{
    if (a->kind == ExprKind::True)
        return b;
    if (a->kind == ExprKind::False)
        return a;
    if (b->kind == ExprKind::True && isBooleanValued(a))
        return a;
    return mkBinOp("and", a, b);
}

ExprP mkOrValue(const ExprP& a, const ExprP& b)
{
    if (a->kind == ExprKind::False)
        return b;
    if (a->kind == ExprKind::True)
        return a;
    if (b->kind == ExprKind::False && isBooleanValued(a))
        return a;
    return mkBinOp("or", a, b);
}

ExprP mkAnd(const ExprP& a, const ExprP& b)
{
    if (a->kind == ExprKind::True)
        return b;
    if (b->kind == ExprKind::True)
        return a;
    if (a->kind == ExprKind::False)
        return a;
    return mkBinOp("and", a, b);
}

ExprP mkOr(const ExprP& a, const ExprP& b)
{
    if (a->kind == ExprKind::False)
        return b;
    if (b->kind == ExprKind::False)
        return a;
    if (a->kind == ExprKind::True)
        return a;
    return mkBinOp("or", a, b);
}

// ---------------------------------------------------------------------------
// Per-proto register analysis: uses/defs, multret pairing, liveness
// ---------------------------------------------------------------------------

struct Analysis
{
    const Module& m;
    const Proto& p;
    std::vector<Insn> insns;
    CFG cfg;
    std::vector<std::vector<int>> uses;
    std::vector<std::vector<int>> defs;
    std::vector<int> multretBase; // for CALL B=0 / RETURN B=0 / SETLIST C=0: first register of the multret producer
    std::vector<int> builtinOfCall; // per CALL: the builtin id of the FASTCALL guarding it, or -1
    std::vector<std::vector<char>> liveIn;
    std::vector<std::vector<char>> liveOut;
    int numRegs = 0;

    Analysis(const Module& module, const Proto& proto)
        : m(module)
        , p(proto)
    {
        insns = decodeProto(p);
        cfg = buildCFG(insns, false);
        numRegs = std::max<int>(std::max<int>(p.maxstacksize, p.numparams), 1) + 8;
        computeAccess();
        // malformed bytecode can name registers past maxstacksize: size every register table to cover
        // all register operands (A/B/C fields are at most 255) and every register an instruction accesses
        for (size_t i = 0; i < insns.size(); ++i)
        {
            const Insn& in = insns[i];
            numRegs = std::max(numRegs, std::max({int(in.a), int(in.b), int(in.c)}) + 1);
            for (const Capture& cap : in.captures)
                numRegs = std::max(numRegs, int(cap.index) + 1);
            for (int r : uses[i])
                numRegs = std::max(numRegs, r + 1);
            for (int r : defs[i])
                numRegs = std::max(numRegs, r + 1);
        }
        computeLiveness();
        computeBuiltins();
    }

    // A FASTCALL skips over the fallback sequence and the CALL itself, so the CALL it belongs to is the
    // instruction right before the skip target.
    void computeBuiltins()
    {
        builtinOfCall.assign(insns.size(), -1);
        for (const Insn& in : insns)
        {
            if (!isFastCallOp(in.op) || in.op == LOP_FASTPCALL || in.jumpTarget < 0)
                continue;
            int idx = insnIndexAtPc(insns, uint32_t(in.jumpTarget));
            if (idx > 0 && (insns[idx - 1].op == LOP_CALL || insns[idx - 1].op == LOP_CALLFB))
                builtinOfCall[idx - 1] = in.a;
        }
    }

    int idxOfPc(int pc) const
    {
        int idx = insnIndexAtPc(insns, uint32_t(pc));
        if (idx < 0)
        {
            if (size_t(pc) == p.code.size())
                return int(insns.size());
            throw LiftError("jump into the middle of an instruction at pc " + std::to_string(pc));
        }
        return idx;
    }

    int targetIdx(int insnIdx) const
    {
        return idxOfPc(insns[insnIdx].jumpTarget);
    }

    void computeAccess()
    {
        uses.assign(insns.size(), {});
        defs.assign(insns.size(), {});
        multretBase.assign(insns.size(), -1);

        int producer = -1;

        for (size_t i = 0; i < insns.size(); ++i)
        {
            const Insn& in = insns[i];
            std::vector<int>& u = uses[i];
            std::vector<int>& d = defs[i];
            const int a = in.a, b = in.b, c = in.c;

            auto useRange = [&](int from, int to) {
                for (int r = from; r <= to; ++r)
                    u.push_back(r);
            };

            switch (in.op)
            {
            case LOP_LOADNIL:
            case LOP_LOADB:
            case LOP_LOADN:
            case LOP_LOADK:
            case LOP_LOADKX:
            case LOP_GETGLOBAL:
            case LOP_GETUPVAL:
            case LOP_GETIMPORT:
            case LOP_NEWTABLE:
            case LOP_DUPTABLE:
                d.push_back(a);
                break;
            case LOP_MOVE:
            case LOP_GETTABLEKS:
            case LOP_GETTABLEN:
            case LOP_NOT:
            case LOP_MINUS:
            case LOP_LENGTH:
            case LOP_ADDK:
            case LOP_SUBK:
            case LOP_MULK:
            case LOP_DIVK:
            case LOP_IDIVK:
            case LOP_MODK:
            case LOP_POWK:
            case LOP_ANDK:
            case LOP_ORK:
            case LOP_GETUDATAKS:
                u.push_back(b);
                d.push_back(a);
                break;
            case LOP_SUBRK:
            case LOP_DIVRK:
                u.push_back(c);
                d.push_back(a);
                break;
            case LOP_SETGLOBAL:
            case LOP_SETUPVAL:
                u.push_back(a);
                break;
            case LOP_GETTABLE:
            case LOP_ADD:
            case LOP_SUB:
            case LOP_MUL:
            case LOP_DIV:
            case LOP_IDIV:
            case LOP_MOD:
            case LOP_POW:
            case LOP_AND:
            case LOP_OR:
                u.push_back(b);
                u.push_back(c);
                d.push_back(a);
                break;
            case LOP_SETTABLE:
                u.push_back(a);
                u.push_back(b);
                u.push_back(c);
                break;
            case LOP_SETTABLEKS:
            case LOP_SETTABLEN:
            case LOP_SETUDATAKS:
                u.push_back(a);
                u.push_back(b);
                break;
            case LOP_CONCAT:
                useRange(b, c);
                d.push_back(a);
                break;
            case LOP_NEWCLOSURE:
            case LOP_DUPCLOSURE:
                for (const Capture& cap : in.captures)
                    if (cap.type == LCT_VAL || cap.type == LCT_REF)
                        u.push_back(cap.index);
                d.push_back(a);
                break;
            case LOP_NAMECALL:
            case LOP_NAMECALLUDATA:
                u.push_back(b);
                d.push_back(a);
                d.push_back(a + 1);
                break;
            case LOP_CALL:
            case LOP_CALLFB:
                if (b == 0)
                {
                    if (producer < 0)
                        throw LiftError("CALL with MULTRET arguments has no producer at pc " + std::to_string(in.pc));
                    multretBase[i] = producer;
                    useRange(a, producer);
                }
                else
                {
                    useRange(a, a + b - 1);
                }
                producer = -1;
                if (c == 0)
                {
                    d.push_back(a);
                    producer = a;
                }
                else
                {
                    for (int r = 0; r < c - 1; ++r)
                        d.push_back(a + r);
                }
                break;
            case LOP_RETURN:
                if (b == 0)
                {
                    if (producer < 0)
                        throw LiftError("RETURN with MULTRET has no producer at pc " + std::to_string(in.pc));
                    multretBase[i] = producer;
                    useRange(a, producer);
                }
                else
                {
                    useRange(a, a + b - 2);
                }
                producer = -1;
                break;
            case LOP_SETLIST:
                u.push_back(a);
                if (c == 0)
                {
                    if (producer < 0)
                        throw LiftError("SETLIST with MULTRET has no producer at pc " + std::to_string(in.pc));
                    multretBase[i] = producer;
                    useRange(b, producer);
                }
                else
                {
                    useRange(b, b + c - 2);
                }
                producer = -1;
                break;
            case LOP_GETVARARGS:
                if (b == 0)
                {
                    d.push_back(a);
                    producer = a;
                }
                else
                {
                    for (int r = 0; r < b - 1; ++r)
                        d.push_back(a + r);
                }
                break;
            case LOP_JUMPIF:
            case LOP_JUMPIFNOT:
            case LOP_JUMPXEQKNIL:
            case LOP_JUMPXEQKB:
            case LOP_JUMPXEQKN:
            case LOP_JUMPXEQKS:
            case LOP_CMPPROTO:
                u.push_back(a);
                break;
            case LOP_JUMPIFEQ:
            case LOP_JUMPIFLE:
            case LOP_JUMPIFLT:
            case LOP_JUMPIFNOTEQ:
            case LOP_JUMPIFNOTLE:
            case LOP_JUMPIFNOTLT:
                u.push_back(a);
                u.push_back(int(in.aux));
                break;
            case LOP_FORNPREP:
            case LOP_FORNLOOP:
                useRange(a, a + 2);
                d.push_back(a + 2);
                break;
            case LOP_FORGPREP:
            case LOP_FORGPREP_NEXT:
            case LOP_FORGPREP_INEXT:
                useRange(a, a + 2);
                break;
            case LOP_FORGLOOP:
            {
                useRange(a, a + 2);
                int n = int(in.aux & 0xff);
                d.push_back(a + 2);
                for (int r = 0; r < n; ++r)
                    d.push_back(a + 3 + r);
                break;
            }
            default:
                // no register traffic: NOP, BREAK, CLOSEUPVALS, JUMP*, PREPVARARGS, COVERAGE, CAPTURE, FASTCALL*
                break;
            }
        }
    }

    void computeLiveness()
    {
        const size_t nb = cfg.blocks.size();
        liveIn.assign(nb, std::vector<char>(numRegs, 0));
        liveOut.assign(nb, std::vector<char>(numRegs, 0));

        std::vector<std::vector<char>> gen(nb, std::vector<char>(numRegs, 0));
        std::vector<std::vector<char>> kill(nb, std::vector<char>(numRegs, 0));

        for (const Block& b : cfg.blocks)
        {
            for (int i = b.begin; i < b.end; ++i)
            {
                for (int r : uses[i])
                    if (r < numRegs && !kill[b.id][r])
                        gen[b.id][r] = 1;
                for (int r : defs[i])
                    if (r < numRegs)
                        kill[b.id][r] = 1;
            }
        }

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (size_t bi = nb; bi-- > 0;)
            {
                const Block& b = cfg.blocks[bi];
                std::vector<char> out(numRegs, 0);
                for (const Edge& e : b.succs)
                    for (int r = 0; r < numRegs; ++r)
                        out[r] |= liveIn[e.to][r];

                std::vector<char> in(numRegs, 0);
                for (int r = 0; r < numRegs; ++r)
                    in[r] = gen[bi][r] | (out[r] & !kill[bi][r]);

                if (out != liveOut[bi] || in != liveIn[bi])
                {
                    liveOut[bi] = out;
                    liveIn[bi] = in;
                    changed = true;
                }
            }
        }
    }

    bool usesReg(int idx, int r) const
    {
        return std::find(uses[idx].begin(), uses[idx].end(), r) != uses[idx].end();
    }

    bool defsReg(int idx, int r) const
    {
        return std::find(defs[idx].begin(), defs[idx].end(), r) != defs[idx].end();
    }

    // Is register r live right before instruction idx? idx == insns.size() means the end of the function.
    bool liveAt(int idx, int r) const
    {
        if (idx >= int(insns.size()) || r >= numRegs)
            return false;
        const Block& b = cfg.blockOf(idx);
        for (int i = idx; i < b.end; ++i)
        {
            if (usesReg(i, r))
                return true;
            if (defsReg(i, r))
                return false;
        }
        return liveOut[b.id][r] != 0;
    }

    bool isTableFill(int idx, int tableReg) const
    {
        const Insn& in = insns[idx];
        switch (in.op)
        {
        case LOP_SETTABLEKS:
        case LOP_SETTABLE:
        case LOP_SETTABLEN:
            return in.b == tableReg && in.a != tableReg && (in.op != LOP_SETTABLE || in.c != tableReg);
        case LOP_SETLIST:
            return in.a == tableReg;
        default:
            return false;
        }
    }

    struct UseInfo
    {
        int count = 0;
        bool escapes = false;
    };

    // Count the reads of the value defined for register r by instruction defIdx.
    // Table fills (SET* into a freshly created table) are not counted so constructors can be folded.
    UseInfo countUses(int defIdx, int r) const
    {
        return countUsesFrom(defIdx + 1, r, insns[defIdx].op == LOP_NEWTABLE || insns[defIdx].op == LOP_DUPTABLE);
    }

    // Count the read sites of register r reachable from instruction startIdx before it is written
    // again, following control flow. Loop instructions re-reading their setup registers do not count.
    UseInfo countUsesFrom(int startIdx, int r, bool table) const
    {
        UseInfo info;
        if (startIdx >= int(insns.size()) || r >= numRegs)
            return info;

        std::vector<char> visited(cfg.blocks.size(), 0);
        std::vector<int> work;

        auto scan = [&](int from, int blockId) {
            const Block& b = cfg.blocks[blockId];
            for (int i = from; i < b.end; ++i)
            {
                const Insn& in = insns[i];
                bool loopReread = (in.op == LOP_FORNLOOP || in.op == LOP_FORGLOOP) && r >= in.a && r <= in.a + 2;
                if (usesReg(i, r) && !loopReread && !(table && isTableFill(i, r)))
                    info.count++;
                if (defsReg(i, r))
                    return;
            }
            if (!liveOut[blockId][r])
                return;
            for (const Edge& e : b.succs)
                if (!visited[e.to])
                {
                    visited[e.to] = 1;
                    work.push_back(e.to);
                }
        };

        int startBlock = cfg.blockOfInsn[startIdx];
        scan(startIdx, startBlock);
        while (!work.empty())
        {
            int blockId = work.back();
            work.pop_back();
            if (!liveIn[blockId][r])
                continue;
            scan(cfg.blocks[blockId].begin, blockId);
        }
        return info;
    }

    std::set<int> writtenIn(int beginIdx, int endIdx) const
    {
        std::set<int> regs;
        for (int i = std::max(beginIdx, 0); i < endIdx && i < int(insns.size()); ++i)
            for (int r : defs[i])
                regs.insert(r);
        return regs;
    }
};

// ---------------------------------------------------------------------------
// Lifter
// ---------------------------------------------------------------------------

struct Pending
{
    ExprP expr;
    int defIdx = -1;
    std::string declName; // non-empty: materializes as a declaration or assignment of this variable
    bool isDecl = false;
    std::string method; // NAMECALL: expr is the object, method is the name
    int nresults = 1;   // multi-result call kept pending for a generic for
};

struct VarInfo
{
    std::string name;
    int scope = -1;
    // sticky variables are real locals (debug names, parameters, captured or loop-carried values):
    // every later write to the register is an assignment. Non-sticky ones are temporaries that were
    // promoted because they are read more than once; the register may be reused for other temporaries.
    bool sticky = false;
    // captured by value: the compiler proved the local is never assigned again, so a later write to the
    // register starts a different variable
    bool immutable = false;
    // end of the debug local range the name came from (inlined functions leave named locals whose
    // register is reused afterwards)
    uint32_t debugEndPc = 0xffffffffu;
    // captured by reference by a closure: every write must stay an assignment the closure observes
    bool byRef = false;
};

// A jump out of a loop to a point beyond its exit (typically an inlined `return`). It becomes
// `flag = true; break` inside the loop and `if not flag then ... end` around the skipped code.
struct Escape
{
    int target = -1;
    std::string flag;
};

struct LoopCtx
{
    int breakTarget = -1;    // insn index reached by `break`
    int continueTarget = -1; // insn index reached by `continue`
    int headerIdx = -1;      // first instruction of the loop
    bool untilAllowed = false;
    std::vector<StmtP>* bodyOut = nullptr; // statement list of the loop body's top level
    bool sawContinue = false;            // a `continue` targets this loop (rules out repeat/until)
    bool sawUntil = false;
    ExprP untilCond;
    std::optional<Escape> escape;
};

struct CondChain
{
    ExprP cond;   // condition under which control reaches thenStart
    int thenStart = -1;
    int falseTarget = -1;
    int count = 0; // number of jumps in the chain
};

// Shared across every function of a module so generated names never collide.
struct NameContext
{
    int counter = 0;
    std::set<std::string> reserved; // global names read or written anywhere in the module
    std::set<std::string> methods;  // names invoked with `obj:name(...)` anywhere in the module
    std::set<std::string> taken;    // every variable name handed out in the module

    // A generated variable name and what its values look like. The variable is renamed at the end
    // when every value stored in it carries the same descriptive hint (`r_LocalPlayer` for a
    // variable that only ever holds `Players.LocalPlayer`).
    struct Candidate
    {
        std::string hint;  // descriptive name so far, empty while the variable only held nil
        bool bad = false;  // a value without a hint, or with a different one, was stored
    };
    std::map<std::string, Candidate> candidates;
};

// What a value expression obviously is, for naming the variable that holds it.
// Only forms whose meaning is certain: `game:GetService("X")`, `Instance.new("X")`,
// `x:FindFirstChild("X")`, `Vector3.new(...)`, `require(path.X)` and `parent.X`.
std::string valueNameHint(const ExprP& e)
{
    auto stringArg = [](const ExprP& call) -> std::string {
        if (call->args.empty() || call->args[0]->kind != ExprKind::String)
            return "";
        return call->args[0]->str;
    };
    auto lastKey = [](ExprP x) -> std::string {
        if (x && x->kind == ExprKind::Index && x->b->kind == ExprKind::String)
            return x->b->str;
        return "";
    };

    std::string hint;
    switch (e->kind)
    {
    case ExprKind::MethodCall:
    {
        static const char* lookups[] = {"GetService", "FindFirstChild", "WaitForChild", "FindFirstChildOfClass", "FindFirstChildWhichIsA",
            "FindFirstAncestor", "FindFirstAncestorOfClass", "FindFirstAncestorWhichIsA", "GetAttribute", "GetEngineFeature", "GetFastFlag",
            "GetFastInt", "GetFastString", "DefineFastFlag", "DefineFastInt", "DefineFastString"};
        for (const char* name : lookups)
            if (e->str == name)
                hint = stringArg(e);
        // signal.Died:Connect(fn) -> DiedConnection
        if ((e->str == "Connect" || e->str == "ConnectParallel" || e->str == "Once") && !lastKey(e->a).empty())
            hint = lastKey(e->a) + "Connection";
        break;
    }
    case ExprKind::Call:
    {
        const ExprP& fn = e->a;
        if (fn->kind == ExprKind::Index && fn->a->kind == ExprKind::Global && fn->b->kind == ExprKind::String)
        {
            if (fn->a->str == "Instance" && fn->b->str == "new")
                hint = stringArg(e); // Instance.new("Sound")
            else if (fn->b->str == "new" || fn->b->str == "fromRGB" || fn->b->str == "fromScale" || fn->b->str == "fromOffset")
                hint = fn->a->str; // Vector3.new(...), Color3.fromRGB(...)
        }
        else if (fn->kind == ExprKind::Global && fn->str == "require" && !e->args.empty())
        {
            // require(script.Parent.Foo) / require(folder:WaitForChild("Foo")) -> FooModule
            const ExprP& arg = e->args[0];
            std::string base = lastKey(arg);
            if (base.empty() && arg->kind == ExprKind::MethodCall)
                base = valueNameHint(arg);
            if (!base.empty())
                hint = base + "Module";
        }
        break;
    }
    case ExprKind::Index:
        hint = lastKey(e); // workspace.Part, script.Parent
        break;
    default:
        break;
    }

    // generic getters: storage.getItem("best_times"), x:FindValue("name"), loadAsset("id")
    if (hint.empty() && (e->kind == ExprKind::Call || e->kind == ExprKind::MethodCall))
    {
        std::string fname;
        if (e->kind == ExprKind::MethodCall)
            fname = e->str;
        else if (e->a->kind == ExprKind::Global)
            fname = e->a->str;
        else if (e->a->kind == ExprKind::Index && e->a->b->kind == ExprKind::String)
            fname = e->a->b->str;

        static const char* prefixes[] = {"get", "Get", "find", "Find", "wait", "Wait", "load", "Load", "fetch", "Fetch", "read", "Read", "lookup", "Lookup"};
        bool getter = false;
        for (const char* p : prefixes)
            if (fname.rfind(p, 0) == 0 && fname.size() > strlen(p))
                getter = true;

        if (getter && !e->args.empty() && e->args[0]->kind == ExprKind::String)
        {
            // turn the literal into an identifier: "best_times" -> best_times, "my-key" -> my_key
            std::string s;
            for (unsigned char ch : e->args[0]->str)
                s += (isalnum(ch) || ch == '_') ? char(ch) : '_';
            while (!s.empty() && isdigit((unsigned char)s[0]))
                s.erase(0, 1);
            hint = s;
        }
    }

    if (hint.size() > 48 || !isIdentifier(hint))
        return "";
    return hint;
}

// Rename variables throughout a lifted function, including nested closures.
void renameAll(const ExprP& e, const std::map<std::string, std::string>& map);
void renameAll(std::vector<StmtP>& body, const std::map<std::string, std::string>& map);

void renameAll(FunctionBody& fn, const std::map<std::string, std::string>& map)
{
    for (std::string& p : fn.params)
    {
        auto it = map.find(p);
        if (it != map.end())
            p = it->second;
    }
    renameAll(fn.body, map);
}

void renameAll(const ExprP& e, const std::map<std::string, std::string>& map)
{
    if (!e)
        return;
    if (e->kind == ExprKind::Local || e->kind == ExprKind::Upvalue)
    {
        auto it = map.find(e->str);
        if (it != map.end())
            e->str = it->second;
    }
    renameAll(e->a, map);
    renameAll(e->b, map);
    for (const ExprP& arg : e->args)
        renameAll(arg, map);
    for (const TableItem& item : e->items)
    {
        renameAll(item.key, map);
        renameAll(item.value, map);
    }
    if (e->func)
        renameAll(*e->func, map);
}

void renameAll(std::vector<StmtP>& body, const std::map<std::string, std::string>& map)
{
    for (const StmtP& s : body)
    {
        for (std::string& n : s->names)
        {
            auto it = map.find(n);
            if (it != map.end())
                n = it->second;
        }
        for (const ExprP& t : s->targets)
            renameAll(t, map);
        for (const ExprP& v : s->values)
            renameAll(v, map);
        renameAll(s->expr, map);
        if (s->func)
            renameAll(*s->func, map);
        for (IfClause& c : s->clauses)
        {
            renameAll(c.cond, map);
            renameAll(c.body, map);
        }
        renameAll(s->elseBody, map);
        renameAll(s->body, map);
    }
}

struct Lifter
{
    const Module& m;
    const Proto& p;
    const LiftOptions& options;
    Analysis an;
    std::vector<std::string> upvalNames;
    NameContext* names;
    std::set<std::string> used; // names visible at this point (reserved globals, enclosing and own locals)
    int forDepth = 0;
    bool selfParam = false; // this function is stored as a method: its first parameter is `self`
    std::vector<int> joinStack;          // join points of the if statements being lifted (jumps to them end the branch)
    std::optional<Escape> pendingEscape; // a loop body jumped past its exit; the enclosing ranges must skip to the target
    std::vector<std::string> escapeFlags; // flags declared at the top of the function for such jumps
    // Targets of forward jumps that could not be structured (each left a `luaudec:` comment). When a
    // function has any, it is lifted again with wrapRegions set: a statement whose lifting leaves such a
    // jump is lifted instead inside a `repeat ... until true` that ends at the target, and the jump becomes
    // `break` (loop unrolling turns the `break`s of a loop into jumps past every copy of its body).
    std::vector<int> failedTargets;
    int fallbacks = 0; // `luaudec:` comments emitted
    bool wrapRegions = false;

    std::vector<std::optional<Pending>> pending;
    std::vector<VarInfo> vars;
    std::vector<int> scopeStack;
    int scopeCounter = 0;
    std::vector<StmtP>* out = nullptr;
    std::map<int, int> declaredIn; // scope id -> locals declared in it so far (Luau allows 200 active ones)
    std::map<int, int> loopEnds; // header idx -> back jump idx
    std::set<int> loopBackJumps;
    std::vector<bool> reachable; // per CFG block: reachable from the function entry
    int exprRegionReg = -1;
    std::vector<int> consuming; // registers consumed by the statement being built

    struct Snapshot
    {
        std::vector<std::optional<Pending>> pending;
        std::vector<VarInfo> vars;
        std::vector<int> scopeStack;
        int scopeCounter;
        int nameCounter;
        std::set<std::string> used;
        std::optional<Escape> pendingEscape;
        std::map<int, int> declaredIn;
        size_t failedCount;
        int fallbacks;
    };

    Lifter(const Module& module, const Proto& proto, const LiftOptions& opts, std::vector<std::string> upvals, NameContext* nameContext,
        const std::set<std::string>& inherited)
        : m(module)
        , p(proto)
        , options(opts)
        , an(module, proto)
        , upvalNames(std::move(upvals))
        , names(nameContext)
        , used(inherited)
    {
        pending.resize(an.numRegs);
        vars.resize(an.numRegs);

        used.insert(names->reserved.begin(), names->reserved.end());
        used.insert(upvalNames.begin(), upvalNames.end());
        for (const DebugLocal& l : p.locals)
            used.insert(l.name);

        for (size_t i = 0; i < an.insns.size(); ++i)
        {
            const Insn& in = an.insns[i];
            if ((in.op == LOP_JUMPBACK || in.op == LOP_JUMPX || in.op == LOP_JUMP) && in.jumpTarget >= 0 && uint32_t(in.jumpTarget) <= in.pc)
            {
                int header = an.idxOfPc(in.jumpTarget);
                auto it = loopEnds.find(header);
                if (it == loopEnds.end() || it->second < int(i))
                    loopEnds[header] = int(i);
            }
        }
        for (auto& kv : loopEnds)
            loopBackJumps.insert(kv.second);

        reachable.assign(an.cfg.blocks.size(), false);
        std::vector<int> work;
        if (!an.cfg.blocks.empty())
        {
            reachable[0] = true;
            work.push_back(0);
        }
        while (!work.empty())
        {
            int b = work.back();
            work.pop_back();
            for (const Edge& e : an.cfg.blocks[b].succs)
                if (e.to >= 0 && e.to < int(reachable.size()) && !reachable[e.to])
                {
                    reachable[e.to] = true;
                    work.push_back(e.to);
                }
        }

        // A loop whose exit jump was threaded to an identical later RETURN leaves its own exit (the RETURN after
        // the back jump) unreached, but isLoopExit maps that jump onto it: the `return` there is what the
        // loop's `until`/`break` continues into, so it must be printed.
        const int n = int(an.insns.size());
        for (int k = 0; k + 1 < n; ++k)
        {
            if (an.insns[k].op != LOP_JUMPBACK || !reachable[an.cfg.blockOfInsn[k]] || an.insns[k + 1].op != LOP_RETURN)
                continue;
            for (int j = 0; j < k; ++j)
                if (an.insns[j].jumpTarget >= 0 && an.targetIdx(j) > k + 1 && sameDestination(k + 1, an.targetIdx(j)) &&
                    reachable[an.cfg.blockOfInsn[j]])
                {
                    reachable[an.cfg.blockOfInsn[k + 1]] = true;
                    break;
                }
        }
    }

    Snapshot snapshot() const
    {
        return Snapshot{pending, vars, scopeStack, scopeCounter, names->counter, used, pendingEscape, declaredIn, failedTargets.size(), fallbacks};
    }

    void restore(const Snapshot& s)
    {
        pending = s.pending;
        vars = s.vars;
        scopeStack = s.scopeStack;
        scopeCounter = s.scopeCounter;
        names->counter = s.nameCounter;
        used = s.used;
        pendingEscape = s.pendingEscape;
        declaredIn = s.declaredIn;
        failedTargets.resize(std::min(failedTargets.size(), s.failedCount));
        fallbacks = s.fallbacks;
    }

    // ----- names and scopes -----

    // A fresh variable name: the hint when it is a free identifier, otherwise the next vN.
    std::string newName(const std::string& hint = std::string())
    {
        if (!hint.empty() && isIdentifier(hint))
        {
            if (!used.count(hint))
                return hint;
            for (int n = 2; n < 10; ++n)
                if (!used.count(hint + "_" + std::to_string(n)))
                    return hint + "_" + std::to_string(n);
        }
        std::string name;
        do
            name = "v" + std::to_string(++names->counter);
        while (used.count(name));
        return name;
    }

    // Name for a register whose pending value is being turned into a variable.
    // The name to declare a debug local under. Inlined functions reuse their locals' names while an earlier
    // copy (another register) is still read: declaring the name again would shadow that variable, so the
    // new one gets a fresh name instead.
    std::string debugName(const DebugLocal* dl, int reg, int idx)
    {
        for (int r = 0; r < int(vars.size()); ++r)
            if (r != reg && vars[r].name == dl->name && an.liveAt(idx, r))
                return newName(dl->name);
        return dl->name;
    }

    std::string pickName(int reg, const Pending& P)
    {
        if (const DebugLocal* dl = debugLocalForDef(reg, P.defIdx))
            return debugName(dl, reg, P.defIdx);
        std::string hint;
        if (P.expr->kind == ExprKind::Function && size_t(P.expr->integer) < m.protos.size())
            hint = m.protos[P.expr->integer].debugname;
        else if (P.expr->kind == ExprKind::Nil)
            hint = closureNameAssignedLater(reg, P.defIdx);
        std::string name = newName(hint);

        // remember what the value is; the variable is renamed at the end if every value it holds agrees
        if (name != hint)
            registerCandidate(name, P.expr);
        return name;
    }

    // `local f; ... function f() end`: a nil placeholder that later receives a named closure.
    std::string closureNameAssignedLater(int reg, int defIdx) const
    {
        for (int i = defIdx + 1; i < int(an.insns.size()); ++i)
        {
            const Insn& in = an.insns[i];
            if (!an.defsReg(i, reg))
                continue;
            uint32_t protoIndex = 0;
            if (in.op == LOP_NEWCLOSURE && size_t(in.d) < p.children.size())
                protoIndex = p.children[in.d];
            else if (in.op == LOP_DUPCLOSURE && size_t(in.d) < p.constants.size() && p.constants[in.d].kind == Constant::Closure)
                protoIndex = p.constants[in.d].closureProto;
            else
                return "";
            return protoIndex < m.protos.size() ? m.protos[protoIndex].debugname : "";
        }
        return "";
    }

    int currentScope() const
    {
        return scopeStack.empty() ? 0 : scopeStack.back();
    }

    void pushScope()
    {
        scopeStack.push_back(++scopeCounter);
    }

    void popScope()
    {
        int id = scopeStack.back();
        scopeStack.pop_back();
        declaredIn.erase(id);
        for (int r = 0; r < int(vars.size()); ++r)
            if (vars[r].scope == id)
                clearVar(r);
    }

    // Forget the variable in a register and release its name unless another register still uses it.
    void clearVar(int reg)
    {
        std::string name = vars[reg].name;
        vars[reg] = VarInfo{};
        if (name.empty() || names->reserved.count(name))
            return;
        for (const VarInfo& v : vars)
            if (v.name == name)
                return;
        for (const std::string& up : upvalNames)
            if (up == name)
                return;
        used.erase(name);
    }

    // locals the printed code has in scope at this point (each takes a register until its block ends)
    int activeLocals() const
    {
        auto at = declaredIn.find(0);
        int n = at == declaredIn.end() ? 0 : at->second;
        for (int id : scopeStack)
        {
            auto it = declaredIn.find(id);
            if (it != declaredIn.end())
                n += it->second;
        }
        return n;
    }

    bool hasVar(int reg) const
    {
        return reg < int(vars.size()) && !vars[reg].name.empty();
    }

    void setVar(int reg, const std::string& name, bool sticky = false)
    {
        vars[reg] = VarInfo{name, currentScope(), sticky};
        used.insert(name);
        names->taken.insert(name);
    }

    // The variable is written after its declaration. It keeps its descriptive name only if the new
    // value carries the same hint (or the variable only held nil so far).
    void noteAssigned(const std::string& name, const ExprP& value = nullptr)
    {
        auto it = names->candidates.find(name);
        if (it == names->candidates.end())
            return;
        NameContext::Candidate& c = it->second;
        std::string hint = value ? valueNameHint(value) : "";
        // nil and an empty table are neutral fallbacks (`best_times = getItem(...) or {}`)
        if (value && (value->kind == ExprKind::Nil || (value->kind == ExprKind::Table && value->items.empty())))
            return;
        if (hint.empty())
            c.bad = true;
        else if (c.hint.empty())
            c.hint = hint;
        else if (c.hint != hint)
            c.bad = true;
    }

    void registerCandidate(const std::string& name, const ExprP& value)
    {
        NameContext::Candidate c;
        if (value && value->kind != ExprKind::Nil)
        {
            c.hint = valueNameHint(value);
            c.bad = c.hint.empty();
        }
        names->candidates[name] = c;
    }

    bool hasStickyVar(int reg) const
    {
        return hasVar(reg) && vars[reg].sticky && !vars[reg].immutable;
    }

    // Is a new write to the register an assignment to the variable it holds (rather than a temporary)?
    bool writeAssignsVar(int reg) const
    {
        if (hasStickyVar(reg) || (hasReusableVar(reg) && vars[reg].scope != currentScope()))
            return true;
        // Luau allows 200 active locals: past the budget, a register's new value reuses the variable the
        // register holds (the register is overwritten, so the old value is gone anyway) instead of declaring
        // yet another local. Not for a variable a closure shares, which would observe the write.
        return hasReusableVar(reg) && !vars[reg].byRef && activeLocals() >= kLocalBudget;
    }

    // A variable a new write to the register may be an assignment to.
    bool hasReusableVar(int reg) const
    {
        return hasVar(reg) && !vars[reg].immutable;
    }

    const DebugLocal* debugLocalAt(int reg, int pc) const
    {
        for (const DebugLocal& l : p.locals)
            if (l.reg == reg && l.startpc <= uint32_t(pc) && uint32_t(pc) < l.endpc)
                return &l;
        return nullptr;
    }

    // The debug local (if any) whose value is produced by the definition of reg at instruction defIdx.
    const DebugLocal* debugLocalForDef(int reg, int defIdx) const
    {
        if (!p.hasDebugInfo)
            return nullptr;

        uint32_t defPc = an.insns[defIdx].pc;
        const DebugLocal* best = nullptr;

        for (const DebugLocal& l : p.locals)
        {
            if (l.reg != reg || l.startpc == l.endpc)
                continue;
            if (l.startpc <= defPc && defPc < l.endpc)
                return &l; // assignment to a live local
            if (l.startpc < defPc)
                continue;
            if (best && best->startpc <= l.startpc)
                continue;

            // the local starts later: make sure nothing else writes the register in between
            bool ok = true;
            for (int i = defIdx + 1; i < int(an.insns.size()) && an.insns[i].pc < l.startpc; ++i)
            {
                if (an.defsReg(i, reg) || !isSimpleInsn(an.insns[i]) || isCondJump(an.insns[i].op))
                {
                    ok = false;
                    break;
                }
            }
            if (ok)
                best = &l;
        }
        return best;
    }

    // ----- statements -----

    void pushStmt(const StmtP& s)
    {
        // a new declaration shadows any earlier variable of the same name: values that still wait to be
        // printed and read the earlier variable have to be printed before it
        if (s->kind == StmtKind::Local || s->kind == StmtKind::LocalFunction)
        {
            for (const std::string& name : s->names)
                for (int r : pendingOrder())
                    if (pending[r] && exprReadsName(pending[r]->expr, name))
                        materialize(r);
            declaredIn[currentScope()] += std::max<int>(1, int(s->names.size()));
        }

        // `local x` immediately followed by `x = value` is one declaration (unless the value reads the
        // variable, which would then refer to an outer x)
        if (s->kind == StmtKind::Assign && s->targets.size() == 1 && s->values.size() == 1 && s->targets[0]->kind == ExprKind::Local && !out->empty())
        {
            const StmtP& prev = out->back();
            if (prev->kind == StmtKind::Local && prev->values.empty() && prev->names.size() == 1 && prev->names[0] == s->targets[0]->str &&
                !exprReadsName(s->values[0], prev->names[0]))
            {
                prev->values.push_back(s->values[0]);
                return;
            }
        }
        out->push_back(s);
    }

    void comment(const std::string& text)
    {
        if (text.rfind("luaudec:", 0) == 0)
            fallbacks++;
        pushStmt(mkComment(text));
    }

    void unsupported(int idx, const char* why)
    {
        comment(std::string("luaudec: ") + why + ": " + formatInsn(m, p, an.insns[idx], -1) + " (pc " + std::to_string(an.insns[idx].pc) + ")");
    }

    std::vector<int> pendingOrder() const
    {
        std::vector<int> regs;
        for (int r = 0; r < int(pending.size()); ++r)
            if (pending[r])
                regs.push_back(r);
        std::sort(regs.begin(), regs.end(), [&](int x, int y) {
            return pending[x]->defIdx < pending[y]->defIdx;
        });
        return regs;
    }

    bool needsFlush(const Pending& P) const
    {
        return !P.declName.empty() || !isPure(P.expr);
    }

    // Emit pending values that were defined before defIdx and have to stay ordered.
    void flushBefore(int defIdx)
    {
        for (int r : pendingOrder())
        {
            if (!pending[r] || pending[r]->defIdx >= defIdx)
                continue;
            if (needsFlush(*pending[r]))
                materialize(r);
        }
    }

    // While a condition chain is being explored, materializations of values defined before the chain
    // are counted here: they are emitted before the if and do not make a block a statement block.
    int chainStart = -1;
    int oldFlushes = 0;

    // Turn a pending value into a statement. Returns the expression to use for later reads.
    ExprP materialize(int reg)
    {
        Pending P = *pending[reg];
        pending[reg].reset();
        if (chainStart >= 0 && P.defIdx < chainStart)
            oldFlushes++;
        flushBefore(P.defIdx);

        if (!P.method.empty())
        {
            // a NAMECALL without its CALL: keep the method lookup visible
            P.expr = mkIndex(P.expr, mkString(P.method));
        }

        if (P.nresults > 1)
        {
            // multi-result call left over from a generic for that did not materialize
            P.expr->multret = false;
        }

        std::string name = P.declName;
        bool isDecl = P.isDecl;
        if (name.empty() && writeAssignsVar(reg))
        {
            // a value kept pending for a pattern that did not match: it is a write to the variable
            name = vars[reg].name;
            isDecl = false;
        }
        if (name.empty())
        {
            if (P.expr->kind == ExprKind::Call || P.expr->kind == ExprKind::MethodCall)
            {
                if (!an.liveAt(P.defIdx + 1, reg) && !exprIsReferencedLater(reg, P.defIdx))
                {
                    StmtP s = mkStmt(StmtKind::Call);
                    P.expr->multret = false;
                    s->expr = P.expr;
                    pushStmt(s);
                    return mkExpr(ExprKind::Nil);
                }
            }
            name = pickName(reg, P);
            setVar(reg, name);
            if (const DebugLocal* dl = debugLocalForDef(reg, P.defIdx))
                if (dl->name == name)
                    vars[reg].debugEndPc = dl->endpc;
            isDecl = true;
        }

        // `local function f` makes f visible inside its own body; a closure that is not self-recursive but
        // reads an outer variable of the same name has to stay `local f = function`
        bool readsOuterSameName = isDecl && P.expr->kind == ExprKind::Function && exprReadsName(P.expr, name);
        if (P.expr->kind == ExprKind::Function && !readsOuterSameName)
        {
            // `local function f` for a declaration, `function f` for an assignment to an existing local
            StmtP s = mkStmt(isDecl ? StmtKind::LocalFunction : StmtKind::FunctionDecl);
            if (isDecl)
                s->names.push_back(name);
            else
            {
                s->expr = mkName(ExprKind::Local, name, reg);
                noteAssigned(name, P.expr);
            }
            s->func = P.expr->func;
            pushStmt(s);
            return mkName(ExprKind::Local, name, reg);
        }

        StmtP s = mkStmt(isDecl ? StmtKind::Local : StmtKind::Assign);
        if (isDecl)
            s->names.push_back(name);
        else
        {
            s->targets.push_back(mkName(ExprKind::Local, name, reg));
            noteAssigned(name, P.expr);
        }
        P.expr->multret = false;
        s->values.push_back(P.expr);
        pushStmt(s);

        return mkName(ExprKind::Local, name, reg);
    }

    bool exprIsReferencedLater(int reg, int defIdx) const
    {
        return an.countUses(defIdx, reg).count > 0;
    }

    void flushAll()
    {
        flushFrom(0);
    }

    // End of a block: values defined inside it are emitted or dropped; values that were pending before
    // the block started stay pending for the code after it.
    void flushFrom(int beginIdx)
    {
        for (int r : pendingOrder())
        {
            if (!pending[r] || pending[r]->defIdx < beginIdx)
                continue;
            if (needsFlush(*pending[r]) || writeAssignsVar(r))
                materialize(r);
            else
                discard(r);
        }
    }

    // terminator: nothing may follow the statement in its block (return/break/continue)
    void beforeStatement(bool terminator = false)
    {
        for (int r : pendingOrder())
        {
            if (!pending[r])
                continue;
            // an unused closure is kept as a declaration (discard() materializes it); after a terminator
            // that declaration would be unreachable code, which does not compile
            bool keptClosure = terminator && pending[r]->expr->kind == ExprKind::Function && pending[r]->method.empty();
            if (keptClosure || needsFlush(*pending[r]))
                materialize(r);
        }
    }

    void emit(const StmtP& s)
    {
        beforeStatement(s->kind == StmtKind::Return || s->kind == StmtKind::Break || s->kind == StmtKind::Continue);
        pushStmt(s);
    }

    // Flush state before a nested construct that spans instructions [beginIdx, endIdx).
    void beforeConstruct(int beginIdx, int endIdx)
    {
        std::set<int> written = an.writtenIn(beginIdx, endIdx);
        for (int r : pendingOrder())
        {
            if (!pending[r])
                continue;
            const Pending& P = *pending[r];

            // literals and references to variables the construct does not touch can stay folded,
            // unless the construct overwrites the register itself (a loop-carried value)
            // (never for a real variable: its write has to happen before the construct)
            bool keep = P.declName.empty() && P.method.empty() && !written.count(r) && !writeAssignsVar(r) &&
                        (isLiteral(P.expr) || (P.expr->kind == ExprKind::Local && !written.count(P.expr->reg)));
            if (keep)
                continue;

            if (needsFlush(P) || an.liveAt(beginIdx, r))
                materialize(r);
            else
                discard(r);
        }
    }

    // Make sure register reg holds a named variable declared in the current scope chain, with its
    // current value stored. The variable becomes sticky: later writes are assignments.
    std::string declareBefore(int reg, bool sticky = true, int hintIdx = -1)
    {
        if (pending[reg])
        {
            Pending& P = *pending[reg];
            if (P.declName.empty())
            {
                if (hasReusableVar(reg) && (vars[reg].sticky || !sticky))
                {
                    P.declName = vars[reg].name;
                    P.isDecl = false;
                }
                else
                {
                    P.declName = pickName(reg, P);
                    P.isDecl = true;
                    setVar(reg, P.declName);
                    if (const DebugLocal* dl = debugLocalForDef(reg, P.defIdx))
                        if (dl->name == P.declName)
                            vars[reg].debugEndPc = dl->endpc;
                }
            }
            materialize(reg);
            if (sticky)
                vars[reg].sticky = true;
            return vars[reg].name;
        }

        // no new value: the register still holds the variable it had, immutable or not
        if (hasVar(reg))
        {
            if (sticky)
                vars[reg].sticky = true;
            return vars[reg].name;
        }

        // no value yet: a debug local that becomes live at the join names the variable
        const DebugLocal* dl = hintIdx >= 0 && hintIdx < int(an.insns.size()) ? debugLocalAt(reg, int(an.insns[hintIdx].pc)) : nullptr;
        std::string name = dl ? debugName(dl, reg, hintIdx) : newName();
        setVar(reg, name, sticky);
        if (dl && name == dl->name)
            vars[reg].debugEndPc = dl->endpc;
        else
            registerCandidate(name, nullptr); // declared without a value: the branches decide the name
        StmtP s = mkStmt(StmtKind::Local);
        s->names.push_back(name);
        pushStmt(s);
        return name;
    }

    // ----- register reads and writes -----

    bool isConsuming(int reg) const
    {
        return std::find(consuming.begin(), consuming.end(), reg) != consuming.end();
    }

    ExprP use(int reg)
    {
        if (reg >= int(pending.size()))
            return mkName(ExprKind::Raw, "R" + std::to_string(reg));

        if (pending[reg])
        {
            Pending& P = *pending[reg];

            if (!P.declName.empty())
                return materialize(reg);

            if (!isPure(P.expr))
            {
                // keep evaluation order: a later impure value that is not part of this statement
                // would otherwise be emitted before this one
                for (int r : pendingOrder())
                {
                    if (r == reg || !pending[r] || isConsuming(r))
                        continue;
                    if (pending[r]->defIdx > P.defIdx && needsFlush(*pending[r]))
                        return materialize(reg);
                }
            }

            ExprP e = P.expr;
            if (!P.method.empty())
                e = mkIndex(e, mkString(P.method));
            pending[reg].reset();
            return e;
        }

        if (hasVar(reg))
            return mkName(ExprKind::Local, vars[reg].name, reg);

        // reading a register nothing wrote: give it a name so the output still parses
        std::string name = newName();
        setVar(reg, name);
        if (options.verbose)
            comment("luaudec: read of undefined register R" + std::to_string(reg));
        return mkName(ExprKind::Local, name, reg);
    }

    void dropPending(int reg)
    {
        if (!pending[reg])
            return;
        if (needsFlush(*pending[reg]))
            materialize(reg);
        else
            discard(reg);
    }

    // A dead pure value disappears, except a closure: its body is worth showing even if nothing
    // ever calls it (a script that only defines functions would otherwise decompile to nothing).
    void discard(int reg)
    {
        if (pending[reg] && pending[reg]->expr->kind == ExprKind::Function && pending[reg]->method.empty())
            materialize(reg);
        else
            pending[reg].reset();
    }

    bool isNamedClosure(const Pending& P) const
    {
        return P.expr->kind == ExprKind::Function && size_t(P.expr->integer) < m.protos.size() &&
               isIdentifier(m.protos[P.expr->integer].debugname);
    }

    // Does the instruction right after the closure creation (past its CAPTUREs) store, pass or call it?
    // Those forms (`function t.f()`, `f(function ...)`, `return function ...`) keep the closure inline.
    bool closureConsumedNext(int reg, int defIdx) const
    {
        int j = defIdx + 1;
        while (j < int(an.insns.size()) && an.insns[j].op == LOP_CAPTURE && an.insns[j].attachedCapture)
            j++;
        if (j >= int(an.insns.size()) || !an.usesReg(j, reg))
            return false;
        switch (an.insns[j].op)
        {
        case LOP_SETGLOBAL:
        case LOP_SETUPVAL:
        case LOP_SETTABLEKS:
        case LOP_SETTABLE:
        case LOP_SETTABLEN:
        case LOP_SETLIST:
        case LOP_CALL:
        case LOP_CALLFB:
        case LOP_RETURN:
        case LOP_MOVE:
            return true;
        default:
            return false;
        }
    }

    // Is the instruction after defIdx a JUMPIF/JUMPIFNOT on reg whose skipped region only sets reg?
    // That is the `e1 and e2` / `e1 or e2` value form, which keeps e1 pending.
    bool startsAndOrValue(int reg, int defIdx)
    {
        int j = defIdx + 1;
        if (j >= int(an.insns.size()))
            return false;
        const Insn& jump = an.insns[j];
        if ((jump.op != LOP_JUMPIF && jump.op != LOP_JUMPIFNOT) || jump.a != reg)
            return false;
        int target = an.targetIdx(j);
        if (target <= j + 1)
            return false;
        const Insn& last = an.insns[target - 1];
        if (isUncondJump(last.op) || isCondJump(last.op) || !an.defsReg(target - 1, reg))
            return false;
        for (int k = j + 1; k < target; ++k)
        {
            const Insn& in = an.insns[k];
            // `LOADB Rx b +1` materializes a comparison result inside the expression
            bool boolSkip = in.op == LOP_LOADB && in.c != 0 && an.targetIdx(k) > k && an.targetIdx(k) <= target;
            if (!isSimpleInsn(in) && !isCondJump(in.op) && !boolSkip)
                return false;
        }
        return true;
    }

    // Record the value of a register write. useFrom overrides where the reads of this value are
    // counted from (patterns spanning several blocks define their result at the join point).
    void def(int reg, ExprP expr, int defIdx, const std::string& method = std::string(), int nresults = 1, int useFrom = -1)
    {
        // pending values that read this register would observe the new value
        for (int r : pendingOrder())
        {
            if (r == reg || !pending[r] || !exprReadsReg(pending[r]->expr, reg))
                continue;
            const Pending& Q = *pending[r];
            if (Q.declName.empty() && isPure(Q.expr) && an.countUses(Q.defIdx, r).count == 0)
                pending[r].reset(); // dead temp
            else
                materialize(r);
        }

        dropPending(reg);

        // a debug-named local whose range has ended no longer owns the register
        if (hasVar(reg) && vars[reg].debugEndPc <= an.insns[defIdx].pc)
            clearVar(reg);

        Pending P;
        P.expr = std::move(expr);
        P.defIdx = defIdx;
        P.method = method;
        P.nresults = nresults;

        // a MULTRET producer is consumed by the very next instruction and can never be a variable
        if (reg == exprRegionReg || !method.empty() || nresults > 1 || P.expr->multret)
        {
            pending[reg] = P;
            return;
        }

        const DebugLocal* dl = debugLocalForDef(reg, defIdx);

        // without a debug name, a write to a register whose variable is dead here (its value is never read
        // again) starts a new variable when that variable belongs to this block and no closure shares it:
        // the register only got reused. Treating it as an assignment keeps the old variable alive forever,
        // which forces flushes (and truncated multi-value calls) that the source never had.
        if (!dl && hasVar(reg) && vars[reg].scope == currentScope() && !vars[reg].byRef && useFrom < 0 && !an.liveAt(defIdx, reg) &&
            an.insns[defIdx].op != LOP_MOVE && (nresults != 1 || activeLocals() < kLocalBudget))
            clearVar(reg);

        Analysis::UseInfo info = useFrom >= 0 ? an.countUsesFrom(useFrom, reg, false) : an.countUses(defIdx, reg);

        bool boolLiteral = P.expr->kind == ExprKind::True || P.expr->kind == ExprKind::False;
        bool nextIsCondJump = defIdx + 1 < int(an.insns.size()) && isCondJump(an.insns[defIdx + 1].op);

        if (dl)
        {
            // assign when the register already holds this local, or a variable declared by an enclosing
            // block for this join (its name may differ when the debug range only starts at the join)
            if (hasReusableVar(reg) && (vars[reg].name == dl->name || vars[reg].scope != currentScope()))
            {
                P.declName = vars[reg].name;
                P.isDecl = false;
            }
            else
            {
                P.declName = debugName(dl, reg, defIdx);
                P.isDecl = true;
                setVar(reg, P.declName, true);
            }
            vars[reg].debugEndPc = dl->endpc;
        }
        else if (useFrom < 0 && (startsAndOrValue(reg, defIdx) || (boolLiteral && nextIsCondJump)))
        {
            // stays pending; liftIf folds it into an and/or or boolean expression if the pattern matches
        }
        else if (writeAssignsVar(reg))
        {
            // real locals, and any variable declared in an enclosing block, are assigned rather than redeclared
            P.declName = vars[reg].name;
            P.isDecl = false;
        }
        else if (P.expr->kind == ExprKind::Function && isNamedClosure(P) && !closureConsumedNext(reg, defIdx))
        {
            // a closure the compiler named is a `local function` in the source: declare it where it is defined
            P.declName = pickName(reg, P);
            P.isDecl = true;
            setVar(reg, P.declName);
        }
        else if (info.count >= 2)
        {
            // a promoted temporary: a fresh local, even if the register held another temporary before
            P.declName = pickName(reg, P);
            P.isDecl = true;
            setVar(reg, P.declName);
        }

        pending[reg] = P;

        // keep declarations in program order unless a table constructor may still be filled
        if (!P.declName.empty() && P.expr->kind != ExprKind::Table)
            materialize(reg);
    }

    // Declare several registers at once (multi-result calls and varargs).
    void defMulti(int firstReg, int count, ExprP value, int defIdx)
    {
        std::vector<std::string> names;
        bool allSame = true;
        for (int i = 0; i < count; ++i)
        {
            int reg = firstReg + i;
            dropPending(reg);
            // same rules as def(): a debug local whose range ended no longer owns the register, and only a
            // variable that is assignable (not captured by value, not a dead temporary) is reused
            if (hasVar(reg) && vars[reg].debugEndPc <= an.insns[defIdx].pc)
                clearVar(reg);
            const DebugLocal* dl = debugLocalForDef(reg, defIdx);
            bool assign = dl ? hasReusableVar(reg) && (vars[reg].name == dl->name || vars[reg].scope != currentScope())
                             : writeAssignsVar(reg);
            std::string name = assign ? vars[reg].name : dl ? debugName(dl, reg, defIdx) : newName();
            if (!assign)
                allSame = false;
            names.push_back(name);
        }
        if (!allSame)
        {
            // one declaration for all of them: fresh names where a register's variable would be reused
            for (int i = 0; i < count; ++i)
            {
                int reg = firstReg + i;
                if (hasVar(reg) && vars[reg].name == names[i] && !debugLocalForDef(reg, defIdx))
                    names[i] = newName();
            }
        }

        beforeStatement();

        StmtP s = mkStmt(allSame ? StmtKind::Assign : StmtKind::Local);
        for (int i = 0; i < count; ++i)
        {
            int reg = firstReg + i;
            if (allSame)
            {
                s->targets.push_back(mkName(ExprKind::Local, names[i], reg));
                noteAssigned(names[i]);
            }
            else
            {
                s->names.push_back(names[i]);
                setVar(reg, names[i], true);
                if (const DebugLocal* dl = debugLocalForDef(reg, defIdx))
                    if (dl->name == names[i])
                        vars[reg].debugEndPc = dl->endpc;
            }
        }
        value->multret = true; // the call or vararg expands into all the declared names
        s->values.push_back(value);
        pushStmt(s);
    }

    // ----- constants -----

    ExprP constant(int k) const
    {
        if (k < 0 || size_t(k) >= p.constants.size())
            throw LiftError("constant index out of range: " + std::to_string(k));

        const Constant& c = p.constants[k];
        switch (c.kind)
        {
        case Constant::Nil:
            return mkExpr(ExprKind::Nil);
        case Constant::Boolean:
            return mkExpr(c.boolean ? ExprKind::True : ExprKind::False);
        case Constant::Number:
            return mkNumber(c.number);
        case Constant::Integer:
        {
            ExprP e = mkExpr(ExprKind::Integer);
            e->integer = c.integer;
            return e;
        }
        case Constant::String:
            return mkString(m.str(c.stringIndex));
        case Constant::Vector:
        {
            ExprP e = mkExpr(ExprKind::Vector);
            for (int i = 0; i < 4; ++i)
                e->vec[i] = c.vector[i];
            return e;
        }
        case Constant::Import:
            return importExpr(c.importId);
        case Constant::Table:
            return tableTemplate(c);
        case Constant::Closure:
            throw LiftError("closure constant used as a value");
        case Constant::ClassShape:
            return mkName(ExprKind::Raw, "--[[class shape]] nil");
        }
        return mkExpr(ExprKind::Nil);
    }

    std::string constantString(int k) const
    {
        if (k < 0 || size_t(k) >= p.constants.size() || p.constants[k].kind != Constant::String)
            throw LiftError("expected a string constant at K" + std::to_string(k));
        return m.str(p.constants[k].stringIndex);
    }

    ExprP importExpr(uint32_t importId) const
    {
        std::vector<std::string> path = decodeImportPath(m, p, importId);
        if (path.empty())
            throw LiftError("empty import path");
        ExprP e = mkName(ExprKind::Global, path[0]);
        for (size_t i = 1; i < path.size(); ++i)
            e = mkIndex(e, mkString(path[i]));
        return e;
    }

    ExprP tableTemplate(const Constant& c) const
    {
        // keys appear in source order; entries without a constant value are slots that the
        // SETTABLEKS instructions following DUPTABLE fill in
        ExprP t = mkExpr(ExprKind::Table);
        for (size_t i = 0; i < c.tableKeys.size(); ++i)
        {
            TableItem item;
            item.key = constant(int(c.tableKeys[i]));
            if (c.tableHasValues && c.tableValues[i] >= 0)
                item.value = constant(c.tableValues[i]);
            t->items.push_back(item);
        }
        return t;
    }

    // ----- closures -----

    std::string ensureVar(int reg)
    {
        return declareBefore(reg);
    }

    FunctionP liftChild(uint32_t protoIndex, const Insn& in, bool asMethod = false)
    {
        if (protoIndex >= m.protos.size())
            throw LiftError("child proto index out of range");

        const Proto& child = m.protos[protoIndex];
        std::vector<std::string> upnames;

        for (size_t i = 0; i < in.captures.size(); ++i)
        {
            const Capture& cap = in.captures[i];
            std::string name;

            if (cap.type == LCT_UPVAL)
            {
                name = cap.index < upvalNames.size() ? upvalNames[cap.index] : "u" + std::to_string(cap.index);
            }
            else
            {
                // the closure refers to the variable by the name it has in this function
                name = ensureVar(cap.index);
                if (cap.type == LCT_VAL)
                    vars[cap.index].immutable = true;
                else if (cap.type == LCT_REF)
                    vars[cap.index].byRef = true;
            }
            upnames.push_back(name);
        }

        for (size_t i = upnames.size(); i < child.numupvalues; ++i)
            upnames.push_back(i < child.upvalueNames.size() ? child.upvalueNames[i] : "u" + std::to_string(i));

        return liftProto(m, child, options, upnames, names, used, asMethod);
    }

    static FunctionP liftProto(const Module& m, const Proto& p, const LiftOptions& options, std::vector<std::string> upvals, NameContext* names,
        const std::set<std::string>& inherited, bool selfParam = false);

    // Is this closure stored right away as a field whose name is invoked as a method somewhere?
    bool storedAsMethod(int defIdx, int reg, uint32_t protoIndex) const
    {
        if (protoIndex >= m.protos.size() || m.protos[protoIndex].numparams == 0)
            return false;
        int j = defIdx + 1;
        while (j < int(an.insns.size()) && an.insns[j].op == LOP_CAPTURE && an.insns[j].attachedCapture)
            j++;
        if (j >= int(an.insns.size()) || an.insns[j].op != LOP_SETTABLEKS || an.insns[j].a != reg)
            return false;
        int k = int(an.insns[j].aux);
        if (size_t(k) >= p.constants.size() || p.constants[k].kind != Constant::String)
            return false;
        return names->methods.count(m.str(p.constants[k].stringIndex)) != 0;
    }

    bool childIsMethod(uint32_t protoIndex) const
    {
        if (protoIndex >= m.protos.size())
            return false;
        const Proto& child = m.protos[protoIndex];
        if (child.numparams == 0)
            return false;
        for (const DebugLocal& l : child.locals)
            if (l.reg == 0 && l.startpc == 0 && l.name == "self")
                return true;
        return false;
    }

    // ----- expression helpers -----

    ExprP compare(const char* op, ExprP lhs, ExprP rhs)
    {
        // `a > b` is compiled as `b < a`; undo the swap when the left side is a folded literal
        if ((std::string(op) == "<" || std::string(op) == "<=") && isLiteral(lhs) && !isLiteral(rhs))
        {
            std::string flipped = std::string(op) == "<" ? ">" : ">=";
            return mkBinOp(flipped, rhs, lhs);
        }
        return mkBinOp(op, lhs, rhs);
    }

    // The condition under which the conditional jump at idx is taken.
    ExprP jumpCondition(int idx)
    {
        const Insn& in = an.insns[idx];
        consuming.clear();
        for (int r : an.uses[idx])
            consuming.push_back(r);

        ExprP result;
        switch (in.op)
        {
        case LOP_JUMPIF:
            result = use(in.a);
            break;
        case LOP_JUMPIFNOT:
            result = negate(use(in.a));
            break;
        case LOP_JUMPIFEQ:
        {
            ExprP a = use(in.a);
            result = mkBinOp("==", a, use(int(in.aux)));
            break;
        }
        case LOP_JUMPIFNOTEQ:
        {
            ExprP a = use(in.a);
            result = mkBinOp("~=", a, use(int(in.aux)));
            break;
        }
        case LOP_JUMPIFLE:
        {
            ExprP a = use(in.a);
            result = compare("<=", a, use(int(in.aux)));
            break;
        }
        case LOP_JUMPIFLT:
        {
            ExprP a = use(in.a);
            result = compare("<", a, use(int(in.aux)));
            break;
        }
        case LOP_JUMPIFNOTLE:
        {
            ExprP a = use(in.a);
            result = negate(compare("<=", a, use(int(in.aux))));
            break;
        }
        case LOP_JUMPIFNOTLT:
        {
            ExprP a = use(in.a);
            result = negate(compare("<", a, use(int(in.aux))));
            break;
        }
        case LOP_JUMPXEQKNIL:
            result = mkBinOp("==", use(in.a), mkExpr(ExprKind::Nil));
            if (in.aux >> 31)
                result = negate(result);
            break;
        case LOP_JUMPXEQKB:
            result = mkBinOp("==", use(in.a), mkExpr((in.aux & 1) ? ExprKind::True : ExprKind::False));
            if (in.aux >> 31)
                result = negate(result);
            break;
        case LOP_JUMPXEQKN:
        case LOP_JUMPXEQKS:
            result = mkBinOp("==", use(in.a), constant(int(in.aux & 0xffffff)));
            if (in.aux >> 31)
                result = negate(result);
            break;
        default:
            throw LiftError("not a conditional jump");
        }
        consuming.clear();
        return result;
    }

    // ----- straight-line instructions -----

    void liftSimple(int idx)
    {
        const Insn& in = an.insns[idx];
        const int a = in.a, b = in.b, c = in.c;

        auto binop = [&](const char* op) {
            consuming = {b, c};
            ExprP lhs = use(b);
            ExprP rhs = use(c);
            consuming.clear();
            def(a, mkBinOp(op, lhs, rhs), idx);
        };
        auto binopK = [&](const char* op) {
            consuming = {b};
            ExprP lhs = use(b);
            consuming.clear();
            def(a, mkBinOp(op, lhs, constant(c)), idx);
        };
        auto unop = [&](const char* op) {
            consuming = {b};
            ExprP operand = use(b);
            consuming.clear();
            def(a, mkUnOp(op, operand), idx);
        };

        switch (in.op)
        {
        case LOP_NOP:
        case LOP_BREAK:
        case LOP_COVERAGE:
        case LOP_PREPVARARGS:
        case LOP_NATIVECALL:
            break;

        case LOP_CLOSEUPVALS:
        {
            // captured locals in registers >= A go out of scope here; when the closing is not part of
            // a break/continue/return path the compiler may reuse those registers for new temporaries
            bool exitPath = idx + 1 < int(an.insns.size()) && (isUncondJump(an.insns[idx + 1].op) || an.insns[idx + 1].op == LOP_RETURN);
            if (!exitPath)
            {
                for (int r = a; r < int(vars.size()); ++r)
                {
                    if (pending[r] && !pending[r]->declName.empty())
                        materialize(r);
                    if (!p.hasDebugInfo || !debugLocalAt(r, int(an.insns[idx].pc) + 1))
                        clearVar(r);
                }
            }
            break;
        }

        case LOP_CAPTURE:
            if (!in.attachedCapture)
                unsupported(idx, "stray CAPTURE");
            break;

        case LOP_FASTCALL:
        case LOP_FASTCALL1:
        case LOP_FASTCALL2:
        case LOP_FASTCALL2K:
        case LOP_FASTCALL3:
        case LOP_FASTPCALL:
            // the fallback CALL that follows carries the full semantics
            break;

        case LOP_LOADNIL:
            def(a, mkExpr(ExprKind::Nil), idx);
            break;
        case LOP_LOADB:
            def(a, mkExpr(b ? ExprKind::True : ExprKind::False), idx);
            if (c != 0)
                unsupported(idx, "LOADB skip outside a boolean pattern");
            break;
        case LOP_LOADN:
            def(a, mkNumber(in.d), idx);
            break;
        case LOP_LOADK:
            def(a, constant(in.d), idx);
            break;
        case LOP_LOADKX:
            def(a, constant(int(in.aux)), idx);
            break;
        case LOP_MOVE:
        {
            // copying a closure means it is a named local being read
            if (pending[b] && pending[b]->method.empty() && pending[b]->expr->kind == ExprKind::Function)
                declareBefore(b, false);
            consuming = {b};
            ExprP e = use(b);
            consuming.clear();
            def(a, e, idx);
            break;
        }
        case LOP_GETGLOBAL:
            def(a, mkName(ExprKind::Global, constantString(int(in.aux))), idx);
            break;
        case LOP_SETGLOBAL:
        {
            consuming = {a};
            ExprP value = use(a);
            consuming.clear();
            std::string name = constantString(int(in.aux));
            if (value->kind == ExprKind::Function && isIdentifier(name))
            {
                StmtP s = mkStmt(StmtKind::FunctionDecl);
                s->expr = mkName(ExprKind::Global, name);
                s->func = value->func;
                emit(s);
            }
            else
            {
                StmtP s = mkStmt(StmtKind::Assign);
                s->targets.push_back(mkName(ExprKind::Global, name));
                s->values.push_back(value);
                emit(s);
            }
            break;
        }
        case LOP_GETUPVAL:
            def(a, mkName(ExprKind::Upvalue, upvalName(b)), idx);
            break;
        case LOP_SETUPVAL:
        {
            consuming = {a};
            ExprP value = use(a);
            consuming.clear();
            StmtP s = mkStmt(StmtKind::Assign);
            s->targets.push_back(mkName(ExprKind::Upvalue, upvalName(b)));
            s->values.push_back(value);
            noteAssigned(upvalName(b), value);
            emit(s);
            break;
        }
        case LOP_GETIMPORT:
            def(a, constant(in.d), idx);
            break;
        case LOP_GETTABLE:
        {
            consuming = {b, c};
            ExprP obj = use(b);
            ExprP key = use(c);
            consuming.clear();
            def(a, mkIndex(obj, key), idx);
            break;
        }
        case LOP_GETTABLEKS:
        case LOP_GETUDATAKS:
        {
            consuming = {b};
            ExprP obj = use(b);
            consuming.clear();
            int k = in.op == LOP_GETTABLEKS ? int(in.aux) : int(LUAU_INSN_AUX_KV16(in.aux));
            def(a, mkIndex(obj, mkString(constantString(k))), idx);
            break;
        }
        case LOP_GETTABLEN:
        {
            consuming = {b};
            ExprP obj = use(b);
            consuming.clear();
            def(a, mkIndex(obj, mkNumber(c + 1)), idx);
            break;
        }
        case LOP_SETTABLE:
        {
            consuming = {a, c};
            ExprP key = use(c);
            ExprP value = use(a);
            consuming.clear();
            storeField(b, key, value, idx);
            break;
        }
        case LOP_SETTABLEKS:
        case LOP_SETUDATAKS:
        {
            int k = in.op == LOP_SETTABLEKS ? int(in.aux) : int(LUAU_INSN_AUX_KV16(in.aux));
            consuming = {a};
            ExprP value = use(a);
            consuming.clear();
            storeField(b, mkString(constantString(k)), value, idx);
            break;
        }
        case LOP_SETTABLEN:
        {
            consuming = {a};
            ExprP value = use(a);
            consuming.clear();
            storeField(b, mkNumber(c + 1), value, idx);
            break;
        }
        case LOP_NEWCLOSURE:
        case LOP_DUPCLOSURE:
        {
            uint32_t protoIndex;
            if (in.op == LOP_NEWCLOSURE)
            {
                if (size_t(in.d) >= p.children.size())
                    throw LiftError("child proto index out of range");
                protoIndex = p.children[in.d];
            }
            else
            {
                if (size_t(in.d) >= p.constants.size() || p.constants[in.d].kind != Constant::Closure)
                    throw LiftError("DUPCLOSURE constant is not a closure");
                protoIndex = p.constants[in.d].closureProto;
            }

            bool selfCapture = false;
            for (const Capture& cap : in.captures)
                if ((cap.type == LCT_VAL || cap.type == LCT_REF) && cap.index == a)
                    selfCapture = true;

            if (selfCapture)
            {
                // local function f() ... f() ... end
                dropPending(a);
                const DebugLocal* dl = debugLocalForDef(a, idx);
                std::string name = dl ? debugName(dl, a, idx) : newName();
                setVar(a, name, true);
                FunctionP body = liftChild(protoIndex, in);
                StmtP s = mkStmt(StmtKind::LocalFunction);
                s->names.push_back(name);
                s->func = body;
                emit(s);
            }
            else
            {
                ExprP fn = mkExpr(ExprKind::Function);
                fn->func = liftChild(protoIndex, in, storedAsMethod(idx, a, protoIndex));
                fn->integer = protoIndex;
                def(a, fn, idx);
            }
            break;
        }
        case LOP_NAMECALL:
        case LOP_NAMECALLUDATA:
        {
            consuming = {b};
            ExprP obj = use(b);
            consuming.clear();
            int k = in.op == LOP_NAMECALL ? int(in.aux) : int(LUAU_INSN_AUX_KV16(in.aux));
            dropPending(a + 1);
            def(a, obj, idx, constantString(k));
            break;
        }
        case LOP_CALL:
        case LOP_CALLFB:
            liftCall(idx);
            break;
        case LOP_RETURN:
        {
            std::vector<ExprP> values = readValues(a, b, idx);
            bool last = idx + 1 == int(an.insns.size());
            if (last && values.empty())
                break;
            StmtP s = mkStmt(StmtKind::Return);
            s->values = values;
            emit(s);
            break;
        }
        case LOP_ADD:
            binop("+");
            break;
        case LOP_SUB:
            binop("-");
            break;
        case LOP_MUL:
            binop("*");
            break;
        case LOP_DIV:
            binop("/");
            break;
        case LOP_IDIV:
            binop("//");
            break;
        case LOP_MOD:
            binop("%");
            break;
        case LOP_POW:
            binop("^");
            break;
        case LOP_AND:
        case LOP_OR:
            // both operands are already evaluated: a right operand with side effects must not end up
            // behind the short circuit
            if (c < int(pending.size()) && pending[c] && !isPure(pending[c]->expr))
                materialize(c);
            binop(in.op == LOP_AND ? "and" : "or");
            break;
        case LOP_ADDK:
            binopK("+");
            break;
        case LOP_SUBK:
            binopK("-");
            break;
        case LOP_MULK:
            binopK("*");
            break;
        case LOP_DIVK:
            binopK("/");
            break;
        case LOP_IDIVK:
            binopK("//");
            break;
        case LOP_MODK:
            binopK("%");
            break;
        case LOP_POWK:
            binopK("^");
            break;
        case LOP_ANDK:
            binopK("and");
            break;
        case LOP_ORK:
            binopK("or");
            break;
        case LOP_SUBRK:
        case LOP_DIVRK:
        {
            consuming = {c};
            ExprP rhs = use(c);
            consuming.clear();
            def(a, mkBinOp(in.op == LOP_SUBRK ? "-" : "/", constant(b), rhs), idx);
            break;
        }
        case LOP_CONCAT:
        {
            if (b > c)
                throw LiftError("CONCAT with an empty register range");
            consuming.clear();
            for (int r = b; r <= c; ++r)
                consuming.push_back(r);
            std::vector<ExprP> parts;
            for (int r = b; r <= c; ++r)
                parts.push_back(use(r));
            consuming.clear();
            ExprP e = parts.back();
            for (size_t i = parts.size() - 1; i-- > 0;)
                e = mkBinOp("..", parts[i], e);
            def(a, e, idx);
            break;
        }
        case LOP_NOT:
            unop("not");
            break;
        case LOP_MINUS:
            unop("-");
            break;
        case LOP_LENGTH:
            unop("#");
            break;
        case LOP_NEWTABLE:
            def(a, mkExpr(ExprKind::Table), idx);
            break;
        case LOP_DUPTABLE:
            def(a, constant(in.d), idx);
            break;
        case LOP_SETLIST:
            liftSetList(idx);
            break;
        case LOP_GETVARARGS:
        {
            ExprP va = mkExpr(ExprKind::Vararg);
            if (b == 0)
            {
                va->multret = true;
                def(a, va, idx);
            }
            else if (b == 2)
                def(a, va, idx);
            else if (b > 2)
                defMulti(a, b - 1, va, idx);
            break;
        }
        default:
            unsupported(idx, "unsupported instruction");
            break;
        }
    }

    std::string upvalName(int index) const
    {
        if (index < int(upvalNames.size()))
            return upvalNames[index];
        return "u" + std::to_string(index);
    }

    // Values for RETURN / call arguments: registers [first, first+count-1], or up to the multret producer.
    std::vector<ExprP> readValues(int first, int bPlusOne, int idx)
    {
        std::vector<ExprP> values;
        int last;
        if (bPlusOne == 0)
            last = an.multretBase[idx];
        else
            last = first + bPlusOne - 2;

        consuming.clear();
        for (int r = first; r <= last; ++r)
            consuming.push_back(r);
        for (int r = first; r <= last; ++r)
            values.push_back(use(r));
        consuming.clear();

        if (bPlusOne == 0 && !values.empty())
            values.back()->multret = true;
        return values;
    }

    static bool sameKey(const ExprP& a, const ExprP& b)
    {
        if (!a || !b || a->kind != b->kind)
            return false;
        if (a->kind == ExprKind::String)
            return a->str == b->str;
        if (a->kind == ExprKind::Number)
            return a->number == b->number;
        return false;
    }

    void storeField(int tableReg, ExprP key, ExprP value, int idx)
    {
        bool functionField = value->kind == ExprKind::Function && key->kind == ExprKind::String && isIdentifier(key->str);

        if (pending[tableReg] && pending[tableReg]->expr->kind == ExprKind::Table && pending[tableReg]->method.empty())
        {
            // a named table keeps `function t.name()` declarations out of its constructor;
            // a temporary constructor absorbs everything, including closures
            bool namedTable = !pending[tableReg]->declName.empty();
            if (!(functionField && namedTable))
            {
                ExprP table = pending[tableReg]->expr;
                for (TableItem& item : table->items)
                {
                    if (!item.value && sameKey(item.key, key))
                    {
                        item.value = value; // fill the slot the DUPTABLE template reserved
                        return;
                    }
                }
                TableItem item;
                item.key = key;
                item.value = value;
                table->items.push_back(item);
                return;
            }
        }

        // the target of a field store must be a prefix expression: give constructors and other
        // values a name first
        if (pending[tableReg] && pending[tableReg]->method.empty())
        {
            ExprKind kind = pending[tableReg]->expr->kind;
            bool prefix = kind == ExprKind::Local || kind == ExprKind::Global || kind == ExprKind::Upvalue || kind == ExprKind::Index ||
                          kind == ExprKind::Call || kind == ExprKind::MethodCall;
            if (!prefix)
                declareBefore(tableReg, false);
        }

        consuming = {tableReg};
        ExprP table = use(tableReg);
        consuming.clear();

        if (functionField && isFunctionPath(table))
        {
            StmtP s = mkStmt(StmtKind::FunctionDecl);
            uint32_t protoIndex = uint32_t(value->integer);
            bool inferredSelf = !value->func->params.empty() && value->func->params[0] == "self";
            if (childIsMethod(protoIndex) || inferredSelf)
            {
                s->expr = table;
                s->methodName = key->str;
            }
            else
            {
                s->expr = mkIndex(table, key);
            }
            s->func = value->func;
            emit(s);
            return;
        }

        StmtP s = mkStmt(StmtKind::Assign);
        s->targets.push_back(mkIndex(table, key));
        s->values.push_back(value);
        emit(s);
    }

    static bool isFunctionPath(const ExprP& e)
    {
        if (e->kind == ExprKind::Local || e->kind == ExprKind::Global || e->kind == ExprKind::Upvalue)
            return isIdentifier(e->str);
        if (e->kind == ExprKind::Index)
            return e->b->kind == ExprKind::String && isIdentifier(e->b->str) && isFunctionPath(e->a);
        return false;
    }

    void liftSetList(int idx)
    {
        const Insn& in = an.insns[idx];
        int last = in.c == 0 ? an.multretBase[idx] : in.b + in.c - 2;

        consuming.clear();
        for (int r = in.b; r <= last; ++r)
            consuming.push_back(r);
        std::vector<ExprP> values;
        for (int r = in.b; r <= last; ++r)
            values.push_back(use(r));
        consuming.clear();

        if (in.c == 0 && !values.empty())
            values.back()->multret = true;

        int startIndex = int(in.aux);

        if (pending[in.a] && pending[in.a]->expr->kind == ExprKind::Table)
        {
            ExprP table = pending[in.a]->expr;
            int positional = 0;
            for (const TableItem& item : table->items)
                if (!item.key)
                    positional++;

            for (size_t i = 0; i < values.size(); ++i)
            {
                TableItem item;
                if (positional + 1 != startIndex + int(i) || (i + 1 < values.size() && values[i]->multret))
                    item.key = mkNumber(startIndex + int(i));
                else
                    positional++;
                item.value = values[i];
                table->items.push_back(item);
            }
            return;
        }

        consuming = {in.a};
        ExprP table = use(in.a);
        consuming.clear();
        for (size_t i = 0; i < values.size(); ++i)
        {
            StmtP s = mkStmt(StmtKind::Assign);
            s->targets.push_back(mkIndex(table, mkNumber(startIndex + int(i))));
            values[i]->multret = false;
            s->values.push_back(values[i]);
            emit(s);
        }
    }

    void liftCall(int idx)
    {
        const Insn& in = an.insns[idx];
        const int a = in.a;
        int lastArg = in.b == 0 ? an.multretBase[idx] : a + in.b - 1;

        // calling a closure directly reads better as a named local function than as an IIFE
        if (pending[a] && pending[a]->method.empty() && pending[a]->expr->kind == ExprKind::Function)
            declareBefore(a, false);

        consuming.clear();
        for (int r = a; r <= lastArg; ++r)
            consuming.push_back(r);

        ExprP call;
        if (pending[a] && !pending[a]->method.empty())
        {
            Pending P = *pending[a];
            pending[a].reset();
            pending[a + 1].reset();
            call = mkExpr(ExprKind::MethodCall);
            call->a = P.expr;
            call->str = P.method;
            for (int r = a + 2; r <= lastArg; ++r)
                call->args.push_back(use(r));
        }
        else
        {
            ExprP fn = use(a);
            call = mkExpr(ExprKind::Call);
            call->a = fn;
            for (int r = a + 1; r <= lastArg; ++r)
                call->args.push_back(use(r));
        }
        consuming.clear();

        if (in.b == 0 && !call->args.empty())
            call->args.back()->multret = true;

        int builtin = an.builtinOfCall[idx];
        if (builtin >= 0 && builtinReturnsOneValue(builtin))
            call->singleResult = true;

        // bit manipulation reads better with hexadecimal masks
        if (call->kind == ExprKind::Call && call->a->kind == ExprKind::Index && call->a->a->kind == ExprKind::Global && call->a->a->str == "bit32")
            for (ExprP& arg : call->args)
                if (arg->kind == ExprKind::Number && arg->number > 9 && arg->number == std::floor(arg->number))
                    arg->hex = true;

        int nresults = in.c - 1;
        if (in.c == 0)
        {
            call->multret = true;
            def(a, call, idx);
        }
        else if (nresults == 0)
        {
            StmtP s = mkStmt(StmtKind::Call);
            s->expr = call;
            emit(s);
        }
        else if (nresults == 1)
        {
            def(a, call, idx);
        }
        else
        {
            bool feedsFor = idx + 1 < int(an.insns.size()) && an.insns[idx + 1].a == a &&
                            (an.insns[idx + 1].op == LOP_FORGPREP || an.insns[idx + 1].op == LOP_FORGPREP_NEXT || an.insns[idx + 1].op == LOP_FORGPREP_INEXT);
            if (feedsFor && nresults == 3)
            {
                for (int r = 1; r < nresults; ++r)
                    dropPending(a + r);
                def(a, call, idx, std::string(), nresults);
            }
            else
            {
                defMulti(a, nresults, call, idx);
            }
        }
    }

    // ----- control flow -----

    bool isLoopHeader(int idx) const
    {
        return loopEnds.count(idx) != 0;
    }

    bool isJoinTarget(int target) const
    {
        return std::find(joinStack.begin(), joinStack.end(), target) != joinStack.end();
    }

    // A jump from inside [.., end) to the join of an enclosing if may be printed as "run to the end of this
    // range" only when falling off the end really goes to that join: the instruction at end is (a chain
    // of) unconditional jumps to it. Otherwise the jump skips code the fallthrough runs (a trailing
    // break of the enclosing branch, for example).
    // An unconditional jump nothing reaches: the compiler leaves one after `if c then else break end`,
    // where the condition already jumps to the break target and the else body is the dead JUMP.
    bool isDeadJump(int i) const
    {
        if (i <= 0 || i >= int(an.insns.size()) || (an.insns[i].op != LOP_JUMP && an.insns[i].op != LOP_JUMPX))
            return false;
        const Block& b = an.cfg.blockOf(i);
        return b.begin == i && b.id != 0 && b.preds.empty();
    }

    bool isBareReturn(int i) const
    {
        return i >= 0 && i < int(an.insns.size()) && an.insns[i].op == LOP_RETURN && an.insns[i].b == 1;
    }

    // Does a jump to target leave the loop as `break` does? Besides the loop exit itself: when the exit is a
    // bare RETURN (the compiler turns a jump to the function's final RETURN into a RETURN), a jump past the
    // loop to another bare RETURN does the same thing.
    bool isLoopExit(const LoopCtx* ctx, int target) const
    {
        if (!ctx)
            return false;
        if (target == ctx->breakTarget)
            return true;
        return target > ctx->breakTarget && sameDestination(ctx->breakTarget, target);
    }

    // Does control at pos end up where a jump to target goes? Follows unconditional jumps (the compiler
    // threads a jump through the one after a loop) and treats identical RETURNs as the same place (it copies
    // a RETURN to where a jump to it was).
    bool sameDestination(int pos, int target) const
    {
        for (int depth = 0; depth < 16 && pos >= 0 && pos < int(an.insns.size()); ++depth)
        {
            if (pos == target)
                return true;
            const Insn& in = an.insns[pos];
            if ((in.op != LOP_JUMP && in.op != LOP_JUMPX) || in.jumpTarget < 0)
                break;
            pos = an.targetIdx(pos);
        }
        if (pos == target)
            return true;
        if (pos < 0 || pos >= int(an.insns.size()) || target < 0 || target >= int(an.insns.size()))
            return false;
        const Insn& a = an.insns[pos];
        const Insn& b = an.insns[target];
        return a.op == LOP_RETURN && b.op == LOP_RETURN && a.a == b.a && a.b == b.b;
    }

    // Is [begin, end) empty or unreachable from the function entry (the dead `JUMP` the compiler leaves after
    // `if c then ... else break end`, or code after a jump that constant folding made unconditional)?
    bool allUnreachable(int begin, int end) const
    {
        for (int k = begin; k < end; ++k)
            if (reachable[an.cfg.blockOfInsn[k]])
                return false;
        return true;
    }

    // Does an instruction in [begin, end) jump to target?
    bool rangeJumpsTo(int begin, int end, int target) const
    {
        for (int k = begin; k < end; ++k)
            if (an.insns[k].jumpTarget >= 0 && an.targetIdx(k) == target)
                return true;
        return false;
    }

    bool jumpToJoinIsFallthrough(int end, int target) const
    {
        return isJoinTarget(target) && fallsThroughTo(end, target, 0);
    }

    // Does control arriving at pos reach target through unconditional jumps only? A dead jump at pos (the
    // unreachable else body of `if c then else break end`) may also be stepped over: nothing runs it.
    bool fallsThroughTo(int pos, int target, int depth) const
    {
        if (pos == target)
            return true;
        if (depth > 16 || pos < 0 || pos >= int(an.insns.size()))
            return false;
        const Insn& in = an.insns[pos];
        if ((in.op != LOP_JUMP && in.op != LOP_JUMPX) || in.jumpTarget < 0)
            return false;
        if (fallsThroughTo(an.targetIdx(pos), target, depth + 1))
            return true;
        return isDeadJump(pos) && fallsThroughTo(pos + 1, target, depth + 1);
    }

    // Lift [i, stop) as `if not flag then ... end`.
    void liftSkippedRegion(int i, int stop, LoopCtx* ctx, const std::string& flag)
    {
        if (i >= stop)
            return;
        beforeConstruct(i, stop);
        declareLiveAfter(i, stop, stop);
        beforeStatement();
        std::vector<StmtP> body;
        liftBlock(i, stop, ctx, body);
        pushStmt(makeIf(mkUnOp("not", mkName(ExprKind::Local, flag)), body));
    }

    // A nested construct ended with a jump past its end: skip the code up to the target.
    // Returns the index to continue from.
    int resolveEscape(int i, int end, LoopCtx* ctx)
    {
        Escape esc = *pendingEscape;

        if (esc.target <= end)
        {
            pendingEscape.reset();
            liftSkippedRegion(i, esc.target, ctx, esc.flag);
            return esc.target;
        }

        if (ctx && esc.target >= ctx->breakTarget)
        {
            // the jump also leaves this loop
            pendingEscape.reset();
            if (esc.target == ctx->breakTarget || !ctx->escape)
            {
                emit(makeIf(mkName(ExprKind::Local, esc.flag), {mkStmt(StmtKind::Break)}));
                if (esc.target != ctx->breakTarget)
                    ctx->escape = esc; // the loop that contains this one re-raises it after its own statement
            }
            else if (ctx->escape->target == esc.target)
            {
                // this loop already escapes to the same target under its own flag: set that one too
                emit(makeIf(mkName(ExprKind::Local, esc.flag), escapeStmts(ctx, esc.target)));
            }
            else
            {
                // a loop escapes to one target only: the code after it could not skip to both
                unsupported(i, "jumps past the loop exit to several targets");
                emit(makeIf(mkName(ExprKind::Local, esc.flag), {mkStmt(StmtKind::Break)}));
            }
            return i;
        }

        // inside a branch: the rest of the branch is skipped, the enclosing range continues the job (the
        // escape is not pending while the skipped code is lifted, or that code would resolve it again,
        // recursing on the same range forever)
        pendingEscape.reset();
        liftSkippedRegion(i, end, ctx, esc.flag);
        pendingEscape = esc;
        return end;
    }

    // Can a jump to target leave the loop (or `repeat ... until true` block) of ctx through its escape flag?
    // Only one target per loop: the code after the loop skips to it.
    static bool canEscape(const LoopCtx* ctx, int target)
    {
        return ctx && target > ctx->breakTarget && (!ctx->escape || ctx->escape->target == target);
    }

    // `flag = true; break` for a jump past the exit of ctx's loop (canEscape holds).
    std::vector<StmtP> escapeStmts(LoopCtx* ctx, int target)
    {
        if (!ctx->escape)
        {
            Escape esc;
            esc.target = target;
            esc.flag = newName("escaped");
            used.insert(esc.flag);
            escapeFlags.push_back(esc.flag);
            ctx->escape = esc;
        }
        StmtP set = mkStmt(StmtKind::Assign);
        set->targets.push_back(mkName(ExprKind::Local, ctx->escape->flag));
        set->values.push_back(mkExpr(ExprKind::True));
        return {set, mkStmt(StmtKind::Break)};
    }

    // Jump targets in [begin, end) that lie beyond exitIdx: a loop (or block) spanning the range leaves
    // through them with its escape flag, so the values they carry need variables declared before it.
    std::set<int> escapeTargetsIn(int begin, int end, int exitIdx) const
    {
        std::set<int> targets;
        for (int k = begin; k < end; ++k)
            if ((isUncondJump(an.insns[k].op) || isCondJump(an.insns[k].op)) && an.insns[k].jumpTarget >= 0 && an.targetIdx(k) > exitIdx)
                targets.insert(an.targetIdx(k));
        return targets;
    }

    // May [begin, target) become the body of `repeat ... until true`? Control must enter it only at begin:
    // no jump from outside lands inside it, and nothing after it jumps back to begin.
    bool singleEntryRegion(int begin, int target) const
    {
        for (int k = 0; k < int(an.insns.size()); ++k)
        {
            if (k >= begin && k < target)
                continue;
            if (an.insns[k].jumpTarget < 0)
                continue;
            int t = an.targetIdx(k);
            if ((t > begin && t < target) || (k >= target && t == begin))
                return false;
        }
        return true;
    }

    // Lift [begin, target) as `repeat ... until true`, where jumps to target become `break`. This is how
    // the jumps of an unrolled loop's `break` (to the code after every copy of the body) are expressed.
    int liftBreakRegion(int begin, int target, LoopCtx* outer)
    {
        beforeConstruct(begin, target);
        declareLiveAtExit(begin, target, target);
        beforeStatement();

        LoopCtx ctx;
        ctx.breakTarget = target;
        StmtP s = mkStmt(StmtKind::Repeat);
        s->expr = mkExpr(ExprKind::True);
        liftBlock(begin, target, &ctx, s->body);
        finishLoop(ctx, s);
        return target;
    }

    // Lift the construct starting at i with lift(), which returns the index after it. In a function that
    // has unstructured jumps (wrapRegions), a construct that leaves a jump to a point T inside this range
    // unstructured is lifted again as part of `repeat ... until true` spanning [i, T).
    template<typename F>
    int liftWrapping(int i, int end, LoopCtx* ctx, F&& lift)
    {
        if (!wrapRegions)
            return lift();

        Snapshot snap = snapshot();
        std::vector<StmtP>* dest = out;
        size_t outSize = dest->size();
        StmtP last = outSize ? dest->back() : nullptr;
        std::vector<ExprP> lastValues = last ? last->values : std::vector<ExprP>{};
        size_t flagCount = escapeFlags.size();
        std::optional<LoopCtx> savedCtx = ctx ? std::optional<LoopCtx>(*ctx) : std::nullopt;

        int next = lift();

        std::set<int> candidates;
        for (size_t k = snap.failedCount; k < failedTargets.size(); ++k)
        {
            int t = failedTargets[k];
            // a jump to the break target of ctx failed despite being a break: wrapping again cannot help
            if (t > i && t <= end && !(ctx && t == ctx->breakTarget))
                candidates.insert(t);
        }
        for (auto it = candidates.rbegin(); it != candidates.rend(); ++it)
        {
            if (!singleEntryRegion(i, *it))
                continue;
            restore(snap);
            dest->resize(outSize);
            if (last)
                last->values = lastValues;
            escapeFlags.resize(flagCount);
            if (ctx)
                *ctx = *savedCtx;
            return liftBreakRegion(i, *it, ctx);
        }
        return next;
    }

    void liftRange(int begin, int end, LoopCtx* ctx)
    {
        int i = begin;
        while (i < end)
        {
            if (pendingEscape)
            {
                i = resolveEscape(i, end, ctx);
                if (pendingEscape && i >= end)
                    return;
                continue;
            }

            // unreachable code (dead jumps after `if c then else break end`, code that constant folding cut
            // off) never runs: printing it could put statements after a break or return
            if (!reachable[an.cfg.blockOfInsn[i]])
            {
                i++;
                continue;
            }

            auto loop = loopEnds.find(i);
            if (loop != loopEnds.end() && loop->second < end)
            {
                int back = loop->second;
                i = liftWrapping(i, end, ctx, [&] {
                    liftLoop(i, back, ctx);
                    return back + 1;
                });
                continue;
            }

            const Insn& in = an.insns[i];

            if (in.op == LOP_FORNPREP)
            {
                i = liftWrapping(i, end, ctx, [&] { return liftNumFor(i, end); });
                continue;
            }
            if (in.op == LOP_FORGPREP || in.op == LOP_FORGPREP_NEXT || in.op == LOP_FORGPREP_INEXT)
            {
                i = liftWrapping(i, end, ctx, [&] { return liftGenFor(i, end); });
                continue;
            }
            if (isCondJump(in.op))
            {
                i = liftWrapping(i, end, ctx, [&] { return liftIf(i, end, ctx); });
                if (ctx && ctx->sawUntil)
                    return;
                continue;
            }
            if (isUncondJump(in.op) || (in.op == LOP_LOADB && in.c != 0))
            {
                if (in.op == LOP_LOADB)
                    liftSimple(i);
                int target = an.targetIdx(i);
                if (target > i && target <= end && allUnreachable(i + 1, target))
                {
                    // jump to the next reachable instruction (left behind by loop unrolling, or over the dead
                    // jump that follows `if c then else break end`): no effect
                }
                else if (isLoopExit(ctx, target))
                    emit(mkStmt(StmtKind::Break));
                else if (ctx && (target == ctx->continueTarget || target == ctx->headerIdx))
                    {
                    ctx->sawContinue = true;
                    emit(mkStmt(StmtKind::Continue));
                }
                else if ((target == end || jumpToJoinIsFallthrough(end, target)) && allUnreachable(i + 1, end))
                {
                    // jump to the end of this range or to the join of an enclosing if: nothing to do
                }
                else if (canEscape(ctx, target))
                {
                    // leaving the loop to a point past its exit (an inlined return): flag it and break
                    for (const StmtP& s : escapeStmts(ctx, target))
                        emit(s);
                }
                else if (target > i && target <= end)
                {
                    // forward jump inside the range that the structurer did not claim: lift the skipped
                    // code as a nested block after the jump, which preserves semantics when the target
                    // is only reachable from here
                    comment("luaudec: unstructured forward jump to pc " + std::to_string(in.jumpTarget) + " (pc " + std::to_string(in.pc) + ")");
                }
                else
                {
                    if (target > i)
                        failedTargets.push_back(target);
                    unsupported(i, "unstructured jump");
                }
                i++;
                continue;
            }
            if (in.op == LOP_FORNLOOP || in.op == LOP_FORGLOOP || in.op == LOP_CMPPROTO)
            {
                unsupported(i, "unexpected loop instruction");
                i++;
                continue;
            }

            if (int consumed = trySwap(i))
            {
                i += consumed;
                continue;
            }

            liftSimple(i);
            i++;
        }
    }

    // `a, b = b, a` compiles to MOVE tmp, a; MOVE a, b; MOVE b, tmp.
    int trySwap(int idx)
    {
        if (idx + 2 >= int(an.insns.size()))
            return 0;
        const Insn& m1 = an.insns[idx];
        const Insn& m2 = an.insns[idx + 1];
        const Insn& m3 = an.insns[idx + 2];
        if (m1.op != LOP_MOVE || m2.op != LOP_MOVE || m3.op != LOP_MOVE)
            return 0;
        int tmp = m1.a, ra = m1.b, rb = m2.b;
        if (m2.a != ra || m3.a != rb || m3.b != tmp || ra == rb || tmp == ra || tmp == rb)
            return 0;
        if (!hasStickyVar(ra) || !hasStickyVar(rb) || pending[ra] || pending[rb])
            return 0;
        if (an.countUsesFrom(idx + 3, tmp, false).count > 0)
            return 0;

        dropPending(tmp);
        // ra receives rb's value and rb receives ra's; list the lower register first like the source usually does
        int first = std::min(ra, rb), second = std::max(ra, rb);
        StmtP s = mkStmt(StmtKind::Assign);
        s->targets = {mkName(ExprKind::Local, vars[first].name, first), mkName(ExprKind::Local, vars[second].name, second)};
        s->values = {mkName(ExprKind::Local, vars[second].name, second), mkName(ExprKind::Local, vars[first].name, first)};
        noteAssigned(vars[first].name);
        noteAssigned(vars[second].name);
        emit(s);
        return 3;
    }

    // Lift [begin, end) as a nested block in a fresh scope.
    void liftBlock(int begin, int end, LoopCtx* ctx, std::vector<StmtP>& stmts)
    {
        std::vector<StmtP>* saved = out;
        out = &stmts;
        pushScope();
        liftRange(begin, end, ctx);
        flushFrom(begin);
        popScope();
        out = saved;
    }

    // Declare variables that are assigned inside [begin, end) and still needed at joinIdx.
    void declareLiveAfter(int begin, int end, int joinIdx, const std::set<int>& exclude = {})
    {
        std::set<int> written = an.writtenIn(begin, end);
        for (int r : written)
        {
            if (exclude.count(r))
                continue;
            if (!an.liveAt(joinIdx, r))
                continue;
            // a debug local whose range ended before the construct no longer owns the register (inlined
            // copies of a function reuse it for their result); the value at the join is a new variable
            if (hasVar(r) && !pending[r] && begin < int(an.insns.size()) && vars[r].debugEndPc <= an.insns[begin].pc)
                clearVar(r);
            declareBefore(r, false, joinIdx);
        }
    }

    // Like declareLiveAfter for a loop (or block) spanning [begin, end) that exits to exitIdx, also
    // counting values carried by escapes past the exit (`flag = true; break`).
    void declareLiveAtExit(int begin, int end, int exitIdx, const std::set<int>& exclude = {})
    {
        std::set<int> escapes = escapeTargetsIn(begin, end, exitIdx);
        for (int r : an.writtenIn(begin, end))
        {
            if (exclude.count(r))
                continue;
            bool live = an.liveAt(exitIdx, r);
            for (int t : escapes)
                live = live || an.liveAt(t, r);
            if (live)
                declareBefore(r, false, exitIdx);
        }
    }

    void liftLoop(int headerIdx, int backIdx, LoopCtx* outer)
    {
        int exitIdx = backIdx + 1;

        beforeConstruct(headerIdx, exitIdx);
        std::set<int> written = an.writtenIn(headerIdx, exitIdx);
        // jumps past the exit (inlined returns) become `escaped = true; break`: values they carry to their
        // target need a variable that outlives the loop, like values carried to the exit
        std::set<int> escapeTargets = escapeTargetsIn(headerIdx, backIdx, exitIdx);
        for (int r : written)
        {
            bool liveAtEscape = false;
            for (int t : escapeTargets)
                liveAtEscape = liveAtEscape || an.liveAt(t, r);
            if (an.liveIn[an.cfg.blockOf(headerIdx).id][r] || an.liveAt(exitIdx, r) || liveAtEscape)
                declareBefore(r, false);
        }
        beforeStatement();

        LoopCtx ctx;
        ctx.breakTarget = exitIdx;
        ctx.continueTarget = backIdx;
        ctx.headerIdx = headerIdx;

        // while loop: a condition chain at the header that exits the loop
        ChainCands cands = findCondChain(headerIdx, backIdx);
        for (size_t i = cands.prefixes.size(); i-- > 0;)
        {
            const ChainPrefix& prefix = cands.prefixes[i];
            if (!prefix.single() || prefix.falseTarget() != exitIdx || prefix.thenStart > backIdx || !chainExpressible(cands, prefix, {prefix.thenStart}))
                continue;

            CondChain chain = buildCond(cands, prefix);
            StmtP s = mkStmt(StmtKind::While);
            s->expr = chain.cond;
            liftBlock(chain.thenStart, backIdx, &ctx, s->body);
            finishLoop(ctx, s);
            return;
        }

        ctx.untilAllowed = true;
        std::vector<StmtP> body;
        ctx.bodyOut = &body;
        liftBlock(headerIdx, backIdx, &ctx, body);

        if (ctx.sawUntil)
        {
            StmtP s = mkStmt(StmtKind::Repeat);
            s->body = body;
            s->expr = ctx.untilCond;
            finishLoop(ctx, s);
        }
        else
        {
            StmtP s = mkStmt(StmtKind::While);
            s->expr = mkExpr(ExprKind::True);
            s->body = body;
            finishLoop(ctx, s);
        }
    }

    // Emit a finished loop statement. When its body jumped past the loop exit, reset the escape
    // flag before the loop and hand the escape to the enclosing range.
    void finishLoop(LoopCtx& ctx, const StmtP& loopStmt)
    {
        if (ctx.escape)
        {
            StmtP reset = mkStmt(StmtKind::Assign);
            reset->targets.push_back(mkName(ExprKind::Local, ctx.escape->flag));
            reset->values.push_back(mkExpr(ExprKind::False));
            pushStmt(reset);
        }
        pushStmt(loopStmt);
        if (ctx.escape)
            pendingEscape = ctx.escape;
    }

    int liftNumFor(int idx, int end)
    {
        const Insn& in = an.insns[idx];
        int exitIdx = an.targetIdx(idx);
        int loopIdx = exitIdx - 1;
        int base = in.a;

        // The compiler threads jumps: when the instruction after FORNLOOP is a JUMP, FORNPREP skips
        // straight to that jump's target; when that JUMP led to a RETURN it is replaced by a copy of the
        // RETURN. The loop then ends at the FORNLOOP that jumps back to the body, and the code right
        // after it is the exit (equivalent to the FORNPREP target).
        if (!(loopIdx > idx && loopIdx < int(an.insns.size()) && an.insns[loopIdx].op == LOP_FORNLOOP && an.insns[loopIdx].a == base))
        {
            for (int j = idx + 1; j < end && j < int(an.insns.size()); ++j)
            {
                const Insn& lp = an.insns[j];
                if (lp.op != LOP_FORNLOOP || lp.a != base || an.targetIdx(j) != idx + 1)
                    continue;
                if (j + 1 <= end && j + 1 < int(an.insns.size()) && exitIdx < int(an.insns.size()))
                {
                    const Insn& after = an.insns[j + 1];
                    const Insn& target = an.insns[exitIdx];
                    bool threadedJump = isUncondJump(after.op) && an.targetIdx(j + 1) == exitIdx;
                    bool copiedReturn = after.op == LOP_RETURN && target.op == LOP_RETURN && after.a == target.a && after.b == target.b;
                    if (threadedJump || copiedReturn)
                    {
                        loopIdx = j;
                        exitIdx = j + 1;
                    }
                }
                break;
            }
        }

        if (loopIdx <= idx || an.insns[loopIdx].op != LOP_FORNLOOP || an.insns[loopIdx].a != base || exitIdx > end)
        {
            unsupported(idx, "malformed numeric for");
            return idx + 1;
        }

        consuming = {base, base + 1, base + 2};
        ExprP from = use(base + 2);
        ExprP to = use(base);
        ExprP step = use(base + 1);
        consuming.clear();

        // when the loop variable is captured by a closure the compiler keeps it in the register right
        // after the control registers and copies the index into it at the top of every iteration
        int bodyBegin = idx + 1;
        int varReg = base + 2;
        if (bodyBegin < loopIdx && an.insns[bodyBegin].op == LOP_MOVE && an.insns[bodyBegin].b == base + 2 && an.insns[bodyBegin].a == base + 3)
        {
            varReg = an.insns[bodyBegin].a;
            bodyBegin++;
        }

        std::set<int> exclude = {base, base + 1, base + 2, varReg};
        beforeConstruct(idx, exitIdx);
        declareLiveAtExit(bodyBegin, loopIdx, exitIdx, exclude);
        declareLoopCarried(bodyBegin, loopIdx, exclude);
        beforeStatement();

        StmtP s = mkStmt(StmtKind::NumFor);
        s->values = {from, to};
        if (!(step->kind == ExprKind::Number && step->number == 1.0))
            s->values.push_back(step);

        LoopCtx ctx;
        ctx.breakTarget = exitIdx;
        ctx.continueTarget = loopIdx;
        ctx.headerIdx = idx;

        static const char* kIndexNames[] = {"i", "j", "k"};

        std::vector<StmtP>* saved = out;
        out = &s->body;
        pushScope();
        const DebugLocal* dl = debugLocalAt(varReg, int(an.insns[bodyBegin < loopIdx ? bodyBegin : loopIdx].pc));
        bool varUnused = bodyBegin < loopIdx && an.countUsesFrom(bodyBegin, varReg, false).count == 0;
        std::string varName = dl ? debugName(dl, varReg, bodyBegin < loopIdx ? bodyBegin : loopIdx) : (varUnused ? "_" : newName(forDepth < 3 ? kIndexNames[forDepth] : ""));
        setVar(varReg, varName, true);
        s->names.push_back(varName);
        for (int r = base; r < base + 3; ++r)
            if (r != varReg)
                clearVar(r);
        forDepth++;
        liftRange(bodyBegin, loopIdx, &ctx);
        forDepth--;
        flushFrom(bodyBegin); // values pending since before the loop stay pending after it
        popScope();
        out = saved;

        finishLoop(ctx, s);
        return exitIdx;
    }

    // Values assigned inside the loop body and read at its top on the next iteration must be
    // variables declared before the loop.
    void declareLoopCarried(int bodyBegin, int bodyEnd, const std::set<int>& exclude)
    {
        std::set<int> written = an.writtenIn(bodyBegin, bodyEnd);
        for (int r : written)
            if (!exclude.count(r) && an.liveAt(bodyBegin, r))
                declareBefore(r, false); // writes inside the body are in a nested scope and assign anyway
    }

    int liftGenFor(int idx, int end)
    {
        const Insn& in = an.insns[idx];
        int loopIdx = an.targetIdx(idx);
        int base = in.a;

        if (loopIdx <= idx || an.insns[loopIdx].op != LOP_FORGLOOP || an.insns[loopIdx].a != base || loopIdx >= end)
        {
            unsupported(idx, "malformed generic for");
            return idx + 1;
        }

        int exitIdx = loopIdx + 1;
        int nvars = int(an.insns[loopIdx].aux & 0xff);

        std::vector<ExprP> iterators;
        if (pending[base] && pending[base]->nresults == 3)
        {
            Pending P = *pending[base];
            pending[base].reset();
            P.expr->multret = true;
            iterators.push_back(P.expr);
        }
        else
        {
            consuming = {base, base + 1, base + 2};
            for (int r = base; r < base + 3; ++r)
                iterators.push_back(use(r));
            consuming.clear();
            while (iterators.size() > 1 && iterators.back()->kind == ExprKind::Nil)
                iterators.pop_back();
        }

        std::set<int> exclude;
        for (int r = base; r < base + 3 + nvars; ++r)
            exclude.insert(r);

        beforeConstruct(idx, exitIdx);
        declareLiveAtExit(idx + 1, loopIdx, exitIdx, exclude);
        declareLoopCarried(idx + 1, loopIdx, exclude);
        beforeStatement();

        StmtP s = mkStmt(StmtKind::GenFor);
        s->values = iterators;

        LoopCtx ctx;
        ctx.breakTarget = exitIdx;
        ctx.continueTarget = loopIdx;
        ctx.headerIdx = idx;

        // `for i, v in ipairs` / `for k, v in pairs`
        bool arrayLike = !iterators.empty() && iterators[0]->kind == ExprKind::Call && iterators[0]->a->kind == ExprKind::Global &&
                         iterators[0]->a->str == "ipairs";
        const char* hints2[] = {arrayLike ? "i" : "k", "v"};

        std::vector<StmtP>* saved = out;
        out = &s->body;
        pushScope();
        for (int r = base; r < base + 3; ++r)
            clearVar(r);
        int bodyPc = int(an.insns[idx + 1 < loopIdx ? idx + 1 : loopIdx].pc);
        for (int v = 0; v < nvars; ++v)
        {
            int reg = base + 3 + v;
            const DebugLocal* dl = debugLocalAt(reg, bodyPc);
            std::string hint = nvars == 1 ? "v" : (v < 2 ? hints2[v] : "");
            bool unused = idx + 1 < loopIdx && an.countUsesFrom(idx + 1, reg, false).count == 0;
            std::string name = dl ? debugName(dl, reg, idx + 1) : (unused ? "_" : newName(hint));
            setVar(reg, name, true);
            s->names.push_back(name);
        }
        liftRange(idx + 1, loopIdx, &ctx);
        flushFrom(idx + 1); // values pending since before the loop stay pending after it
        popScope();
        out = saved;

        finishLoop(ctx, s);
        return exitIdx;
    }

    // Try to lift [begin, end) as an expression that only defines register reg.
    // On success returns the expression and leaves the state as it was before.
    // A value region only runs on one side of a condition. A value with side effects (a call, an index
    // that may invoke a metamethod) that was computed before the region must not be folded into it, or
    // it would only be evaluated conditionally: such values become locals first, then the region is
    // lifted again.
    // Cheap structural test before a speculative liftValueRegion: an expression region ends by writing
    // reg, contains no loops or returns, and only jumps within itself. Without it every `if x then ... end`
    // body was lifted speculatively first, which is exponential in the nesting depth.
    bool couldBeValueRegion(int begin, int end, int reg) const
    {
        if (begin >= end || !an.defsReg(end - 1, reg) || isCondJump(an.insns[end - 1].op) || isUncondJump(an.insns[end - 1].op))
            return false;
        for (int k = begin; k < end; ++k)
        {
            const Insn& in = an.insns[k];
            switch (in.op)
            {
            case LOP_RETURN:
            case LOP_FORNPREP:
            case LOP_FORNLOOP:
            case LOP_FORGPREP:
            case LOP_FORGPREP_NEXT:
            case LOP_FORGPREP_INEXT:
            case LOP_FORGLOOP:
            case LOP_JUMPBACK:
                return false;
            default:
                break;
            }
            if (in.jumpTarget >= 0)
            {
                int t = an.targetIdx(k);
                if (t <= k || t > end)
                    return false;
            }
        }
        return true;
    }

    // held: a value of reg that the caller took out of the pending state and evaluates before the region
    // (the left operand of and/or); it is materialized too when it was computed before an absorbed value.
    // The region is lifted once: on success its effects on the lifter state are kept (the value is taken out
    // of reg), on failure the state is restored. Callers combining several regions snapshot first.
    std::optional<ExprP> liftValueRegion(int begin, int end, int reg, LoopCtx* ctx, Pending* held = nullptr)
    {
        std::vector<int> absorbed;
        std::optional<ExprP> result = tryLiftValueRegion(begin, end, reg, ctx, absorbed);
        if (absorbed.empty())
            return result;
        int latest = -1;
        for (int r : absorbed)
            if (pending[r])
                latest = std::max(latest, pending[r]->defIdx);
        if (held && !pending[reg] && held->declName.empty() && !isPure(held->expr) && held->defIdx < latest)
        {
            pending[reg] = *held;
            absorbed.push_back(reg);
        }
        std::sort(absorbed.begin(), absorbed.end(), [&](int x, int y) {
            return (pending[x] ? pending[x]->defIdx : -1) < (pending[y] ? pending[y]->defIdx : -1);
        });
        for (int r : absorbed)
        {
            if (!pending[r])
                continue;
            ExprP read = materialize(r);
            if (held && r == reg)
            {
                held->expr = read;
                pending[reg].reset();
            }
        }
        absorbed.clear();
        result = tryLiftValueRegion(begin, end, reg, ctx, absorbed);
        return absorbed.empty() ? result : std::nullopt;
    }

    std::optional<ExprP> tryLiftValueRegion(int begin, int end, int reg, LoopCtx* ctx, std::vector<int>& absorbed)
    {
        if (begin > end)
            return std::nullopt;

        Snapshot snap = snapshot();
        int savedRegion = exprRegionReg;
        exprRegionReg = reg;

        std::vector<StmtP> stmts;
        std::vector<StmtP>* saved = out;
        out = &stmts;
        bool ok = true;
        try
        {
            liftRange(begin, end, ctx);
        }
        catch (const LiftError&)
        {
            ok = false;
        }
        out = saved;
        exprRegionReg = savedRegion;

        std::optional<ExprP> result;
        if (ok && stmts.empty() && pending[reg] && pending[reg]->defIdx >= begin && pending[reg]->method.empty())
        {
            for (int r = 0; r < int(snap.pending.size()); ++r)
            {
                const std::optional<Pending>& before = snap.pending[r];
                if (r == reg && before && before->defIdx >= begin)
                    continue;
                bool consumed = before && (!pending[r] || pending[r]->defIdx != before->defIdx);
                if (consumed && before->declName.empty() && !isPure(before->expr))
                    absorbed.push_back(r);
            }
        }
        if (!absorbed.empty())
        {
            restore(snap);
            return std::nullopt;
        }
        if (ok && stmts.empty() && pending[reg] && pending[reg]->defIdx >= begin && pending[reg]->method.empty())
        {
            bool others = false;
            for (int r = 0; r < int(pending.size()); ++r)
            {
                if (r == reg || !pending[r])
                    continue;
                bool existed = snap.pending[r] && snap.pending[r]->defIdx == pending[r]->defIdx;
                if (!existed && needsFlush(*pending[r]))
                    others = true;
            }
            if (!others)
                result = pending[reg]->expr;
        }

        if (result)
        {
            pending[reg].reset();
            return result;
        }
        restore(snap);
        return result;
    }

    struct ChainBlock
    {
        int start; // first instruction of the block (setup instructions)
        int jump;  // the conditional jump that ends it
        bool always = false; // an unconditional forward JUMP ending the chain (`or nil`, `and false`)
    };

    struct ChainPrefix
    {
        int count;
        int thenStart;
        std::vector<int> falses; // distinct non-chain jump targets, ascending (1 or 2 entries)

        bool single() const
        {
            return falses.size() == 1;
        }
        int falseTarget() const
        {
            return falses.front();
        }
    };

    struct ChainCands
    {
        std::vector<ChainBlock> blocks;
        std::vector<ChainPrefix> prefixes; // valid prefixes in increasing length
    };

    // Find the chain of condition blocks starting at start (which may begin with setup
    // instructions before its first conditional jump). Blocks must not produce statements.
    ChainCands findCondChain(int start, int limit)
    {
        ChainCands result;

        Snapshot snap = snapshot();
        {
            std::vector<StmtP> scratch;
            std::vector<StmtP>* saved = out;
            out = &scratch;
            int savedChainStart = chainStart, savedOldFlushes = oldFlushes;
            chainStart = start;
            oldFlushes = 0;
            int cursor = start;
            while (cursor < limit && (cursor == start || !isLoopHeader(cursor)))
            {
                int k = cursor;
                while (k < limit && isSimpleInsn(an.insns[k]))
                    k++;
                // a constant operand that is never true (`... or nil`) compiles to a plain jump to the false target:
                // it ends the chain like a condition that always jumps
                if (k == cursor && cursor != start && k < limit && an.insns[k].op == LOP_JUMP && an.insns[k].jumpTarget >= 0 &&
                    an.targetIdx(k) > k + 1)
                {
                    result.blocks.push_back(ChainBlock{cursor, k, true});
                    break;
                }
                if (k >= limit || !isCondJump(an.insns[k].op))
                    break;

                // statements that merely declare values defined before the chain are fine: they end
                // up before the if. Anything else means this block is a body, not a condition.
                size_t before = scratch.size();
                int flushesBefore = oldFlushes;
                bool ok = true;
                try
                {
                    for (int j = cursor; j < k; ++j)
                        liftSimple(j);
                    if (scratch.size() - before == size_t(oldFlushes - flushesBefore))
                        jumpCondition(k);
                    // a value with side effects that the block computes but its jump does not consume
                    // belongs to the code after the condition, which only runs on one path
                    for (int r = 0; r < int(pending.size()); ++r)
                        if (pending[r] && pending[r]->defIdx >= cursor && !isPure(pending[r]->expr))
                            ok = false;
                }
                catch (const LiftError&)
                {
                    ok = false;
                }
                if (!ok || scratch.size() - before != size_t(oldFlushes - flushesBefore))
                    break;

                result.blocks.push_back(ChainBlock{cursor, k});
                cursor = k + 1;
            }
            chainStart = savedChainStart;
            oldFlushes = savedOldFlushes;
            out = saved;
        }
        restore(snap);

        for (int n = 1; n <= int(result.blocks.size()); ++n)
        {
            int S = result.blocks[n - 1].jump + 1;
            std::set<int> intermediate;
            for (int j = 1; j < n; ++j)
                intermediate.insert(result.blocks[j].start);

            std::set<int> falses;
            bool ok = true;
            for (int j = 0; j < n; ++j)
            {
                int t = an.targetIdx(result.blocks[j].jump);
                if (t == S || intermediate.count(t))
                    continue;
                if (t >= start && t < S)
                {
                    ok = false; // jumps into the middle of a chain block
                    break;
                }
                falses.insert(t);
            }
            if (!ok || falses.empty() || falses.size() > 2)
                continue;
            ChainPrefix prefix;
            prefix.count = n;
            prefix.thenStart = S;
            prefix.falses.assign(falses.begin(), falses.end());
            result.prefixes.push_back(prefix);
        }

        return result;
    }

    // Boolean materialization with jumps straight to the join: the value at the join is whatever reg held
    // when the jump was taken. The condition treats it as the literal joinIsTrue, which is only right if
    // reg was last set to that literal (before the chain, or by a LOADB in an earlier block's setup).
    bool joinJumpsCarryLiteral(const ChainCands& cands, const ChainPrefix& prefix, int reg, int join, bool joinIsTrue, bool preloaded) const
    {
        std::optional<bool> current;
        if (preloaded && pending[reg])
            current = pending[reg]->expr->kind == ExprKind::True;
        for (int j = 0; j < prefix.count; ++j)
        {
            const ChainBlock& blk = cands.blocks[j];
            for (int k = blk.start; k < blk.jump; ++k)
                if (an.defsReg(k, reg))
                    current = an.insns[k].op == LOP_LOADB && an.insns[k].c == 0 ? std::optional<bool>(an.insns[k].b != 0) : std::nullopt;
            if (an.targetIdx(blk.jump) == join && (!current || *current != joinIsTrue))
                return false;
        }
        return true;
    }

    void materializeImpureReadsIn(const ChainCands& cands, size_t firstBlock)
    {
        if (cands.blocks.empty())
            return;
        int chainStartIdx = cands.blocks[0].start;
        std::vector<int> regs;
        size_t count = 0;
        for (const ChainPrefix& prefix : cands.prefixes)
            count = std::max(count, size_t(prefix.count));
        std::set<int> redefined; // registers the chain writes before the read: those reads see new values
        for (size_t j = 0; j < count; ++j)
            for (int k = cands.blocks[j].start; k <= cands.blocks[j].jump; ++k)
            {
                if (j >= firstBlock)
                    for (int r : an.uses[k])
                        if (!redefined.count(r) && r < int(pending.size()) && pending[r] && pending[r]->defIdx < chainStartIdx &&
                            !isPure(pending[r]->expr))
                            regs.push_back(r);
                for (int r : an.defs[k])
                    redefined.insert(r);
            }
        std::sort(regs.begin(), regs.end(), [&](int x, int y) {
            return (pending[x] ? pending[x]->defIdx : -1) < (pending[y] ? pending[y]->defIdx : -1);
        });
        for (int r : regs)
            if (pending[r])
                materialize(r);
    }

    // Does every jump of the chain that exits to F leave the operand value in reg? That is how the
    // compiler materializes `a and b` / `a or b` when the falsy (or truthy) operand is the result.
    // orForm is set from the last block: JUMPIF falls into the region when the value is falsy.
    bool chainCarriesValue(const ChainCands& cands, const ChainPrefix& prefix, int reg, int F, bool& orForm) const
    {
        const ChainBlock& last = cands.blocks[prefix.count - 1];
        const Insn& lastJump = an.insns[last.jump];
        if ((lastJump.op != LOP_JUMPIF && lastJump.op != LOP_JUMPIFNOT) || lastJump.a != reg)
            return false;

        for (int j = 0; j < prefix.count; ++j)
        {
            const ChainBlock& blk = cands.blocks[j];
            if (an.targetIdx(blk.jump) != F)
                continue;
            const Insn& jump = an.insns[blk.jump];
            if ((jump.op != LOP_JUMPIF && jump.op != LOP_JUMPIFNOT) || jump.a != reg)
                return false;
            bool defined = false;
            for (int k = blk.start; k < blk.jump; ++k)
                if (an.defsReg(k, reg))
                    defined = true;
            if (!defined)
                return false;
        }

        orForm = lastJump.op == LOP_JUMPIF;
        return true;
    }

    // Lift the chain blocks for real and build the condition under which control reaches one of
    // the targets in trueSet (thenStart counts as reached when the last block falls through).
    CondChain buildCond(const ChainCands& cands, const ChainPrefix& prefix, const std::set<int>& trueSet, bool fallIsTrue)
    {
        std::vector<ExprP> jumpConds;
        std::vector<int> targets;
        std::vector<int> starts;
        for (int j = 0; j < prefix.count; ++j)
        {
            const ChainBlock& blk = cands.blocks[j];
            for (int k = blk.start; k < blk.jump; ++k)
                liftSimple(k);
            jumpConds.push_back(blk.always ? mkExpr(ExprKind::True) : jumpCondition(blk.jump));
            targets.push_back(an.targetIdx(blk.jump));
            starts.push_back(blk.start);
        }

        CondChain chain;
        chain.count = prefix.count;
        chain.thenStart = prefix.thenStart;
        chain.falseTarget = prefix.falseTarget();
        chain.cond = buildChain(jumpConds, targets, starts, 0, prefix.count, trueSet, fallIsTrue);
        return chain;
    }

    // Statement form: the condition for reaching thenStart.
    CondChain buildCond(const ChainCands& cands, const ChainPrefix& prefix)
    {
        return buildCond(cands, prefix, {prefix.thenStart}, true);
    }

    // Condition for reaching a true target from block lo; falling off block hi-1 is true iff fallIsTrue.
    ExprP buildChain(const std::vector<ExprP>& conds, const std::vector<int>& targets, const std::vector<int>& starts, int lo, int hi, const std::set<int>& trueSet, bool fallIsTrue)
    {
        if (lo >= hi)
            return mkExpr(fallIsTrue ? ExprKind::True : ExprKind::False);

        ExprP jc = conds[lo];
        int t = targets[lo];

        for (int j = lo + 1; j < hi; ++j)
        {
            if (starts[j] == t)
            {
                ExprP rest = buildChain(conds, targets, starts, j, hi, trueSet, fallIsTrue);
                if (skipRegionExits(targets, starts, lo, j, hi, trueSet) == SkipExits::False)
                {
                    // the skipped blocks either exit false or reach block j: `(jc or reachesJ) and rest`
                    ExprP reachesJ = buildChain(conds, targets, starts, lo + 1, j, {t}, true);
                    return mkAnd(mkOr(jc, reachesJ), rest);
                }
                // the skipped blocks either reach a true target or block j: `(not jc and inner) or rest`
                ExprP inner = buildChain(conds, targets, starts, lo + 1, j, trueSet, false);
                return mkOr(mkAnd(negate(jc), inner), rest);
            }
        }

        if (trueSet.count(t))
            return mkOr(jc, buildChain(conds, targets, starts, lo + 1, hi, trueSet, fallIsTrue));
        return mkAnd(negate(jc), buildChain(conds, targets, starts, lo + 1, hi, trueSet, fallIsTrue));
    }

    // Where the blocks (lo, j) skipped by block lo's jump to block j can go besides block j.
    enum class SkipExits
    {
        None,  // only block j (or each other)
        True,  // also true targets
        False, // also false targets
        Mixed, // both, or into the middle of the rest of the chain: not expressible without re-evaluation
    };

    SkipExits skipRegionExits(const std::vector<int>& targets, const std::vector<int>& starts, int lo, int j, int hi, const std::set<int>& trueSet) const
    {
        bool toTrue = false, toFalse = false;
        for (int k = lo + 1; k < j; ++k)
        {
            int t = targets[k];
            if (t == starts[j])
                continue;
            bool internal = false, intoRest = false;
            for (int m = lo + 2; m < hi; ++m)
                if (starts[m] == t)
                    (m < j ? internal : intoRest) = true;
            if (internal)
                continue;
            if (intoRest)
                return SkipExits::Mixed;
            (trueSet.count(t) ? toTrue : toFalse) = true;
        }
        if (toTrue && toFalse)
            return SkipExits::Mixed;
        return toTrue ? SkipExits::True : toFalse ? SkipExits::False : SkipExits::None;
    }

    // Can buildChain express the chain of this prefix exactly (each condition evaluated once)?
    bool chainExpressible(const ChainCands& cands, const ChainPrefix& prefix, const std::set<int>& trueSet) const
    {
        std::vector<int> targets, starts;
        for (int j = 0; j < prefix.count; ++j)
        {
            targets.push_back(an.targetIdx(cands.blocks[j].jump));
            starts.push_back(cands.blocks[j].start);
        }
        return chainExpressible(targets, starts, 0, prefix.count, trueSet);
    }

    bool chainExpressible(const std::vector<int>& targets, const std::vector<int>& starts, int lo, int hi, const std::set<int>& trueSet) const
    {
        if (lo >= hi)
            return true;
        int t = targets[lo];
        for (int j = lo + 1; j < hi; ++j)
        {
            if (starts[j] != t)
                continue;
            SkipExits exits = skipRegionExits(targets, starts, lo, j, hi, trueSet);
            if (exits == SkipExits::Mixed)
                return false;
            bool innerOk = exits == SkipExits::False ? chainExpressible(targets, starts, lo + 1, j, {t})
                                                     : chainExpressible(targets, starts, lo + 1, j, trueSet);
            return innerOk && chainExpressible(targets, starts, j, hi, trueSet);
        }
        return chainExpressible(targets, starts, lo + 1, hi, trueSet);
    }

    int liftIf(int idx, int end, LoopCtx* ctx)
    {
        const Insn& first = an.insns[idx];

        // value pattern: `Rx = e1; JUMPIF(NOT) Rx L; Rx = e2; L:` is `e1 and/or e2`
        if ((first.op == LOP_JUMPIF || first.op == LOP_JUMPIFNOT) && pending[first.a] && pending[first.a]->declName.empty() &&
            pending[first.a]->method.empty())
        {
            int reg = first.a;
            int target = an.targetIdx(idx);
            if (target > idx + 1 && target <= end)
            {
                bool trailingJump = isUncondJump(an.insns[target - 1].op) || (an.insns[target - 1].op == LOP_JUMPIF && an.insns[target - 1].a == reg);
                if (!trailingJump && couldBeValueRegion(idx + 1, target, reg))
                {
                    // take e1 out first: the region overwrites the register and would otherwise flush it
                    Pending lhsPending = *pending[reg];
                    pending[reg].reset();
                    std::optional<ExprP> rhs = liftValueRegion(idx + 1, target, reg, ctx, &lhsPending);
                    if (rhs)
                    {
                        ExprP combined = mkBinOp(first.op == LOP_JUMPIFNOT ? "and" : "or", lhsPending.expr, *rhs);
                        def(reg, combined, target - 1, std::string(), 1, target);
                        return target;
                    }
                    pending[reg] = lhsPending;

                    // not a value pattern after all: `local x = e1; if not x then ... x = e2 end`. The value
                    // is read by the condition and again later, so it needs to be a variable now
                    if (an.countUses(lhsPending.defIdx, reg).count >= 2)
                        declareBefore(reg, false);
                }
            }
        }

        ChainCands cands = findCondChain(idx, end);
        if (cands.prefixes.empty())
        {
            unsupported(idx, "unstructured conditional jump");
            return idx + 1;
        }

        // blocks after the first are only evaluated on some paths: values with side effects that were
        // computed before the chain and read there become locals first
        materializeImpureReadsIn(cands, 1);

        // value patterns are checked on the shortest chains first so a dead `a and b or c`
        // is not swallowed by the condition of the statement that follows it
        for (const ChainPrefix& prefix : cands.prefixes)
        {
            int S = prefix.thenStart;
            int F = prefix.falseTarget();

            // boolean materialization: JUMP cond; LOADB Rx b +1; LOADB Rx !b
            // optionally preceded by `LOADB Rx lit` with jumps to the join keeping lit
            if (F == S + 1 && F < end && an.insns[S].op == LOP_LOADB && an.insns[S].c != 0 && an.targetIdx(S) == F + 1 &&
                an.insns[F].op == LOP_LOADB && an.insns[F].a == an.insns[S].a && an.insns[F].c == 0 && an.insns[F].b != an.insns[S].b)
            {
                int reg = an.insns[S].a;
                int join = F + 1;
                bool preloaded = pending[reg] && pending[reg]->declName.empty() &&
                                 (pending[reg]->expr->kind == ExprKind::True || pending[reg]->expr->kind == ExprKind::False);
                if (prefix.single() || (preloaded && prefix.falses.size() == 2 && prefix.falses[1] == join))
                {
                    std::set<int> trueSet;
                    if (an.insns[F].b)
                        trueSet.insert(F);
                    if (preloaded && pending[reg]->expr->kind == ExprKind::True)
                        trueSet.insert(join);
                    if (chainExpressible(cands, prefix, trueSet) && joinJumpsCarryLiteral(cands, prefix, reg, join, trueSet.count(join) != 0, preloaded))
                    {
                        if (preloaded)
                            pending[reg].reset();
                        CondChain chain = buildCond(cands, prefix, trueSet, an.insns[S].b != 0);
                        def(reg, chain.cond, F, std::string(), 1, join);
                        return join;
                    }
                }
            }

            if (!prefix.single() || F > end || !chainExpressible(cands, prefix, {prefix.thenStart}))
                continue;

            // The value regions are checked after the condition consumed its operands, in program
            // order; the snapshot is restored when no pattern matches this prefix.
            Snapshot beforeCond = snapshot();
            CondChain chain = buildCond(cands, prefix);

            // `cond and e2 or e3`: JUMP !cond -> F; Rx = e2; JUMPIF Rx -> T; F: Rx = e3; T:
            if (F - 1 > S && an.insns[F - 1].op == LOP_JUMPIF)
            {
                int reg = an.insns[F - 1].a;
                int T = an.targetIdx(F - 1);
                if (T > F && T <= end)
                {
                    Snapshot beforeValues = snapshot();
                    std::optional<ExprP> e2 = liftValueRegion(S, F - 1, reg, ctx);
                    std::optional<ExprP> e3 = e2 ? liftValueRegion(F, T, reg, ctx) : std::nullopt;
                    if (e2 && e3)
                    {
                        def(reg, mkOrValue(mkAndValue(chain.cond, *e2), *e3), T - 1, std::string(), 1, T);
                        return T;
                    }
                    restore(beforeValues);
                }
            }

            // A chain whose false exits carry a value in Rx followed by a region computing Rx:
            //   `Rx = lit; JUMP !cond -> F; Rx = e2; F:`      is `cond and e2` (lit false) / `not cond or e2` (lit true)
            //   `... Rx = a; JUMPIFNOT Rx -> F; Rx = e2; F:` is `cond and e2` where cond materializes a
            //   `... Rx = a; JUMPIF Rx -> F; Rx = e2; F:`    is `not cond or e2`
            if (F - 1 >= S && !isUncondJump(an.insns[F - 1].op) && !isCondJump(an.insns[F - 1].op) && an.defs[F - 1].size() == 1)
            {
                int reg = an.defs[F - 1][0];
                std::optional<Pending> literal;
                if (pending[reg] && pending[reg]->declName.empty() && pending[reg]->method.empty() &&
                    (pending[reg]->expr->kind == ExprKind::True || pending[reg]->expr->kind == ExprKind::False))
                    literal = *pending[reg];

                bool orForm = false;
                bool applies = false;
                if (literal)
                {
                    orForm = literal->expr->kind == ExprKind::True;
                    applies = true;
                }
                else if (chainCarriesValue(cands, prefix, reg, F, orForm))
                {
                    applies = true;
                }

                if (applies)
                {
                    if (literal)
                        pending[reg].reset();
                    std::optional<ExprP> e2 = liftValueRegion(S, F, reg, ctx);
                    if (e2)
                    {
                        ExprP value = orForm ? mkOrValue(negate(chain.cond), *e2) : mkAndValue(chain.cond, *e2);
                        def(reg, value, F - 1, std::string(), 1, F);
                        return F;
                    }
                    if (literal)
                        pending[reg] = *literal;
                }
            }

            restore(beforeCond);
        }

        const ChainPrefix* chosen = nullptr;
        for (const ChainPrefix& prefix : cands.prefixes)
            if (prefix.single() && chainExpressible(cands, prefix, {prefix.thenStart}))
                chosen = &prefix;
        if (!chosen)
        {
            unsupported(idx, "conditional jump with several targets");
            return idx + 1;
        }

        CondChain chain = buildCond(cands, *chosen);
        int S = chain.thenStart;
        int F = chain.falseTarget;

        // repeat ... until cond: the chain falls through into the back jump and exits the loop
        if (ctx && ctx->untilAllowed && out == ctx->bodyOut && !ctx->sawContinue && S == end && isLoopExit(ctx, F))
        {
            ctx->sawUntil = true;
            ctx->untilCond = negate(chain.cond);
            return S;
        }

        // the false edge leaves the loop: if not cond then break end
        if (isLoopExit(ctx, F))
        {
            emit(makeIf(negate(chain.cond), {mkStmt(StmtKind::Break)}));
            return S;
        }

        // the false edge goes back to the loop header: if not cond then continue end
        // (a forward jump to the loop's continue point is one only when it leaves the current range: one
        // to the end of the range is an ordinary if at the end of the body)
        if (ctx && (F == ctx->headerIdx || (F == ctx->continueTarget && (F < S || F > end))))
        {
            ctx->sawContinue = true;
            emit(makeIf(negate(chain.cond), {mkStmt(StmtKind::Continue)}));
            return S;
        }

        // a branch that ends the function with its own RETURN may jump to the function's final RETURN
        // instead of to its own end; both do the same thing
        auto bareReturn = [&](int i) {
            return i >= 0 && i < int(an.insns.size()) && an.insns[i].op == LOP_RETURN && an.insns[i].b == 1;
        };
        if (F > end && bareReturn(F) && end - 1 >= S && bareReturn(end - 1))
            F = end - 1; // the branch's own RETURN stays after this if, as in the source

        // the false edge goes straight to the join of an enclosing if (the compiler shortcuts through
        // the enclosing branch's trailing jump): the then body simply runs to the end of this range
        if (F > end && jumpToJoinIsFallthrough(end, F))
            F = end;

        // the false edge leaves the loop to a point past its exit: if not cond then flag = true; break end
        if (F > end && canEscape(ctx, F))
        {
            emit(makeIf(negate(chain.cond), escapeStmts(ctx, F)));
            return S;
        }

        if (F < S || F > end)
        {
            if (F > S)
                failedTargets.push_back(F);
            // cannot express the false edge: keep the condition on the rest of the range so the true
            // path at least stays correct, and say so
            unsupported(idx, "conditional jump leaves the current block");
            beforeConstruct(S, end);
            declareLiveAfter(S, end, end);
            beforeStatement();
            std::vector<StmtP> body;
            liftBlock(S, end, ctx, body);
            pushStmt(makeIf(chain.cond, body));
            return end;
        }

        int thenEnd = F;
        int elseEnd = -1;
        StmtP tail;

        if (F - 1 >= S && isUncondJump(an.insns[F - 1].op))
        {
            int T = an.targetIdx(F - 1);
            bool emptyThen = F - 1 == S;
            if (isDeadJump(F - 1) && ((ctx && T == ctx->breakTarget) || rangeJumpsTo(S, F - 1, F)))
            {
                // an unreachable jump to the loop exit (or past the copies of an unrolled loop, when the
                // branch itself jumps to F) is the else body of a nested `if c then else break end` (the
                // condition jumps to the exit directly), not a trailing jump of this branch: there is no
                // else branch starting at F
                thenEnd = F - 1;
            }
            else if (ctx && T == ctx->breakTarget)
            {
                thenEnd = F - 1;
                tail = mkStmt(StmtKind::Break);
            }
            else if (ctx && emptyThen && (T == ctx->continueTarget || T == ctx->headerIdx))
            {
                // `if c then continue end` rather than an if with an empty then and everything in the else
                thenEnd = F - 1;
                ctx->sawContinue = true;
                tail = mkStmt(StmtKind::Continue);
            }
            else if (T > F && T <= end)
            {
                thenEnd = F - 1;
                elseEnd = T;
            }
            else if (T > end && jumpToJoinIsFallthrough(end, T))
            {
                // nested inside another if's branch: jumping to the outer join ends this branch too
                thenEnd = F - 1;
                elseEnd = end;
            }
            else if (ctx && (T == ctx->continueTarget || T == ctx->headerIdx))
            {
                thenEnd = F - 1;
                ctx->sawContinue = true;
                tail = mkStmt(StmtKind::Continue);
            }
        }

        int joinIdx = elseEnd >= 0 ? elseEnd : F;

        beforeConstruct(S, joinIdx);
        declareLiveAfter(S, joinIdx, joinIdx);
        beforeStatement();

        StmtP s = mkStmt(StmtKind::If);
        IfClause clause;
        clause.cond = chain.cond;
        joinStack.push_back(joinIdx);
        liftBlock(S, thenEnd, ctx, clause.body);
        joinStack.pop_back();
        if (tail)
            clause.body.push_back(tail);
        s->clauses.push_back(clause);

        if (elseEnd >= 0)
        {
            std::vector<StmtP> elseBody;
            joinStack.push_back(joinIdx);
            liftBlock(F, elseEnd, ctx, elseBody);
            joinStack.pop_back();

            // both branches assign the same variable and nothing else: x = if c then a else b
            if (!tail && clause.body.size() == 1 && elseBody.size() == 1 && isSimpleAssign(clause.body[0]) && isSimpleAssign(elseBody[0]) &&
                clause.body[0]->targets[0]->str == elseBody[0]->targets[0]->str)
            {
                ExprP value = mkExpr(ExprKind::IfElse);
                value->a = chain.cond;
                value->b = clause.body[0]->values[0];
                value->args.push_back(elseBody[0]->values[0]);
                StmtP assign = mkStmt(StmtKind::Assign);
                assign->targets = clause.body[0]->targets;
                assign->values.push_back(value);
                pushStmt(assign);
                return joinIdx;
            }

            if (elseBody.size() == 1 && elseBody[0]->kind == StmtKind::If)
            {
                for (const IfClause& c : elseBody[0]->clauses)
                    s->clauses.push_back(c);
                s->hasElse = elseBody[0]->hasElse;
                s->elseBody = elseBody[0]->elseBody;
            }
            else
            {
                s->hasElse = true;
                s->elseBody = elseBody;
            }
        }

        pushStmt(s);
        return joinIdx;
    }

    static bool isSimpleAssign(const StmtP& s)
    {
        return s->kind == StmtKind::Assign && s->targets.size() == 1 && s->values.size() == 1 && s->targets[0]->kind == ExprKind::Local &&
               !s->values[0]->multret;
    }

    static StmtP makeIf(ExprP cond, std::vector<StmtP> body)
    {
        StmtP s = mkStmt(StmtKind::If);
        IfClause clause;
        clause.cond = std::move(cond);
        clause.body = std::move(body);
        s->clauses.push_back(clause);
        return s;
    }

    // ----- entry point -----

    FunctionP liftFunction()
    {
        FunctionP fn = std::make_shared<FunctionBody>();
        fn->vararg = p.isvararg;

        for (int i = 0; i < p.numparams; ++i)
        {
            const DebugLocal* dl = debugLocalAt(i, 0);
            std::string name;
            if (dl)
                name = dl->name;
            else if (i == 0 && selfParam)
                name = newName("self");
            else if (an.countUsesFrom(0, i, false).count == 0)
                name = "_"; // never read (duplicates of `_` are legal)
            else
                name = newName("p" + std::to_string(i + 1));
            setVar(i, name, true);
            fn->params.push_back(name);
        }

        out = &fn->body;
        pushScope();
        liftRange(0, int(an.insns.size()), nullptr);
        flushAll();
        popScope();

        if (!escapeFlags.empty())
        {
            StmtP decl = mkStmt(StmtKind::Local);
            decl->names = escapeFlags;
            fn->body.insert(fn->body.begin(), decl);
        }

        return fn;
    }
};

FunctionP Lifter::liftProto(const Module& m, const Proto& p, const LiftOptions& options, std::vector<std::string> upvals, NameContext* names,
    const std::set<std::string>& inherited, bool selfParam)
{
    try
    {
        Lifter lifter(m, p, options, upvals, names, inherited);
        lifter.selfParam = selfParam;
        FunctionP fn = lifter.liftFunction();
        if (lifter.failedTargets.empty())
            return fn;

        // unstructured forward jumps: lift again, wrapping the statements they leave in `repeat ... until true`,
        // and keep that version when it has fewer fallbacks
        try
        {
            Lifter retry(m, p, options, std::move(upvals), names, inherited);
            retry.selfParam = selfParam;
            retry.wrapRegions = true;
            FunctionP wrapped = retry.liftFunction();
            if (retry.fallbacks < lifter.fallbacks)
                return wrapped;
        }
        catch (const std::exception&)
        {
        }
        return fn;
    }
    catch (const std::exception& e)
    {
        FunctionP fn = std::make_shared<FunctionBody>();
        fn->vararg = p.isvararg;
        for (int i = 0; i < p.numparams; ++i)
            fn->params.push_back("p" + std::to_string(i + 1));
        fn->body.push_back(mkComment(std::string("luaudec: failed to lift function ") + std::to_string(p.index) + ": " + e.what()));
        std::string dump;
        try
        {
            dump = disassembleProto(m, p);
        }
        catch (const std::exception& err)
        {
            dump = std::string("cannot disassemble: ") + err.what();
        }
        size_t pos = 0;
        while (pos < dump.size())
        {
            size_t next = dump.find('\n', pos);
            if (next == std::string::npos)
                next = dump.size();
            fn->body.push_back(mkComment(dump.substr(pos, next - pos)));
            pos = next + 1;
        }
        return fn;
    }
}

} // namespace

namespace
{

// Debug names come straight from the bytecode and are printed as identifiers, so anything an obfuscator
// (or a compiler optimization) can put there has to be made safe first:
// - a local whose name is not a valid identifier, or whose range or register is impossible, is dropped
//   (the local gets a generated name instead)
// - a local alive at the same time as another local of the same name in a different register would
//   shadow it in the output: it is renamed
// - a local whose range contains a read of a global of the same name would capture that read: renamed
// - upvalue names that are not identifiers are replaced
void sanitizeDebugInfo(Module& m)
{
    for (Proto& p : m.protos)
    {
        if (!isIdentifier(p.debugname))
            p.debugname.clear();
        for (size_t i = 0; i < p.upvalueNames.size(); ++i)
            if (!isIdentifier(p.upvalueNames[i]))
                p.upvalueNames[i] = "u" + std::to_string(i + 1);

        std::vector<DebugLocal> locals;
        for (const DebugLocal& l : p.locals)
            if (isIdentifier(l.name) && l.startpc <= l.endpc && l.endpc <= p.code.size() + 1 && l.reg < 255)
                locals.push_back(l);

        std::vector<std::pair<std::string, uint32_t>> globalReads; // globals this function reads, with the pc
        try
        {
            for (const Insn& in : decodeProto(p))
            {
                if ((in.op == LOP_GETGLOBAL || in.op == LOP_SETGLOBAL) && in.aux < p.constants.size() &&
                    p.constants[in.aux].kind == Constant::String)
                    globalReads.emplace_back(m.str(p.constants[in.aux].stringIndex), in.pc);
                else if (in.op == LOP_GETIMPORT && size_t(in.d) < p.constants.size() && p.constants[in.d].kind == Constant::Import)
                {
                    std::vector<std::string> path = decodeImportPath(m, p, p.constants[in.d].importId);
                    if (!path.empty())
                        globalReads.emplace_back(path[0], in.pc);
                }
            }
        }
        catch (const std::exception&)
        {
            // undecodable functions are reported when they are lifted
        }

        std::set<std::string> taken;
        for (const DebugLocal& l : locals)
            taken.insert(l.name);
        auto rename = [&](DebugLocal& l) {
            std::string base = l.name;
            for (int n = 2;; ++n)
            {
                std::string candidate = base + "_" + std::to_string(n);
                if (!taken.count(candidate))
                {
                    taken.insert(candidate);
                    l.name = candidate;
                    return;
                }
            }
        };

        // A local whose range ended can still have its value read later: an inlined function's local holds
        // the result the caller reads after the inlined body. A later local of the same name declared
        // before that read would capture it (`local n = ...; local n = ...; print(n, n)`).
        std::unique_ptr<Analysis> an;
        bool analysisFailed = false;
        auto readAfter = [&](const DebugLocal& o, const DebugLocal& l) {
            if (!an && !analysisFailed)
            {
                try
                {
                    an = std::make_unique<Analysis>(m, p);
                }
                catch (const std::exception&)
                {
                    analysisFailed = true;
                }
            }
            if (!an)
                return false;
            int start = insnIndexAtPc(an->insns, l.startpc);
            if (start < 0)
                return false;
            // the register must still hold o's value: nothing writes it between o's end and l's start
            for (int k = 0; k < start; ++k)
                if (an->insns[k].pc >= o.endpc && an->defsReg(k, o.reg))
                    return false;
            return an->liveAt(start, o.reg);
        };

        for (size_t i = 0; i < locals.size(); ++i)
        {
            DebugLocal& l = locals[i];
            bool clash = false;
            for (size_t j = 0; j < i && !clash; ++j)
            {
                const DebugLocal& o = locals[j];
                clash = o.name == l.name && o.reg != l.reg && o.startpc < l.endpc && l.startpc < o.endpc;
                if (!clash && o.name == l.name && o.reg != l.reg && o.endpc <= l.startpc)
                    clash = readAfter(o, l);
            }
            for (const auto& [name, pc] : globalReads)
                if (name == l.name && l.startpc <= pc && pc < l.endpc)
                    clash = true;
            if (clash)
                rename(l);
        }
        p.locals = std::move(locals);
    }
}

} // namespace

FunctionP liftModule(const Module& original, const LiftOptions& options)
{
    Module m = original;
    sanitizeDebugInfo(m);

    NameContext names;

    // never give a local the name of a global the module uses; it would shadow the global
    for (const Proto& p : m.protos)
    {
        std::vector<Insn> insns;
        try
        {
            insns = decodeProto(p);
        }
        catch (const std::exception&)
        {
            continue; // reported when the function itself is lifted
        }
        for (const Insn& in : insns)
        {
            if (in.op == LOP_GETGLOBAL || in.op == LOP_SETGLOBAL)
            {
                if (in.aux < p.constants.size() && p.constants[in.aux].kind == Constant::String)
                    names.reserved.insert(m.str(p.constants[in.aux].stringIndex));
            }
            else if (in.op == LOP_GETIMPORT)
            {
                if (size_t(in.d) < p.constants.size() && p.constants[in.d].kind == Constant::Import)
                {
                    std::vector<std::string> path;
                    try
                    {
                        path = decodeImportPath(m, p, p.constants[in.d].importId);
                    }
                    catch (const std::exception&)
                    {
                    }
                    if (!path.empty())
                        names.reserved.insert(path[0]);
                }
            }
            else if (in.op == LOP_NAMECALL)
            {
                if (in.aux < p.constants.size() && p.constants[in.aux].kind == Constant::String)
                    names.methods.insert(m.str(p.constants[in.aux].stringIndex));
            }
        }
    }

    std::vector<std::string> upvals;
    std::set<std::string> inherited;
    FunctionP main = Lifter::liftProto(m, m.protos[m.mainProto], options, upvals, &names, inherited);

    // descriptive names for variables that hold an identifiable value and are never assigned again
    std::map<std::string, std::string> renames;
    std::set<std::string> taken = names.taken;
    taken.insert(names.reserved.begin(), names.reserved.end());
    for (const auto& [generated, candidate] : names.candidates)
    {
        if (candidate.bad || candidate.hint.empty())
            continue;
        std::string wanted = "r_" + candidate.hint;
        std::string name = wanted;
        for (int n = 2; taken.count(name) && n < 100; ++n)
            name = wanted + "_" + std::to_string(n);
        if (taken.count(name))
            continue;
        taken.insert(name);
        renames[generated] = name;
    }
    if (!renames.empty())
        renameAll(*main, renames);

    unshadowGlobals(main);
    scopeLocals(main);
    return main;
}

std::string decompile(const Module& m, const LiftOptions& options)
{
    FunctionP main = liftModule(m, options);
    return emitChunk(*main);
}

} // namespace luaudec
