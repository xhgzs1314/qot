// QOT C 后端核心（lir_cgen.py 的逐条复刻）：槽引用 / 常量池 / 函数体 / 全部 op。
#include "qotc/cgen.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>   // std::function（POSIX libstdc++ 不间接包含）

#include "qotc/builtins.h"

namespace qotc {

namespace {

std::string vfmtQotc(const char* f, va_list ap) {
    char buf[4096];
    va_list copy;
    va_copy(copy, ap);
    const int n = std::vsnprintf(buf, sizeof(buf), f, copy);
    va_end(copy);
    if (n < 0) return std::string();
    if ((size_t)n < sizeof(buf)) return std::string(buf, (size_t)n);
    std::string big((size_t)n + 1, '\0');
    std::vsnprintf(&big[0], big.size(), f, ap);
    big.resize((size_t)n);
    return big;
}

std::string fmt(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    std::string r = vfmtQotc(f, ap);
    va_end(ap);
    return r;
}

bool envIsOne(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, "1") == 0;
}

std::string argCopyLine(bool safe, int pc, int k, const std::string& src) {
    return safe ? fmt("    a%d[%d] = %s;", pc, k, src.c_str())
                : fmt("    QOTRT_COPY_V16(a%d[%d], %s);", pc, k, src.c_str());
}

uint8_t constVType(const LirConstVal& cv) {
    switch (cv.kind) {
        case LirConstVal::Kind::Bool: return QVT_BOOL;
        case LirConstVal::Kind::Int: return cv.big ? QVT_NUM : QVT_INT;
        case LirConstVal::Kind::Float: return QVT_NUM;
        case LirConstVal::Kind::Str: return QVT_STR;
        case LirConstVal::Kind::None: return QVT_NONE;
        default: return QVT_OTHER;
    }
}

uint8_t guardVType(int pred) {
    // GUARD_TYPE.pred 是运行时 VT tag：2=BOOL 3=NUM 4=STR 5=ARR 6=DICT 11=INT。
    switch (pred) {
        case 2: return QVT_BOOL;
        case 3: return QVT_NUM;
        case 4: return QVT_STR;
        case 5: return QVT_ARR;
        case 6: return QVT_DICT;
        case 11: return QVT_INT;
        default: return QVT_OTHER;
    }
}

bool numLike(uint8_t t) { return t == QVT_NUM || t == QVT_INT; }

}  // namespace

std::string fmtQotc(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    std::string r = vfmtQotc(f, ap);
    va_end(ap);
    return r;
}

// ---------------------------------------------------------------- 基础工具

std::string cLiteralDouble(double v) {
    // 为什么不能直接 %.17g：整数值的 %.17g 不带小数点（2147483648.0 →
    // "2147483648"）。落在 (2^31, 2^32) 的整数字面量在 C 里不是 double，
    // MSVC 按经典规则解析为 unsigned long（mod_semantics_edge 的既有 AOT
    // 语义缺陷）。这里保证无小数点/无指数时补 ".0"。
    if (std::isnan(v)) return "(double)NAN";
    if (std::isinf(v)) return v > 0 ? "HUGE_VAL" : "(-HUGE_VAL)";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    std::string s(buf);
    if (s.find_first_of(".eE") == std::string::npos) s += ".0";
    return s;
}

namespace {

// UTF-8 下一个码点的字节数（非法字节按 1 处理，保证不会越界）。
size_t utf8SeqLen(const std::string& s, size_t at) {
    const unsigned char c = (unsigned char)s[at];
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return at + 1 < s.size() ? 2 : 1;
    if ((c & 0xF0) == 0xE0) return at + 2 < s.size() ? 3 : 1;
    if ((c & 0xF8) == 0xF0) return at + 3 < s.size() ? 4 : 1;
    return 1;
}

}  // namespace

std::string cSanitizeName(const std::string& name) {
    const std::string& src = name.empty() ? std::string("fn") : name;
    std::string s;
    size_t k = 0;
    while (k < src.size()) {
        const unsigned char c = (unsigned char)src[k];
        const bool asciiSafe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                               (c >= '0' && c <= '9') || c == '_';
        const size_t len = utf8SeqLen(src, k);
        if (asciiSafe && len == 1) {
            s.push_back((char)c);
            k += 1;
        } else {
            s.push_back('_');
            k += len;
        }
    }
    if (s.empty() || (s[0] >= '0' && s[0] <= '9')) s = "_" + s;
    return s;
}

uint64_t qotrtHash64(const std::string& data) {
    // 与 qot_aot_runtime.h 的 qotrt_hash 常量逐位相同（对齐要点见 qot_hash.py）。
    const uint64_t C1 = 0x9E3779B97F4A7C15ULL;
    const uint64_t C2 = 0xC2B2AE3D27D4EB4FULL;
    const uint64_t C3 = 0x165667B19E3779F9ULL;
    const uint64_t C4 = 0x27D4EB2F165667C5ULL;
    const size_t n = data.size();
    size_t i = 0;
    uint64_t h = C1 ^ (uint64_t)n;
    while (n - i >= 8) {
        uint64_t blk = 0;
        for (int k = 0; k < 8; k++) {
            blk |= (uint64_t)(unsigned char)data[i + (size_t)k] << (8 * k);
        }
        h ^= blk;
        h *= C2;
        h ^= h >> 29;
        i += 8;
    }
    if (i < n) {
        uint64_t tail = 0;
        for (size_t k = i; k < n; k++) {
            tail |= (uint64_t)(unsigned char)data[k] << (8 * (k - i));
        }
        h ^= tail;
        h *= C3;
        h ^= h >> 32;
    }
    h *= C4;
    h ^= h >> 32;
    return h ? h : 1;
}

uint64_t qotrtHash64Str(const std::string& s) { return qotrtHash64(s); }

std::string cHashLiteral(uint64_t v) {
    // 必须显式 64 位：%X 只吃 32 位（varargs 位宽不匹配会把高半截成垃圾）。
    return fmt("0x%016llXULL", (unsigned long long)v);
}

bool isUpvalSlot(int32_t s) {
    return s >= 0 && (((uint32_t)s) & LIR_UPVAL_BIT) != 0;
}

int upvalLevels(int32_t s) { return (int)((((uint32_t)s) >> 20) & 0x1FF); }

int upvalIdx(int32_t s) { return (int)(((uint32_t)s) & 0xFFFFF); }

// ---------------------------------------------------------------- Cgen 生命周期

Cgen::Cgen(const LirProgram* p, const std::map<std::string, LirFunction>* fastSnaps,
           const CgenOptions& opts)
    : prog(p), safeMode(opts.safe) {
    consts = p->const_pool;
    for (const auto& kv : p->funcs) {
        const LirFunction& f = kv.second;
        if (!f.name.empty()) fnByName[f.name] = &f;
    }
    unsafeIndex = envIsOne("QOT_UNSAFE_INDEX");
    doAppend = !envIsOne("QOT_NO_APPEND");
    doIdxFuse = !envIsOne("QOT_NO_IDXFUSE");
    doConstKey = !envIsOne("QOT_NO_CONSTKEY");
    numLegacyFlag = envIsOne("QOT_NUM_LEGACY"); // S3：整数产生开关（与 Python 同源）
    if (fastSnaps != nullptr && !envIsOne("QOT_NO_FCALL")) {
        fast = std::make_shared<FastPlanner>(p, fastSnaps);
    }
}

Cgen::~Cgen() = default;

// ---------------------------------------------------------------- 裸档槽类型不动点
//
// 保守单值格：所有写点必须给出同一个类型，否则降级 QVT_UNKNOWN。
// 这是「静态可证才裸跑」的判据：拿不到证明的运算继续走现状的运行时分派。
// 分支汇合用 meet（不同即 UNKNOWN）；GUARD_* 只在成功边窄化，失败边保留原状。
void Cgen::computeSlotTypes(const LirFunction& f) {
    auto cached = typeCache.find(&f);
    if (cached != typeCache.end()) {
        curTypes = &cached->second;
        return;
    }
    const int n = (int)f.instrs.size();
    const int nv = std::max(f.n_slots_v, f.n_bind_slots);
    std::vector<std::vector<uint8_t>> st((size_t)n + 1,
                                         std::vector<uint8_t>((size_t)nv, QVT_UNKNOWN));
    std::deque<int> work;
    std::vector<char> queued((size_t)n + 1, 0);
    std::vector<char> visited((size_t)n + 1, 0);
    work.push_back(0);
    queued[0] = 1;
    visited[0] = 1;

    const auto local = [nv](int32_t s) {
        return s >= 0 && s < nv &&
               (((uint32_t)s & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) == 0);
    };
    const auto get = [&](const std::vector<uint8_t>& a, int32_t s) -> uint8_t {
        return local(s) ? a[(size_t)s] : QVT_UNKNOWN;
    };
    const auto put = [&](std::vector<uint8_t>& a, int32_t s, uint8_t t) {
        if (local(s)) a[(size_t)s] = t;
    };
    const auto merge = [&](int target, const std::vector<uint8_t>& src) -> bool {
        if (target < 0 || target > n) return false;
        std::vector<uint8_t>& dst = st[(size_t)target];
        if (!visited[(size_t)target]) {
            visited[(size_t)target] = 1;
            dst = src;
            return true;
        }
        bool changed = false;
        for (int s = 0; s < nv; s++) {
            const uint8_t old = dst[(size_t)s];
            const uint8_t want = old == src[(size_t)s] ? old : QVT_UNKNOWN;
            if (want != old) {
                dst[(size_t)s] = want;
                changed = true;
            }
        }
        return changed;
    };
    const auto push = [&](int pc) {
        if (pc >= 0 && pc <= n && !queued[(size_t)pc]) {
            queued[(size_t)pc] = 1;
            work.push_back(pc);
        }
    };
    const auto mergeAt = [&](int target, const std::vector<uint8_t>& src) -> bool {
        return merge(target, src);
    };

    while (!work.empty()) {
        const int pc = work.front();
        work.pop_front();
        queued[(size_t)pc] = 0;
        if (pc >= n) continue;
        const LirInstr& in = f.instrs[(size_t)pc];
        const std::vector<uint8_t>& before = st[(size_t)pc];
        std::vector<uint8_t> after = before;
        const uint8_t ta = get(before, in.a), tb = get(before, in.b);
        switch (in.op) {
            case LIR_CONST_VAL: {
                const uint8_t t = in.a >= 0 && in.a < (int)consts.size()
                                      ? constVType(consts[(size_t)in.a])
                                      : QVT_UNKNOWN;
                put(after, in.dst, t);
                break;
            }
            case LIR_MOV_V:
                put(after, in.dst, ta);
                break;
            case LIR_STORE_F64:
                put(after, in.dst, QVT_NUM);
                break;
            case LIR_CMP_F:
                put(after, in.dst, QVT_BOOL);
                break;
            case LIR_MAKE_ARRAY:
                put(after, in.dst, QVT_ARR);
                break;
            case LIR_MAKE_DICT:
                put(after, in.dst, QVT_DICT);
                break;
            case LIR_ARITH_GEN: {
                uint8_t t = QVT_UNKNOWN;
                if (in.pred >= 7 && in.pred <= 14) {
                    t = QVT_BOOL;
                } else if (in.pred >= 1 && in.pred <= 3) {
                    if (ta == QVT_INT && tb == QVT_INT) t = QVT_INT;
                    else if (ta == QVT_STR || tb == QVT_STR) t = QVT_STR;
                    else if (numLike(ta) && numLike(tb)) t = QVT_NUM;
                } else if (in.pred >= 4 && in.pred <= 6) {
                    if (numLike(ta) && numLike(tb)) t = QVT_NUM;
                }
                put(after, in.dst, t);
                break;
            }
            case LIR_UNARY_GEN: {
                uint8_t t = QVT_UNKNOWN;
                if (in.pred == 1) t = ta == QVT_INT ? QVT_INT : (ta == QVT_NUM ? QVT_NUM : QVT_UNKNOWN);
                else if (in.pred == 2) t = QVT_BOOL;
                put(after, in.dst, t);
                break;
            }
            case LIR_GUARD_TYPE:
                for (int32_t s : in.args) put(after, s, guardVType(in.pred));
                break;
            case LIR_GUARD_NUM:
                for (int32_t s : in.args) put(after, s, QVT_NUM);
                break;
            case LIR_CALL_BUILTIN: {
                uint8_t t = QVT_UNKNOWN;
                if (in.name_idx >= 0 && in.name_idx < (int)f.name_table.size()) {
                    const std::string& nm = f.name_table[(size_t)in.name_idx];
                    // 只登记「任何输入都产出该 tag」的纯内建；返回 any / 可失败
                    // 的内建一律保持 UNKNOWN，避免把 null 当裸值读。
                    static const char* const kIntBuiltins[] = {
                        "bit_and", "bit_or", "bit_xor", "bit_not", "bit_shl", "bit_shr",
                        "glen", "arr_len", "str_len"};
                    static const char* const kStrBuiltins[] = {"int_to_str"};
                    for (const char* b : kIntBuiltins) {
                        if (nm == b) { t = QVT_INT; break; }
                    }
                    if (t == QVT_UNKNOWN) {
                        for (const char* b : kStrBuiltins) {
                            if (nm == b) { t = QVT_STR; break; }
                        }
                    }
                }
                put(after, in.dst, t);
                break;
            }
            case LIR_INDEX_GET:
            case LIR_CALL_USER:
            case LIR_CALL_MODULE:
            case LIR_CALL_DYNAMIC:
            case LIR_CALL_OMETHOD:
            case LIR_FIELD_GET:
                put(after, in.dst, QVT_UNKNOWN);
                break;
            default:
                break;
        }
        if (in.op == LIR_JMP || in.op == LIR_STOP || in.op == LIR_THROW ||
            in.op == LIR_THROWVAL) {
            if (in.op == LIR_JMP && mergeAt(in.target, after)) push(in.target);
            continue;
        }
        const bool isGuard = in.op == LIR_GUARD_NUM || in.op == LIR_GUARD_TYPE;
        if (isGuard && mergeAt(in.target, before)) push(in.target);
        if (mergeAt(pc + 1, after)) push(pc + 1);
        if (!isGuard && (in.op == LIR_BR_IF_NOT || in.op == LIR_BR_IF ||
                         in.op == LIR_BR_F)) {
            if (mergeAt(in.target, after)) push(in.target);
        }
    }
    auto inserted = typeCache.emplace(&f, std::move(st));
    curTypes = &inserted.first->second;
}

uint8_t Cgen::slotTypeAt(int32_t slot, int pc) const {
    if (curTypes == nullptr || pc < 0 || pc >= (int)curTypes->size()) return QVT_UNKNOWN;
    if (slot < 0 || slot >= (int)(*curTypes)[(size_t)pc].size()) return QVT_UNKNOWN;
    if (((uint32_t)slot & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) != 0) return QVT_UNKNOWN;
    return (*curTypes)[(size_t)pc][(size_t)slot];
}

// ---------------------------------------------------------------- 槽引用

std::string Cgen::vref(int32_t slot) const {
    if (slot >= 0 && (((uint32_t)slot) & LIR_GLOBAL_BIT)) {
        return fmt("g[%d]", (int)(slot & ~(int32_t)LIR_GLOBAL_BIT));
    }
    if (isUpvalSlot(slot)) {
        const int lv = upvalLevels(slot);
        const int ix = upvalIdx(slot);
        // PROMAX-U1：寻址走内联快路径（env_up2/env_at2）。
        std::string envExpr = curEnv0.empty() ? std::string("0") : curEnv0;
        if (lv > 0) envExpr = fmt("qotrt_env_up2(%s, %d)", envExpr.c_str(), lv);
        return fmt("(*qotrt_env_at2(%s, %d))", envExpr.c_str(), ix);
    }
    return fmt("s%d", (int)slot);
}

std::string Cgen::vrefAddrOfUpval(int32_t slot) const {
    const int lv = upvalLevels(slot);
    const int ix = upvalIdx(slot);
    std::string envExpr = curEnv0.empty() ? std::string("0") : curEnv0;
    if (lv > 0) envExpr = fmt("qotrt_env_up2(%s, %d)", envExpr.c_str(), lv);
    return fmt("qotrt_env_at2(%s, %d)", envExpr.c_str(), ix);
}

std::string Cgen::va(int32_t slot) const {
    if (slot >= 0 && (((uint32_t)slot) & LIR_GLOBAL_BIT)) {
        return fmt("(V16*)&g[%d]", (int)(slot & ~(int32_t)LIR_GLOBAL_BIT));
    }
    if (isUpvalSlot(slot)) return "(V16*)" + vrefAddrOfUpval(slot);
    return fmt("(V16*)&s%d", (int)slot);
}

// ---------------------------------------------------------------- 常量池

void Cgen::emitConsts() {
    emit("static void qotrt_init_consts(void) {");
    emit(fmt("  qotrt_nconsts = %d;", (int)consts.size()));
    emit(fmt("  qotrt_consts = (V16*)qotrt_xalloc(sizeof(V16) * %d);",
             std::max(1, (int)consts.size())));
    for (int idx = 0; idx < (int)consts.size(); idx++) {
        const LirConstVal& v = consts[(size_t)idx];
        switch (v.kind) {
            case LirConstVal::Kind::Bool:
                emit(fmt("  qotrt_consts[%d] = qotrt_bool(%s);", idx,
                         v.b ? "true" : "false"));
                break;
            case LirConstVal::Kind::Int:
            case LirConstVal::Kind::Float: {
                if (v.kind == LirConstVal::Kind::Int && !v.big && !numLegacy()) {
                    // 【S3】整数字面量 → VT_INT（i64 精确）；big（越 i64）落 double。
                    emit(fmt("  qotrt_consts[%d] = qotrt_int(%lldLL);", idx,
                             (long long)v.i));
                    break;
                }
                double d = v.f;
                if (v.kind == LirConstVal::Kind::Int) {
                    d = v.big ? std::strtod(v.bigText.c_str(), nullptr) : (double)v.i;
                }
                emit(fmt("  qotrt_consts[%d] = qotrt_num(%s);", idx,
                         cLiteralDouble(d).c_str()));
                break;
            }
            case LirConstVal::Kind::Str: {
                // 转义顺序与 Python 逐位一致：\\ 先，再 " \n \r \t。
                std::string esc;
                esc.reserve(v.s.size() + 8);
                for (char ch : v.s) {
                    switch (ch) {
                        case '\\': esc += "\\\\"; break;
                        case '"': esc += "\\\""; break;
                        case '\n': esc += "\\n"; break;
                        case '\r': esc += "\\r"; break;
                        case '\t': esc += "\\t"; break;
                        default: esc.push_back(ch);
                    }
                }
                emit(fmt("  qotrt_consts[%d] = qotrt_str_shared(\"%s\", %d, 0);", idx,
                         esc.c_str(), (int)v.s.size()));
                break;
            }
            default:
                // VMCode（函数值）/None/Bytes → null 占位
                emit(fmt("  qotrt_consts[%d] = qotrt_null_v();", idx));
        }
    }
    emit("}");
}

// ---------------------------------------------------------------- 槽集合

void Cgen::slotsOf(const LirInstr& i, std::vector<int32_t>* out) const {
    if (i.op == LIR_GUARD_NUM || i.op == LIR_GUARD_TYPE) {
        out->insert(out->end(), i.args.begin(), i.args.end());
    }
    switch (i.op) {
        case LIR_LOAD_F64:
        case LIR_STORE_F64:
        case LIR_MOV_V:
        case LIR_MOV_F:
        case LIR_BR_IF_NOT:
        case LIR_BR_IF:
        case LIR_BR_F:
        case LIR_RET_V:
        case LIR_RET_F:
        case LIR_UNARY_GEN:
        case LIR_NEG_F:
        case LIR_INDEX_GET:
        case LIR_CALL_DYNAMIC:
        case LIR_THROW:
        case LIR_THROWVAL:
        case LIR_ENV_NEW:
        case LIR_MAKE_CLOSURE:
        case LIR_FIELD_GET:
            out->push_back(i.dst);
            out->push_back(i.a);
            break;
        default:
            break;
    }
    if (i.op == LIR_ARITH_GEN) {
        out->push_back(i.dst);
        out->push_back(i.a);
        out->push_back(i.b);
    }
    if (i.op >= LIR_ADD_F && i.op <= LIR_CMP_F) {
        if (i.op == LIR_CMP_F) {
            out->push_back(i.dst);
        } else {
            out->push_back(i.dst);
            out->push_back(i.a);
            out->push_back(i.b);
        }
    }
    if (i.op == LIR_INDEX_SET || i.op == LIR_FIELD_SET) {
        out->push_back(i.a);
        out->push_back(i.b);
        out->push_back(i.c);
    }
    switch (i.op) {
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN:
        case LIR_CALL_MODULE:
        case LIR_CALL_DYNAMIC:
        case LIR_MAKE_ARRAY:
        case LIR_MAKE_DICT:
        case LIR_CALL_OMETHOD:
            out->insert(out->end(), i.args.begin(), i.args.end());
            break;
        default:
            break;
    }
}

int Cgen::globalUpperBound() {
    int g = 0;
    std::vector<int32_t> slots;
    for (const LirFunction* f : prog->allFuncs()) {
        for (const LirInstr& i : f->instrs) {
            slots.clear();
            slotsOf(i, &slots);
            for (int32_t s : slots) {
                if (s >= 0 && (((uint32_t)s) & LIR_GLOBAL_BIT)) {
                    g = std::max(g, (int)(s & ~(int32_t)LIR_GLOBAL_BIT) + 1);
                }
            }
        }
    }
    return g;
}

// ---------------------------------------------------------------- 闭包规划

bool Cgen::fnHasEnv(const LirFunction& f) {
    auto it = hasEnvCache.find(&f);
    if (it != hasEnvCache.end()) return it->second;
    bool has = false;
    for (const LirInstr& i : f.instrs) {
        if (i.op == LIR_ENV_NEW) {
            has = true;
            break;
        }
    }
    if (!has && !f.cap_names.empty()) has = true;
    if (!has && f.clo_form) has = true;
    if (!has && cloIndex.count(f.name) != 0) has = true;
    hasEnvCache[&f] = has;
    return has;
}

std::string Cgen::symbol(const LirFunction& f) const {
    return "qot_u_" + cSanitizeName(f.name);
}

std::string Cgen::symbolByName(const std::string& name) const {
    return "qot_u_" + cSanitizeName(name);
}

std::string Cgen::typedSymbol(const LirFunction& f) const {
    return "qot_t_" + cSanitizeName(f.name);
}

namespace {
bool isMainFunctionName(const std::string& n) { return n.empty() || n == "main"; }

NativeType nativeTypeOfLocal(const LirFunction& f, int32_t s) {
    if (s < 0 || ((uint32_t)s & LIR_GLOBAL_BIT)) return NativeType::None;
    if ((size_t)s >= f.nativeSlotTypes.size()) return NativeType::None;
    return f.nativeSlotTypes[(size_t)s];
}
}  // namespace

bool Cgen::isTypedCallable(const LirFunction& f) {
    if (safeMode) return false;
    if (isMainFunctionName(f.name)) return false;
    // 返回边界需有确定的 V16 构造器；指针/字符串/容器暂留动态 ABI。
    if (!(isNativeInteger(f.nativeReturn) || isNativeFloat(f.nativeReturn) ||
          f.nativeReturn == NativeType::Bool)) return false;
    if (f.nativeParamTypes.empty()) return false;
    if (fnHasEnv(f)) return false;
    for (NativeType t : f.nativeParamTypes) {
        if (!isNativeStatic(t)) return false;
    }
    const int nslots = std::max(f.n_slots_v, f.n_bind_slots);
    if ((int)f.nativeParamTypes.size() > nslots) return false;
    for (int k = 0; k < (int)f.nativeParamTypes.size(); k++) {
        if (nativeTypeOfLocal(f, k) != f.nativeParamTypes[(size_t)k]) return false;
    }
    // 所有 RET_V 必须落在与返回类型一致的 typed 槽上；否则保留动态 ABI。
    for (const LirInstr& in : f.instrs) {
        if (in.op != LIR_RET_V) continue;
        NativeType t = nativeTypeOfLocal(f, in.a);
        if (t != f.nativeReturn) return false;
    }
    return true;
}

void Cgen::collectCalls() {
    // Python 的同名方法只填 self.call_graph（全仓无读取点）——不移植，见
    // qotc/docs/deviations.md。
}

void Cgen::planClosures() {
    std::set<std::string> names;
    for (const LirFunction* f : prog->allFuncs()) {
        if (fnHasEnv(*f)) names.insert(f->name);
        const std::vector<std::string>& nt = f->name_table;
        for (const LirInstr& i : f->instrs) {
            if (i.op == LIR_MAKE_CLOSURE && 0 <= i.func_idx && i.func_idx < (int)nt.size()) {
                names.insert(nt[(size_t)i.func_idx]);
            }
        }
    }
    cloIndex.clear();
    int k = 0;
    for (const std::string& nm : names) {
        if (nm.empty()) continue;
        cloIndex[nm] = k++;
    }
    // 缓存清零：plan 期间的 fnHasEnv 判定发生在 cloIndex 就位之前，
    // 「表成员⇒5参」的结论必须重新计算。
    hasEnvCache.clear();
}

// ---------------------------------------------------------------- 函数发射

void Cgen::emitFunc(const LirFunction& f, const std::string& sym, bool isMain) {
    if (!isMain && isTypedCallable(f)) {
        emitTypedCore(f, typedSymbol(f));
        emitTypedAdapter(f, sym);
        return;
    }
    const std::vector<std::string>& nt = f.name_table;
    curNativeSlots = f.nativeSlotTypes.empty() ? nullptr : &f.nativeSlotTypes;
    curNativeGlobals = (prog && !prog->globalNativeTypes.empty())
                           ? &prog->globalNativeTypes : nullptr;
    curNativeReturn = f.nativeReturn;
    const bool hasEnv = fnHasEnv(f);
    bool hasTry = false;
    for (const LirInstr& i : f.instrs) {
        if (i.op == LIR_TRY_PUSH) {
            hasTry = true;
            break;
        }
    }
    curEnv0 = hasEnv ? std::string("env0") : std::string();
    curVolatile = hasTry;
    tryStack.clear();
    // S-03：用户函数携带深度参数（递归护栏）；main 由 qot_main 固定签名。
    // F1：含环境函数统一 5 参（末位 = 词法父激活环境；顶层调用点传 0）。
    if (isMain) {
        emit(fmt("static void %s(V16 *ret, V16 *args, int argc) {", sym.c_str()));
    } else if (hasEnv) {
        emit(fmt("%s void %s(V16 *ret, V16 *args, int argc, int depth, QEnv *envp) {",
                 linkage.c_str(), sym.c_str()));
        emit("  if (depth > qotrt_max_depth) qotrt_fail_depth(depth);");
    } else {
        emit(fmt("%s void %s(V16 *ret, V16 *args, int argc, int depth) {",
                 linkage.c_str(), sym.c_str()));
        emit("  if (depth > qotrt_max_depth) qotrt_fail_depth(depth);");
    }
    // 局部槽声明（v 槽 0..n_slots_v-1 不含 GLOBAL_BIT 的部分）
    // 防御：形参槽 [0, n_bind_slots) 属同一编号空间，必须一并声明。
    // F2：含 try 的函数槽声明 volatile —— setjmp/longjmp 契约。
    const char* vol = hasTry ? "volatile " : "";
    const int nv = std::max(f.n_slots_v, f.n_bind_slots);
    // 裸档：VT_NONE == 0，值初始化等价于 qotrt_none_v()；同时按实际引用
    // 槽声明（SSA 合并后大量编号空洞），消除无人读写的槽声明与初始化。
    std::vector<char> used((size_t)nv, 0);
    if (!safeMode) {
        for (const LirInstr& ins : f.instrs) {
            std::vector<int32_t> slots = {ins.dst, ins.a, ins.b, ins.c};
            slots.insert(slots.end(), ins.args.begin(), ins.args.end());
            for (int32_t s : slots) {
                if (s >= 0 && s < nv &&
                    (((uint32_t)s & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) == 0)) {
                    used[(size_t)s] = 1;
                }
            }
        }
        for (int k = 0; k < f.n_bind_slots && k < nv; k++) used[(size_t)k] = 1;
    }
    for (int s = 0; s < nv; s++) {
        if (!safeMode && !used[(size_t)s]) continue;
        emit(safeMode ? fmt("  %sV16 s%d = qotrt_none_v();", vol, s)
                      : fmt("  %sV16 s%d = {};", vol, s));
    }
    for (int s = 0; s < f.n_slots_f; s++) emit(fmt("  %sdouble f%d = 0.0;", vol, s));
    // 【可鉴符】静态原生域局部量：直接落 C++ 局部量，不经 V16。
    if (curNativeSlots) {
        for (size_t s = 0; s < curNativeSlots->size(); s++) {
            NativeType t = (*curNativeSlots)[s];
            if (t == NativeType::None || t == NativeType::Any) continue;
            emit(fmt("  %s %s = %s;", nativeTypeCppName(t), nativeSlotName((int)s).c_str(),
                     nativeSlotInit(t).c_str()));
        }
    }
    if (hasEnv) {
        emit("  QEnv *env0 = (QEnv *)0;");
    }
    if (hasTry) {
        emit("  void *qot_ldbase = (void *)qotrt_landings;");
    }
    // PROMAX-T1：超时阈值快照（循环回边检查从「全局 load + cmp」缩为
    // 「const 局部 cmp」——语义不变：tick_limit 初始化后无写点）。
    emit("  const long long qot_tk_lim = qotrt_tick_limit;");
    // 【S3.5】静态常量槽序言初始化（与 lir_cgen.emit_func 同源）：
    // 全函数唯一 def 且为 CONST_VAL 的槽在此落地一次，指令位的 CONST_VAL 不再
    // 发射 —— 循环体内的常量槽从「每轮 qotrt_int() + 2 次存储 + 取址逃逸」变成
    // 「序言一次」（微基准 tagged i64 1.66 → 1.16 ns/iter）。
    curPureConsts = pureConstSlots(f);
    for (const auto& kv : curPureConsts) {
        emit(constInitLine(kv.first, kv.second));
    }
    if (!isMain) {
        const int nb = f.n_bind_slots;
        emit(fmt("  int nbind = argc < %d ? argc : %d;", nb, nb));
        for (int k = 0; k < nb; k++) {
            emit(fmt("  if (nbind > %d) { s%d = args[%d]; }", k, k, k));
        }
        // 【可鉴符】typed 形参：从 V16 边界拆箱一次到原生局部量。
        if (curNativeSlots) {
            for (int k = 0; k < nb && k < (int)curNativeSlots->size(); k++) {
                NativeType t = (*curNativeSlots)[(size_t)k];
                if (!isNativeStatic(t)) continue;
                const char* field = isNativeInteger(t) ? "u.i"
                                    : isNativeFloat(t) ? "u.d"
                                    : (t == NativeType::Bool) ? "u.i" : "u.p";
                emit(fmt("  if (nbind > %d) { %s = (%s)args[%d].%s; }", k,
                         nativeSlotName(k).c_str(), nativeTypeCppName(t), k, field));
            }
        }
    }
    std::vector<std::string> body;
    emitBody(f, &body, nt, isMain, isMain ? nullptr : "depth");
    for (const std::string& s : body) emit(s);
    if (isMain) emit(safeMode ? "  *ret = qotrt_null_v();" : "  QOTRT_SET_NULL(*ret);");
    emit("}");
    curNativeSlots = nullptr;
    curNativeGlobals = nullptr;
    curNativeReturn = NativeType::None;
    curEnv0.clear();
    curVolatile = false;
    tryStack.clear();
}

void Cgen::emitFuncDecls(const LirFunction& f) {
    const std::string savedLinkage = linkage;
    linkage = "static";
    if (!isMainFunctionName(f.name) && isTypedCallable(f)) {
        std::string sig = fmt("%s %s(", nativeTypeCppName(f.nativeReturn),
                              typedSymbol(f).c_str());
        for (size_t k = 0; k < f.nativeParamTypes.size(); k++) {
            if (k) sig += ", ";
            sig += fmt("%s n%d", nativeTypeCppName(f.nativeParamTypes[k]), (int)k);
        }
        if (!f.nativeParamTypes.empty()) sig += ", ";
        sig += "int qot_depth);";
        emit(sig);
    }
    if (fnHasEnv(f)) {
        emit(fmt("%s void %s(V16 *ret, V16 *args, int argc, int depth, QEnv *envp);",
                 linkage.c_str(), symbol(f).c_str()));
    } else {
        emit(fmt("%s void %s(V16 *ret, V16 *args, int argc, int depth);",
                 linkage.c_str(), symbol(f).c_str()));
    }
    linkage = savedLinkage;
}

void Cgen::emitTypedCore(const LirFunction& f, const std::string& sym) {
    const std::vector<std::string>& nt = f.name_table;
    curNativeSlots = f.nativeSlotTypes.empty() ? nullptr : &f.nativeSlotTypes;
    curNativeGlobals = (prog && !prog->globalNativeTypes.empty())
                           ? &prog->globalNativeTypes : nullptr;
    curNativeReturn = f.nativeReturn;
    curStaticReturn = true;
    curEnv0.clear();
    curVolatile = false;
    tryStack.clear();
    const int np = (int)f.nativeParamTypes.size();
    std::string sig = fmt("%s %s(", nativeTypeCppName(f.nativeReturn), sym.c_str());
    for (int k = 0; k < np; k++) {
        if (k) sig += ", ";
        sig += fmt("%s n%d", nativeTypeCppName(f.nativeParamTypes[(size_t)k]), k);
    }
    if (np) sig += ", ";
    sig += "int qot_depth) {";
    emit(sig);
    emit("  if (qot_depth > qotrt_max_depth) qotrt_fail_depth(qot_depth);");
    // V16 影子槽只保留仍被动态边界（builtin 调用 / 输出 / 容器）引用的槽。
    const int nv = std::max(f.n_slots_v, f.n_bind_slots);
    std::vector<char> used((size_t)nv, 0);
    for (const LirInstr& ins : f.instrs) {
        std::vector<int32_t> slots = {ins.dst, ins.a, ins.b, ins.c};
        slots.insert(slots.end(), ins.args.begin(), ins.args.end());
        for (int32_t s : slots) {
            if (s >= 0 && s < nv &&
                (((uint32_t)s & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) == 0)) {
                used[(size_t)s] = 1;
            }
        }
    }
    for (int s = 0; s < nv; s++) {
        if (used[(size_t)s]) emit(fmt("  V16 s%d = {};", s));
    }
    for (int s = 0; s < f.n_slots_f; s++) emit(fmt("  double f%d = 0.0;", s));
    if (curNativeSlots) {
        for (size_t s = (size_t)np; s < curNativeSlots->size(); s++) {
            NativeType t = (*curNativeSlots)[s];
            if (t == NativeType::None || t == NativeType::Any) continue;
            emit(fmt("  %s %s = %s;", nativeTypeCppName(t),
                     nativeSlotName((int)s).c_str(), nativeSlotInit(t).c_str()));
        }
        // 形参既已是原生参数，这里只补 V16 影子，供动态边界读取。
        for (int k = 0; k < np && k < (int)curNativeSlots->size(); k++) {
            const std::string shadow = nativeShadowStore(k);
            if (!shadow.empty()) emit(shadow);
        }
    }
    emit("  const long long qot_tk_lim = qotrt_tick_limit;");
    curPureConsts = pureConstSlots(f);
    for (const auto& kv : curPureConsts) emit(constInitLine(kv.first, kv.second));
    std::vector<std::string> body;
    emitBody(f, &body, nt, false, "qot_depth");
    for (const std::string& s : body) emit(s);
    // 防御：静态核心不应带着 sret 返回；qualification 已保证所有 RET_V 命中。
    emit("}");
    curNativeSlots = nullptr;
    curNativeGlobals = nullptr;
    curNativeReturn = NativeType::None;
    curStaticReturn = false;
}

void Cgen::emitTypedAdapter(const LirFunction& f, const std::string& sym) {
    const int np = (int)f.nativeParamTypes.size();
    emit(fmt("%s void %s(V16 *ret, V16 *args, int argc, int depth) {",
             linkage.c_str(), sym.c_str()));
    emit("  if (depth > qotrt_max_depth) qotrt_fail_depth(depth);");
    emit(fmt("  int nbind = argc < %d ? argc : %d;", np, np));
    std::string callArgs;
    for (int k = 0; k < np; k++) {
        const NativeType t = f.nativeParamTypes[(size_t)k];
        const char* field = isNativeInteger(t) ? "u.i"
                            : isNativeFloat(t) ? "u.d"
                            : (t == NativeType::Bool) ? "u.i" : "u.p";
        emit(fmt("  %s p%d = %s;", nativeTypeCppName(t), k,
                 nativeSlotInit(t).c_str()));
        emit(fmt("  if (nbind > %d) p%d = (%s)args[%d].%s;", k, k,
                 nativeTypeCppName(t), k, field));
        if (k) callArgs += ", ";
        callArgs += fmt("p%d", k);
    }
    if (np) callArgs += ", ";
    callArgs += "depth";
    const char* ctor = isNativeInteger(f.nativeReturn) ? "qotrt_int"
                      : isNativeFloat(f.nativeReturn) ? "qotrt_num"
                      : (f.nativeReturn == NativeType::Bool) ? "qotrt_bool" : nullptr;
    emit(fmt("  *ret = %s(%s(%s));", ctor, typedSymbol(f).c_str(), callArgs.c_str()));
    emit("}");
}

void Cgen::emitBackedgeTick(const LirInstr& i, int pc, std::vector<std::string>* out) {
    // S-03：回边（目标 ≤ 当前 pc）注入 tick 检查；N-02 先判 tick_limit >= 0。
    if (i.target <= pc) {
        out->push_back("  if (qot_tk_lim >= 0) { ++qotrt_ticks;");
        out->push_back("    if (qotrt_ticks > qot_tk_lim) "
                       "qotrt_fail_timeout(qot_tk_lim / 200000LL); }");
    }
}

void Cgen::emitTryUnwind(const LirInstr& i, int pc, std::vector<std::string>* out) {
    // 跳转/返回跨越 try 边界时，摘除途中全部着陆点（F2 正确性关键）。
    // 摘除层数 = min(线性深度差, 运行期深度差)：
    //   * 线性深度差是既有口径（逐步累加 TRY_PUSH/TRY_POP）；
    //   * 【F-EXDEPTH】块布局会把只经 JMP 到达的「冷块」（分支里的 throw 尾）
    //     排到 TRY_POP 之后 —— 从那类位置「跳回」被 catch 接住的代码时，线性
    //     模型会多摘一层，异常就逃出了本该接住它的 catch。取运行期深度差可以
    //     挡住这种过度摘除；取 min 保证**绝不比旧口径多摘**（既有语料产物不变）。
    if (curDepths.empty() || curDepthsLin.empty() || tryStack.empty()) return;
    const int n = (int)curDepths.size();
    const int nl = (int)curDepthsLin.size();
    const int idxSrc = pc >= 0 ? pc : 0;
    const int idxTgt = i.target >= 0 ? i.target : 0;
    const int curLin = idxSrc < nl ? curDepthsLin[(size_t)idxSrc] : 0;
    const int tgtLin = idxTgt < nl ? curDepthsLin[(size_t)idxTgt] : 0;
    const int curRt = idxSrc < n ? curDepths[(size_t)idxSrc] : 0;
    const int tgtRt = idxTgt < n ? curDepths[(size_t)idxTgt] : 0;
    int pops = curLin - tgtLin;
    if (pops < 0) pops = 0;
    const int popsRt = curRt > tgtRt ? curRt - tgtRt : 0;
    if (popsRt < pops) pops = popsRt;
    const int avail = (int)tryStack.size();
    if (pops > avail) pops = avail;
    for (int k = 0; k < pops; k++) {
        const int idx = avail - 1 - k;
        out->push_back(fmt("    qotrt_landings = %s.prev;", tryStack[(size_t)idx].c_str()));
    }
}

// 该指令的 dst 是否指向 v 槽（V16）。浮点族指令的 dst 是 f 槽号，与 v 槽号
// 共享同一个整数空间 —— 混用会把镜像同步写到无关的原生变量上。
static bool dstIsVSlot(uint8_t op) {
    switch (op) {
        case LIR_CONST_F64:
        case LIR_MOV_F:
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F:
        case LIR_NEG_F:
        case LIR_LOAD_F64:
        case LIR_RET_F:
            return false;
        default:
            return true;
    }
}

void Cgen::emitBody(const LirFunction& f, std::vector<std::string>* out,
                    const std::vector<std::string>& nt, bool isMain,
                    const char* depthParam) {
    // E3：常量键折叠需要「槽 → 常量池」的函数内信息（发射顺序严格 per-function）。
    curF = &f;
    if (safeMode) curTypes = nullptr;
    else computeSlotTypes(f);
    const int n = (int)f.instrs.size();
    // F2 + 【F-EXDEPTH】：两条深度表 —— 线性（旧口径，TRY_PUSH/PO P顺序累加）
    // 与运行期（landing 视为已摘帧）。emitTryUnwind 取两者差值的 min。
    curDepths = f.runtimeDepths();
    if ((int)curDepths.size() < n + 1) curDepths.resize((size_t)n + 1, 0);
    curDepthsLin.assign((size_t)n + 1, 0);
    {
        int d = 0;
        for (int p = 0; p <= n; p++) {
            curDepthsLin[(size_t)p] = d;
            if (p < n) {
                if (f.instrs[(size_t)p].op == LIR_TRY_PUSH) {
                    d += 1;
                } else if (f.instrs[(size_t)p].op == LIR_TRY_POP && d > 0) {
                    d -= 1;
                }
            }
        }
    }
    // 【可鉴符】V16 镜像同步：通用（动态）发射路径只写 V16 槽。若同一槽还挂着
    // 原生局部量（nK），后续原生读会读到旧值 —— `i64 n = to_i64(x); i64 m = n + n;`
    // 曾整条读成 0（镜像从未被更新）。这里在「本次发射没有写过 nK」时补一行。
    const auto syncNativeMirror = [&](int32_t dst, std::vector<std::string>* lines,
                                      size_t from) {
        if (dst < 0 || !isNativeSlot(dst)) return;
        const std::string name = nativeSlotName(dst);
        for (size_t k = from; k < lines->size(); k++) {
            const std::string& L = (*lines)[k];
            for (size_t p = L.find(name); p != std::string::npos;
                 p = L.find(name, p + 1)) {
                const size_t q = p + name.size();
                if (q >= L.size() ||
                    !(std::isalnum((unsigned char)L[q]) || L[q] == '_')) {
                    return;   // 发射端已经写过这个原生量
                }
            }
        }
        const std::string line = nativeMirrorFromV16(dst);
        if (!line.empty()) lines->push_back(line);
    };
    int pc = 0;
    while (pc < n) {
        curPc = pc;
        const LirInstr& i = f.instrs[(size_t)pc];
        const size_t mark0 = out->size();
        if (pc == 0 || isJumpTarget(f, pc)) out->push_back(fmt("L%d:;", pc));
        // 融合优先：裸比较+分支 → 未组化比较+分支 → F64 组 → 下标+算术 →
        // 独占追加 → 通用组。裸档下融合层的快/慢双体与逐指令静态单态化重复，
        // 且会让 curPc 跨指令，故只走逐指令路径。
        int consumed = 0;
        if (safeMode) {
            consumed = tryFusedCmpBranch(f, pc, out);
            if (!consumed) consumed = tryFusedArithBranch(f, pc, out);
            if (!consumed) consumed = tryF64Group(f, pc, out);
            if (!consumed) consumed = tryFusedIdxArith(f, pc, out);
            if (!consumed) consumed = tryAppendPattern(f, pc, out);
        } else {
            // F64 组携带「非 F64 值回退通用语义」的 srcOp 慢臂，属于语言语义，
            // 不是冗余快路径；裸档必须保留，否则整数槽被 LOAD_F64 读成 0。
            consumed = tryF64Group(f, pc, out);
        }
        if (consumed) {
            // 融合组只对「组内首指令的 dst 是 v 槽」的两类补镜像（LOAD_F64 的
            // dst 是 f 槽号，与 v 槽号空间无关，不能拿来当槽）。
            if (!safeMode && (i.op == LIR_ARITH_GEN || i.op == LIR_INDEX_GET)) {
                syncNativeMirror(i.dst, out, mark0);
            }
            pc += consumed;
            continue;
        }
        if (i.op == LIR_JMP || i.op == LIR_BR_IF_NOT || i.op == LIR_BR_IF ||
            i.op == LIR_BR_F) {
            emitBackedgeTick(i, pc, out);
        }
        std::vector<std::string> e = emitInstr(f, i, nt, pc, isMain, depthParam);
        out->insert(out->end(), e.begin(), e.end());
        if (!safeMode && dstIsVSlot(i.op)) syncNativeMirror(i.dst, out, mark0);
        pc += 1;
    }
    if (isMain) out->push_back("  qot_stop:;");
}

std::map<int32_t, int32_t> Cgen::pureConstSlots(const LirFunction& f) {
    // 【S3.5】槽 → 常量池下标：函数内所有定义都是同一个常量（沿 MOV 链回溯，
    // 任一非常量定义即放弃 —— 与 lir_cgen._const_pool_ids 同判据）。
    std::map<int32_t, int32_t> out;
    std::set<int32_t> seen;
    for (const LirInstr& ins : f.instrs) {
        if (ins.op != LIR_CONST_VAL) continue;
        if (!seen.insert(ins.dst).second) continue;
        std::set<int32_t> ids;
        bool ok = true;
        std::function<void(int32_t, int)> walk = [&](int32_t slot, int depth) {
            if (!ok) return;
            if (depth > 8 || slot < 0 || (slot & LIR_GLOBAL_BIT)) { ok = false; return; }
            for (const LirInstr& i : f.instrs) {
                if (i.op == LIR_CONST_VAL && i.dst == slot) { ids.insert(i.a); continue; }
                if (i.op == LIR_MOV_V && i.dst == slot && i.a != slot) {
                    walk(i.a, depth + 1);
                    continue;
                }
                if (!slotOps(i).defV.empty() && slotOps(i).defV[0] == slot) {
                    ok = false; return;
                }
            }
        };
        walk(ins.dst, 0);
        if (ok && ids.size() == 1) out[ins.dst] = *ids.begin();
    }
    return out;
}

std::string Cgen::constInitLine(int32_t slot, int32_t idx) const {
    // 与 emitConstVal 同口径的一行（序言落地用）。
    const bool inRange = idx >= 0 && idx < (int)consts.size();
    if (inRange) {
        const LirConstVal& cv = consts[(size_t)idx];
        if (cv.kind == LirConstVal::Kind::Bool) {
            return safeMode
                       ? fmt("  s%d = qotrt_bool(%s);", slot, cv.b ? "true" : "false")
                       : fmt("  QOTRT_SET_BOOL(s%d, %s);", slot, cv.b ? "true" : "false");
        }
        if (cv.kind == LirConstVal::Kind::Int && !cv.big && !numLegacy()) {
            return safeMode
                       ? fmt("  s%d = qotrt_int(%lldLL);", slot, (long long)cv.i)
                       : fmt("  QOTRT_SET_INT(s%d, %lldLL);", slot, (long long)cv.i);
        }
        if (cv.kind == LirConstVal::Kind::Int || cv.kind == LirConstVal::Kind::Float) {
            double d = cv.f;
            if (cv.kind == LirConstVal::Kind::Int) {
                d = cv.big ? std::strtod(cv.bigText.c_str(), nullptr) : (double)cv.i;
            }
            return safeMode
                       ? fmt("  s%d = qotrt_num(%s);", slot, cLiteralDouble(d).c_str())
                       : fmt("  QOTRT_SET_NUM(s%d, %s);", slot, cLiteralDouble(d).c_str());
        }
        return safeMode ? fmt("  s%d = qotrt_consts[%d];", slot, idx)
                        : fmt("  QOTRT_COPY_V16(s%d, qotrt_consts[%d]);", slot, idx);
    }
    // 与 lir_cgen._const_init_line 同形：越界下标也走 qotrt_consts[k] 直读，
    // 不退化成 qotrt_const(k) 调用（逐字节对拍口径）。
    return safeMode ? fmt("  s%d = qotrt_consts[%d];", slot, idx)
                    : fmt("  QOTRT_COPY_V16(s%d, qotrt_consts[%d]);", slot, idx);
}

std::string Cgen::nativeSlotName(int32_t s) const {
    if (s >= 0 && (((uint32_t)s) & LIR_GLOBAL_BIT)) {
        return fmt("gq_n%d", (uint32_t)s & ~LIR_GLOBAL_BIT);
    }
    return fmt("n%d", s);
}

std::string Cgen::nativeShadowStore(int32_t slot) const {
    const NativeType t = nativeTypeOf(slot);
    const char* ctor = isNativeInteger(t) ? "qotrt_int"
                      : isNativeFloat(t) ? "qotrt_num"
                      : (t == NativeType::Bool) ? "qotrt_bool" : nullptr;
    if (!ctor) return std::string();
    const char* setter = isNativeInteger(t) ? "QOTRT_SET_INT"
                         : isNativeFloat(t) ? "QOTRT_SET_NUM"
                         : "QOTRT_SET_BOOL";
    return fmt("  %s(%s, %s);", setter, vref(slot).c_str(),
               nativeSlotName(slot).c_str());
}

namespace {

// typed 整数操作数：原生整数槽，或纯常量槽（V16 里同样存着该值）。
bool typedIntOperandV16(Cgen& cg, const LirFunction* f, int32_t slot) {
    if (slot < 0) return false;
    if (cg.isNativeSlot(slot) && isNativeInteger(cg.nativeTypeOf(slot))) return true;
    return f != nullptr && cg.isConstSlot(*f, slot);
}

}  // namespace

std::string Cgen::typedArithGuardLine(const LirInstr& i) {
    // safe 档保留动态语义，但 typed 整数 ± * 仍做溢出判定：与裸档（内联
    // __builtin_*_overflow）和直译器保持同一契约。
    if (i.pred < 1 || i.pred > 3) return std::string();
    if (i.dst < 0 || !isNativeSlot(i.dst)) return std::string();
    const NativeType t = nativeTypeOf(i.dst);
    if (!isNativeInteger(t)) return std::string();
    if (!typedIntOperandV16(*this, curF, i.a)) return std::string();
    if (!typedIntOperandV16(*this, curF, i.b)) return std::string();
    return fmt("  qotrt_native_checked_arith(%d, %d, &%s, &%s);", (int)t, i.pred,
               vref(i.a).c_str(), vref(i.b).c_str());
}

std::string Cgen::typedDivGuardLine(const std::string& name, const LirInstr& i) {
    if (name != "int_div" && name != "int_mod") return std::string();
    if (i.args.size() < 2) return std::string();
    if (!typedIntOperandV16(*this, curF, i.args[0])) return std::string();
    if (!typedIntOperandV16(*this, curF, i.args[1])) return std::string();
    return fmt("  qotrt_native_checked_divzero(&%s, &%s, \"%s\");",
               vref(i.args[0]).c_str(), vref(i.args[1]).c_str(), name.c_str());
}

std::string Cgen::nativeMirrorFromV16(int32_t slot) const {
    // 反向：V16 → 原生局部量（动态域混入 typed 变量时保持镜像同步）。
    // 取值走 runtime 的转换原语，与动态域对同一 V16 的解读完全一致。
    const NativeType t = nativeTypeOf(slot);
    if (t == NativeType::None || t == NativeType::Any) return std::string();
    const std::string d = nativeSlotName(slot);
    const std::string v = vref(slot);
    if (isNativeInteger(t) || t == NativeType::Bool) {
        if (isNativeInteger(t)) {
            return fmt("  %s = (%s)qotrt_prim_i64(&%s, (bool*)0);", d.c_str(),
                       nativeTypeCppName(t), v.c_str());
        }
        return fmt("  %s = qotrt_truthy_str(&%s) != nullptr;", d.c_str(), v.c_str());
    }
    if (isNativeFloat(t)) {
        return fmt("  %s = (%s)qotrt_prim_num(&%s);", d.c_str(),
                   nativeTypeCppName(t), v.c_str());
    }
    return fmt("  %s = (%s)%s.u.p;", d.c_str(), nativeTypeCppName(t), v.c_str());
}

std::string Cgen::nativeSlotInit(NativeType t) {
    if (isNativeFloat(t)) return "0.0";
    if (t == NativeType::Bool) return "false";
    if (isNativeInteger(t) || t == NativeType::Ptr || t == NativeType::Str ||
        t == NativeType::Arr || t == NativeType::Dict) {
        return "0";
    }
    return "{}";
}

bool Cgen::nativeConstVal(const LirInstr& i, std::vector<std::string>* out) {
    if (i.dst < 0 || !isNativeSlot(i.dst)) return false;
    const NativeType t = nativeTypeOf(i.dst);
    if (!isNativeInteger(t) && !isNativeFloat(t) && t != NativeType::Bool) return false;
    if (i.a < 0 || i.a >= (int)consts.size()) return false;
    const LirConstVal& cv = consts[(size_t)i.a];
    const std::string d = nativeSlotName(i.dst);
    if (t == NativeType::Bool && cv.kind == LirConstVal::Kind::Bool) {
        out->push_back(fmt("  %s = %s;", d.c_str(), cv.b ? "true" : "false"));
    } else if (isNativeInteger(t) && cv.kind == LirConstVal::Kind::Int && !cv.big) {
        out->push_back(fmt("  %s = %lldLL;", d.c_str(), (long long)cv.i));
    } else if (isNativeFloat(t) && (cv.kind == LirConstVal::Kind::Int ||
                                    cv.kind == LirConstVal::Kind::Float)) {
        double x = cv.f;
        if (cv.kind == LirConstVal::Kind::Int) {
            x = cv.big ? std::strtod(cv.bigText.c_str(), nullptr) : (double)cv.i;
        }
        out->push_back(fmt("  %s = %s;", d.c_str(), cLiteralDouble(x).c_str()));
    } else {
        return false;
    }
    const std::string shadow = nativeShadowStore(i.dst);
    if (!shadow.empty()) out->push_back(shadow);
    return true;
}

static const char* nativeArithOp(int pred) {
    switch (pred) {
        case 1: return "+";
        case 2: return "-";
        case 3: return "*";
        case 7: return ">";
        case 8: return "<";
        case 9: return ">=";
        case 10: return "<=";
        case 11: return "==";
        case 12: return "!=";
        default: return nullptr;
    }
}

bool Cgen::nativeConstOperand(int32_t slot, NativeType want, std::string* out) {
    // 纯常量槽（每个写点都是 CONST_VAL 或从常量槽 MOV 而来）→ 字面量。
    // 多个不同常量 → 放弃（值不唯一，不能当字面量）。
    if (curF == nullptr || slot < 0) return false;
    if (((uint32_t)slot) & (LIR_GLOBAL_BIT | LIR_UPVAL_BIT)) return false;
    if (!isNativeInteger(want) && !isNativeFloat(want)) return false;
    if (!isConstSlot(*curF, slot)) return false;
    std::set<int32_t> ids;
    {
        // 沿 MOV 链收集常量池下标（结构同 isConstSlot 的判据）。
        std::vector<int32_t> todo{slot};
        int guard = 0;
        while (!todo.empty() && guard++ < 32) {
            const int32_t s = todo.back();
            todo.pop_back();
            for (const LirInstr& in : curF->instrs) {
                if (in.op == LIR_CONST_VAL && in.dst == s) ids.insert(in.a);
                else if (in.op == LIR_MOV_V && in.dst == s && in.a != s) todo.push_back(in.a);
            }
        }
    }
    if (ids.size() != 1) return false;
    const int32_t idx = *ids.begin();
    if (idx < 0 || idx >= (int)consts.size()) return false;
    const LirConstVal& cv = consts[(size_t)idx];
    if (isNativeInteger(want)) {
        double d = 0.0;
        bool integral = false;
        if (cv.kind == LirConstVal::Kind::Int) {
            if (cv.big) return false;  // 超出 i64：不能原生化（sema 已挡常量初值）
            d = (double)cv.i;
            integral = true;
        } else if (cv.kind == LirConstVal::Kind::Float) {
            d = cv.f;
            integral = (d == std::floor(d));
        } else {
            return false;
        }
        if (!integral) return false;
        long double lo = 0, hi = 0;
        if (nativeIntRange(want, &lo, &hi) &&
            ((long double)d < lo || (long double)d > hi)) {
            return false;   // 越界常量：不静默截断（交给 sema 报错）
        }
        *out = fmt("%lldLL", (long long)d);
        return true;
    }
    double d = cv.f;
    if (cv.kind == LirConstVal::Kind::Int) {
        d = cv.big ? std::strtod(cv.bigText.c_str(), nullptr) : (double)cv.i;
    } else if (cv.kind != LirConstVal::Kind::Float) {
        return false;
    }
    *out = cLiteralDouble(d);
    return true;
}

bool Cgen::nativeValueAt(int32_t slot, NativeType t) const {
    // curTypes 为 nullptr（safe 档）或分析缺失时一律不证明 → 走动态回退。
    if (slot < 0) return false;
    // 形参在函数入口按声明类型绑定到原生局部量（emitTypedCore 的拆箱），
    // 那是权威值，不需要 QVT 证明。
    if (curF != nullptr && (size_t)slot < curF->nativeParamTypes.size() &&
        curF->nativeParamTypes[(size_t)slot] == t) {
        return true;
    }
    const uint8_t q = slotTypeAt(slot, curPc);
    if (isNativeInteger(t)) return q == QVT_INT;
    if (isNativeFloat(t)) return q == QVT_NUM;
    if (t == NativeType::Bool) return q == QVT_BOOL;
    return false;
}

bool Cgen::nativeOperand(int32_t slot, NativeType want, std::string* out) {
    if (isNativeSlot(slot) && nativeTypeOf(slot) == want && nativeValueAt(slot, want)) {
        *out = nativeSlotName(slot);
        return true;
    }
    if (isNativeSlot(slot) && nativeTypeOf(slot) == want) return false;
    return nativeConstOperand(slot, want, out);
}

bool Cgen::nativeArith(const LirInstr& i, std::vector<std::string>* out) {
    if (i.dst < 0 || i.a < 0 || i.b < 0) return false;
    if (!isNativeSlot(i.dst)) return false;
    const NativeType t = nativeTypeOf(i.dst);
    if (!isNativeInteger(t) && !isNativeFloat(t)) return false;
    // 比较子码（7..12）的结果是 boolean，绝不能按数值槽发射（否则裸档把
    // `a < b` 物化成 1/0，与 safe/直译器的 true/false 分裂）。
    if (i.pred >= 7) return false;
    const char* op = nativeArithOp(i.pred);
    if (!op) return false;  // /、%、**、&&、|| 暂走动态回退
    // 操作数不要求是原生槽：常量槽按目标类型定成字面量（报告 §2 A1/A2）。
    std::string a, b;
    if (!nativeOperand(i.a, t, &a)) return false;
    if (!nativeOperand(i.b, t, &b)) return false;
    const std::string d = nativeSlotName(i.dst);
    if (isNativeInteger(t) && (i.pred == 1 || i.pred == 2 || i.pred == 3)) {
        const char* builtin = i.pred == 1 ? "__builtin_add_overflow"
                              : (i.pred == 2 ? "__builtin_sub_overflow"
                                             : "__builtin_mul_overflow");
        std::string tmp = fmt("qot_no%d_%d", i.dst, curPc);
        out->push_back(fmt("  %s %s;", nativeTypeCppName(t), tmp.c_str()));
        out->push_back(fmt("  if (%s(%s, %s, &%s)) qotrt_fail_native_overflow(\"%s\");",
                           builtin, a.c_str(), b.c_str(), tmp.c_str(), op));
        out->push_back(fmt("  %s = %s;", d.c_str(), tmp.c_str()));
    } else {
        out->push_back(fmt("  %s = (%s) (%s %s %s);", d.c_str(), nativeTypeCppName(t),
                           a.c_str(), op, b.c_str()));
    }
    const std::string shadow = nativeShadowStore(i.dst);
    if (!shadow.empty()) out->push_back(shadow);
    return true;
}

bool Cgen::nativeBuiltin(const std::string& name, const LirInstr& i,
                         std::vector<std::string>* out) {
    if (safeMode) return false;
    const int argc = (int)i.args.size();
    // 一元：bit_not
    if (name == "bit_not" && argc == 1) {
        if (!isNativeSlot(i.dst)) return false;
        if (!isNativeInteger(nativeTypeOf(i.dst))) return false;
        std::string a;
        if (!nativeOperand(i.args[0], nativeTypeOf(i.dst), &a)) return false;
        const std::string d = nativeSlotName(i.dst);
        out->push_back(fmt("  %s = ~%s;", d.c_str(), a.c_str()));
        const std::string sh = nativeShadowStore(i.dst);
        if (!sh.empty()) out->push_back(sh);
        return true;
    }
    if (argc != 2) return false;
    if (!isNativeSlot(i.dst)) return false;
    const NativeType t = nativeTypeOf(i.dst);
    if (!isNativeInteger(t)) return false;
    // 实参可以是常量槽（`a << 2`、`int_div(a, 4)` 这类最常见写法）。
    std::string a, b;
    if (!nativeOperand(i.args[0], t, &a)) return false;
    if (!nativeOperand(i.args[1], t, &b)) return false;
    const std::string d = nativeSlotName(i.dst);
    const char* op = nullptr;
    if (name == "bit_and") op = "&";
    else if (name == "bit_or") op = "|";
    else if (name == "bit_xor") op = "^";
    else if (name == "bit_shl") op = "<<";
    else if (name == "bit_shr") op = ">>";
    if (op != nullptr) {
        out->push_back(fmt("  %s = (%s) (%s %s %s);", d.c_str(),
                           nativeTypeCppName(t), a.c_str(), op, b.c_str()));
        const std::string sh = nativeShadowStore(i.dst);
        if (!sh.empty()) out->push_back(sh);
        return true;
    }
    if (name == "int_div" || name == "int_mod") {
        out->push_back(fmt("  if (%s == 0) qotrt_fail_native_divzero(\"%s\");",
                           b.c_str(), name.c_str()));
        out->push_back(fmt("  %s = (%s) (%s %s %s);", d.c_str(),
                           nativeTypeCppName(t), a.c_str(),
                           name == "int_div" ? "/" : "%", b.c_str()));
        const std::string sh = nativeShadowStore(i.dst);
        if (!sh.empty()) out->push_back(sh);
        return true;
    }
    return false;
}

std::vector<std::string> Cgen::emitConstVal(const LirInstr& i) {
    // CONST_VAL：数值/bool 常量直接落地成立字面量，省一次常量池堆读。
    // 字符串类池项走 qotrt_consts[k] 直读（PROMAX-C1：可 LICM 的纯 load）。
    if (curPureConsts.count(i.dst)) return {};   // 【S3.5】序言已落地
    const bool inRange = i.a >= 0 && i.a < (int)consts.size();
    if (inRange) {
        const LirConstVal& cv = consts[(size_t)i.a];
        if (cv.kind == LirConstVal::Kind::Bool) {
            return {safeMode
                        ? fmt("  %s = qotrt_bool(%s);", vref(i.dst).c_str(),
                              cv.b ? "true" : "false")
                        : fmt("  QOTRT_SET_BOOL(%s, %s);", vref(i.dst).c_str(),
                              cv.b ? "true" : "false")};
        }
        if (cv.kind == LirConstVal::Kind::Int && !cv.big && !numLegacy()) {
            return {safeMode
                        ? fmt("  %s = qotrt_int(%lldLL);", vref(i.dst).c_str(),
                              (long long)cv.i)
                        : fmt("  QOTRT_SET_INT(%s, %lldLL);", vref(i.dst).c_str(),
                              (long long)cv.i)};
        }
        if (cv.kind == LirConstVal::Kind::Int || cv.kind == LirConstVal::Kind::Float) {
            double d = cv.f;
            if (cv.kind == LirConstVal::Kind::Int) {
                d = cv.big ? std::strtod(cv.bigText.c_str(), nullptr) : (double)cv.i;
            }
            return {safeMode
                        ? fmt("  %s = qotrt_num(%s);", vref(i.dst).c_str(),
                              cLiteralDouble(d).c_str())
                        : fmt("  QOTRT_SET_NUM(%s, %s);", vref(i.dst).c_str(),
                              cLiteralDouble(d).c_str())};
        }
        return {safeMode ? fmt("  %s = qotrt_consts[%d];", vref(i.dst).c_str(), i.a)
                         : fmt("  QOTRT_COPY_V16(%s, qotrt_consts[%d]);",
                               vref(i.dst).c_str(), i.a)};
    }
    return {fmt("  %s = qotrt_const(%d);", vref(i.dst).c_str(), i.a)};
}

// 【S3】ARITH_GEN 的 `else if (两操作数都是 INT)` 分支（与 lir_cgen._int_arm
// 逐字节同形）。`+ - *` 走 i64 就地算 + __builtin_*_overflow 判溢出，溢出回落
// qotrt_arith（提升 double）；`/ % **` 不发射本分支（保持调用）。
static std::vector<std::string> intArmImpl(int pred, const std::string& ra,
                                           const std::string& rb, const std::string& rd,
                                           const std::string& sa, const std::string& sb,
                                           const std::string& sd) {
    std::vector<std::string> out;
    const char* fn = pred == 1 ? "add" : (pred == 2 ? "sub" : (pred == 3 ? "mul" : nullptr));
    const char* op = pred == 1 ? "+" : (pred == 2 ? "-" : "*");
    const char* cmp = pred == 7 ? ">" : (pred == 8 ? "<" : (pred == 9 ? ">=" :
                       (pred == 10 ? "<=" : (pred == 11 ? "==" : "!="))));
    if (fn != nullptr) {
        out.push_back(fmt("  } else if (%s.t == VT_INT && %s.t == VT_INT) {",
                          ra.c_str(), rb.c_str()));
        out.push_back("    long long _r;");
        // dst 与某操作数同槽（累加器）时标签必已是 VT_INT → 省一次 tag 存储
        if (rd == ra || rd == rb) {
            out.push_back(fmt("    if (!__builtin_%s_overflow(%s.u.i, %s.u.i, &_r)) "
                              "{ %s.u.i = _r; }", fn, ra.c_str(), rb.c_str(),
                              rd.c_str()));
        } else {
            out.push_back(fmt("    if (!__builtin_%s_overflow(%s.u.i, %s.u.i, &_r)) "
                              "{ %s.t = VT_INT; %s.u.i = _r; }", fn, ra.c_str(),
                              rb.c_str(), rd.c_str(), rd.c_str()));
        }
        // 慢臂先拷临时再取址：不让槽地址逃逸（微基准 1.66 → 1.16 ns/iter）
        out.push_back(fmt("    else { V16 _la = %s, _lb = %s; "
                          "qotrt_arith(%d, &_la, &_lb, (V16*)&%s); }", ra.c_str(),
                          rb.c_str(), pred, rd.c_str()));
    } else if (pred >= 7 && pred <= 12) {
        out.push_back(fmt("  } else if (%s.t == VT_INT && %s.t == VT_INT) {",
                          ra.c_str(), rb.c_str()));
        out.push_back(fmt("    %s = qotrt_bool(%s.u.i %s %s.u.i);", rd.c_str(),
                          ra.c_str(), cmp, rb.c_str()));
    }
    (void)op;
    return out;
}

// 裸档算术：只在两侧类型都被静态证明时发射；语义与 qotrt_arith 的对应臂逐条一致
// （int⊕int 溢出提升 double、% 的 0/-1 特例、/ 与 ** 恒 double、比较精确 i64）。
static std::vector<std::string> nakedArith(int pred, uint8_t ta, uint8_t tb,
                                           const std::string& ra,
                                           const std::string& rb,
                                           const std::string& rd) {
    std::vector<std::string> E;
    const auto numExpr = [](uint8_t t, const std::string& r) {
        return t == QVT_INT ? fmt("(double)%s.u.i", r.c_str()) : fmt("%s.u.d", r.c_str());
    };
    if (pred >= 7 && pred <= 12 && numLike(ta) && numLike(tb)) {
        const char* cmp = pred == 7 ? ">" : (pred == 8 ? "<" : (pred == 9 ? ">=" :
                          (pred == 10 ? "<=" : (pred == 11 ? "==" : "!="))));
        if (ta == QVT_INT && tb == QVT_INT) {
            E.push_back(fmt("    QOTRT_SET_BOOL(%s, %s.u.i %s %s.u.i);", rd.c_str(),
                            ra.c_str(), cmp, rb.c_str()));
        } else {
            E.push_back(fmt("    QOTRT_SET_BOOL(%s, %s %s %s);", rd.c_str(),
                            numExpr(ta, ra).c_str(), cmp, numExpr(tb, rb).c_str()));
        }
        return E;
    }
    if (pred == 11 || pred == 12) {
        if (ta == QVT_STR && tb == QVT_STR) {
            E.push_back(fmt("    QStr *_sa = (QStr *)%s.u.p, *_sb = (QStr *)%s.u.p;",
                            ra.c_str(), rb.c_str()));
            E.push_back(fmt("    QOTRT_SET_BOOL(%s, (_sa == _sb) || "
                            "(_sa->len == _sb->len && "
                            "memcmp(_sa->s, _sb->s, (size_t)_sa->len) == 0));",
                            rd.c_str()));
            return E;
        }
        return E;
    }
    if (pred < 1 || pred > 6 || !numLike(ta) || !numLike(tb)) return E;
    if (ta == QVT_INT && tb == QVT_INT) {
        if (pred <= 3) {
            const char* fn = pred == 1 ? "add" : (pred == 2 ? "sub" : "mul");
            const char* op = pred == 1 ? "+" : (pred == 2 ? "-" : "*");
            E.push_back("    long long _r;");
            E.push_back(fmt("    if (!__builtin_%s_overflow(%s.u.i, %s.u.i, &_r)) "
                            "{ QOTRT_SET_INT(%s, _r); }", fn, ra.c_str(), rb.c_str(),
                            rd.c_str()));
            E.push_back(fmt("    else { QOTRT_SET_NUM(%s, (double)%s.u.i %s "
                            "(double)%s.u.i); }", rd.c_str(), ra.c_str(), op, rb.c_str()));
        } else if (pred == 5) {
            E.push_back(fmt("    if (%s.u.i == 0) QOTRT_SET_NUM(%s, 0.0);",
                            rb.c_str(), rd.c_str()));
            E.push_back(fmt("    else if (%s.u.i == -1) QOTRT_SET_INT(%s, 0);",
                            rb.c_str(), rd.c_str()));
            E.push_back(fmt("    else QOTRT_SET_INT(%s, %s.u.i %% %s.u.i);",
                            rd.c_str(), ra.c_str(), rb.c_str()));
        } else {
            const char* fn = pred == 4 ? "qotrt_fdiv" : "pow";
            E.push_back(fmt("    QOTRT_SET_NUM(%s, %s((double)%s.u.i, (double)%s.u.i));",
                            rd.c_str(), fn, ra.c_str(), rb.c_str()));
        }
        return E;
    }
    const std::string ea = numExpr(ta, ra), eb = numExpr(tb, rb);
    if (pred <= 3) {
        const char* op = pred == 1 ? "+" : (pred == 2 ? "-" : "*");
        E.push_back(fmt("    QOTRT_SET_NUM(%s, %s %s %s);", rd.c_str(), ea.c_str(), op,
                        eb.c_str()));
    } else {
        const char* fn = pred == 4 ? "qotrt_fdiv" : (pred == 5 ? "qotrt_fmod_" : "pow");
        E.push_back(fmt("    QOTRT_SET_NUM(%s, %s(%s, %s));", rd.c_str(), fn, ea.c_str(),
                        eb.c_str()));
    }
    return E;
}

std::vector<std::string> Cgen::emitArithGen(const LirInstr& i) {
    const std::string ra = vref(i.a), rb = vref(i.b), rd = vref(i.dst);
    if (!safeMode) {
        const uint8_t ta = slotTypeAt(i.a, curPc), tb = slotTypeAt(i.b, curPc);
        std::vector<std::string> naked = nakedArith(i.pred, ta, tb, ra, rb, rd);
        if (!naked.empty()) {
            naked.insert(naked.begin(), "  {");
            naked.push_back("  }");
            return naked;
        }
        // 无静态证明：保留紧凑的双数值快路径 + 通用运行时回退。
        // 快路径只写 t/u 字段（不经 qotrt_int/num/bool 构造器），避免 IPA 放大。
        const std::vector<std::string> integer =
            nakedArith(i.pred, QVT_INT, QVT_INT, ra, rb, rd);
        if (!integer.empty()) {
            // 只内联 i64 分支：循环计数器/位掩码几乎全是 INT；NUM 路径交给
            // 运行时通用实现，省掉一半快路径代码（编译时间 / 运行性能平衡点）。
            std::vector<std::string> E = {
                fmt("  if (%s.t == VT_INT && %s.t == VT_INT) {", ra.c_str(), rb.c_str())};
            E.insert(E.end(), integer.begin(), integer.end());
            E.push_back("  } else {");
            E.push_back(fmt("    qotrt_arith(%d, %s, %s, %s);", i.pred, va(i.a).c_str(),
                            va(i.b).c_str(), va(i.dst).c_str()));
            E.push_back("  }");
            return E;
        }
        return {fmt("  qotrt_arith(%d, %s, %s, %s);", i.pred, va(i.a).c_str(),
                    va(i.b).c_str(), va(i.dst).c_str())};
    }
    std::string fast;
    if (1 <= i.pred && i.pred <= 6) {
        if (i.pred <= 3) {
            const char* op = i.pred == 1 ? "+" : (i.pred == 2 ? "-" : "*");
            fast = fmt("    %s = qotrt_num(%s.u.d %s %s.u.d);", rd.c_str(),
                       ra.c_str(), op, rb.c_str());
        } else {
            const char* fn = i.pred == 4 ? "qotrt_fdiv"
                                        : (i.pred == 5 ? "qotrt_fmod_" : "pow");
            fast = fmt("    %s = qotrt_num(%s(%s.u.d, %s.u.d));", rd.c_str(), fn,
                       ra.c_str(), rb.c_str());
        }
    } else if (i.pred == 11 || i.pred == 12) {
        // PROMAX-S1：STR ==/!= STR 的调用点内联快路径（指针相等 → 内容必等）。
        if (i.pred == 11) {
            fast = fmt("    %s = qotrt_bool((_sa == _sb) || (_sa->len == _sb->len && "
                       "memcmp(_sa->s, _sb->s, (size_t)_sa->len) == 0));",
                       rd.c_str());
        } else {
            fast = fmt("    %s = qotrt_bool((_sa != _sb) && (_sa->len == _sb->len && "
                       "memcmp(_sa->s, _sb->s, (size_t)_sa->len) == 0));",
                       rd.c_str());
        }
        std::vector<std::string> outv = {
            fmt("  if (%s.t == VT_NUM && %s.t == VT_NUM) {", ra.c_str(), rb.c_str()),
            fmt("    %s = qotrt_bool(%s.u.d %s %s.u.d);", rd.c_str(), ra.c_str(),
                i.pred == 11 ? "==" : "!=", rb.c_str())};
        for (const std::string& l : intArmImpl(i.pred, ra, rb, rd, va(i.a), va(i.b), va(i.dst)))
            outv.push_back(l);
        outv.push_back(fmt("  } else if (%s.t == VT_STR && %s.t == VT_STR) {", ra.c_str(),
                           rb.c_str()));
        outv.push_back(fmt("    QStr *_sa = (QStr *)%s.u.p; QStr *_sb = (QStr *)%s.u.p;",
                           ra.c_str(), rb.c_str()));
        outv.push_back(fast);
        outv.push_back("  } else {");
        outv.push_back(fmt("    qotrt_arith(%d, %s, %s, %s);", i.pred, va(i.a).c_str(),
                           va(i.b).c_str(), va(i.dst).c_str()));
        outv.push_back("  }");
        return outv;
    } else if (7 <= i.pred && i.pred <= 12) {
        fast = fmt("    %s = qotrt_bool(%s.u.d %s %s.u.d);", rd.c_str(), ra.c_str(),
                   i.pred == 7 ? ">" : (i.pred == 8 ? "<" : (i.pred == 9 ? ">=" :
                                     (i.pred == 10 ? "<=" : (i.pred == 11 ? "==" : "!=")))),
                   rb.c_str());
    } else {
        // 13/14（&&/||）：两侧 truthy 合取/析取 → 保持调用。
        return {fmt("  qotrt_arith(%d, %s, %s, %s);", i.pred, va(i.a).c_str(),
                    va(i.b).c_str(), va(i.dst).c_str())};
    }
    std::vector<std::string> outv = {
        fmt("  if (%s.t == VT_NUM && %s.t == VT_NUM) {", ra.c_str(), rb.c_str()),
        fast};
    for (const std::string& l : intArmImpl(i.pred, ra, rb, rd, va(i.a), va(i.b), va(i.dst)))
        outv.push_back(l);
    outv.push_back("  } else {");
    outv.push_back(fmt("    qotrt_arith(%d, %s, %s, %s);", i.pred, va(i.a).c_str(),
                       va(i.b).c_str(), va(i.dst).c_str()));
    outv.push_back("  }");
    return outv;
}

std::vector<std::string> Cgen::emitUnaryGen(const LirInstr& i) {
    const std::string ra = vref(i.a), rd = vref(i.dst);
    if (!safeMode) {
        const uint8_t ta = slotTypeAt(i.a, curPc);
        if (i.pred == 1 && ta == QVT_NUM) {
            return {fmt("  QOTRT_SET_NUM(%s, -%s.u.d);", rd.c_str(), ra.c_str())};
        }
        if (i.pred == 1 && ta == QVT_INT) {
            return {"  {", "    long long _r;",
                    fmt("    if (!__builtin_sub_overflow(0LL, %s.u.i, &_r)) "
                        "{ QOTRT_SET_INT(%s, _r); }", ra.c_str(), rd.c_str()),
                    fmt("    else { QOTRT_SET_NUM(%s, -(double)%s.u.i); }",
                        rd.c_str(), ra.c_str()),
                    "  }"};
        }
        if (i.pred == 2 && ta == QVT_BOOL) {
            return {fmt("  QOTRT_SET_BOOL(%s, !(%s.u.d != 0));", rd.c_str(), ra.c_str())};
        }
        return {fmt("  qotrt_unary(%d, %s, %s);", i.pred, va(i.a).c_str(),
                    va(i.dst).c_str())};
    }
    if (i.pred == 1) {
        return {fmt("  if (%s.t == VT_NUM) {", ra.c_str()),
                fmt("    %s = qotrt_num(-%s.u.d);", rd.c_str(), ra.c_str()),
                "  } else {",
                fmt("    qotrt_unary(1, %s, %s);", va(i.a).c_str(), va(i.dst).c_str()),
                "  }"};
    }
    return {fmt("  qotrt_unary(%d, %s, %s);", i.pred, va(i.a).c_str(),
                va(i.dst).c_str())};
}

std::vector<std::string> Cgen::emitIndexGet(const LirInstr& i) {
    const std::string rc = vref(i.a), rx = vref(i.b), rd = vref(i.dst);
    const std::string kh = keyhashExpr(i.b, rx);
    if (!safeMode) {
        const uint8_t tc = slotTypeAt(i.a, curPc), tx = slotTypeAt(i.b, curPc);
        const std::string ix = tx == QVT_INT ? fmt("%s.u.i", rx.c_str())
                                             : fmt("%s.u.d", rx.c_str());
        if (tc == QVT_ARR && numLike(tx)) {
            return {fmt("  { QArr* _a = (QArr*)%s.u.p; long long _i = (long long)%s;",
                        rc.c_str(), ix.c_str()),
                    fmt("    if (_i >= 0 && _i < _a->len) QOTRT_COPY_V16(%s, _a->a[(int)_i]); "
                        "else QOTRT_SET_NONE(%s); }", rd.c_str(), rd.c_str())};
        }
        if (tc == QVT_STR && numLike(tx)) {
            return {"  {",
                    fmt("    QStr* _q = (QStr *)%s.u.p; long long _j = (long long)%s;",
                        rc.c_str(), ix.c_str()),
                    fmt("    if (_j >= 0 && _j < _q->len) { QStr* _ci = &qotrt_char_intern"
                        "[(unsigned char)_q->s[(int)_j]].q; %s.t = VT_STR; %s.u.p = _ci; }",
                        rd.c_str(), rd.c_str()),
                    fmt("    else QOTRT_SET_NONE(%s);", rd.c_str()),
                    "  }"};
        }
        if (tc == QVT_DICT && tx == QVT_STR) {
            return {fmt("  { QStr* _k = (QStr *)%s.u.p; uint64_t _kh = %s;",
                        rx.c_str(), kh.c_str()),
                    fmt("    V16* _h = qotrt_dict_find1((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                        rc.c_str()),
                    fmt("    if (!_h) _h = qotrt_dict_find((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                        rc.c_str()),
                    fmt("    if (_h) QOTRT_COPY_V16(%s, *_h); else QOTRT_SET_NONE(%s); }",
                        rd.c_str(), rd.c_str())};
        }
    }
    const std::string fallback =
        fmt("    qotrt_index_get(%s, %s, %s);", va(i.a).c_str(), va(i.b).c_str(),
            va(i.dst).c_str());
    if (!safeMode) {
        return {fmt("  qotrt_index_get(%s, %s, %s);", va(i.a).c_str(),
                    va(i.b).c_str(), va(i.dst).c_str())};
    }
    // PROMAX-G4：_spec_type（GUARD_TYPE 已证容器槽类型）→ 单容器分支
    // （容器 t 检查由 guard 承担，下标/键类型检查保留）。
    const int spec = i.spec_type;
    if (spec == 5) {  // VT_ARR
        if (unsafeIndex) {
            return {fmt("  if (%s.t == VT_NUM) {", rx.c_str()),
                    fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;",
                        rc.c_str(), rx.c_str()),
                    fmt("    %s = _a->a[_i]; /* unsafe-index */", rd.c_str()),
                    "  } else {", fallback, "  }"};
        }
        return {fmt("  if (%s.t == VT_NUM) {", rx.c_str()),
                fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                    rx.c_str()),
                fmt("    %s = (_i >= 0 && _i < _a->len) ? _a->a[_i] : qotrt_null_v();",
                    rd.c_str()),
                "  } else {", fallback, "  }"};
    }
    if (spec == 6) {  // VT_DICT
        return {fmt("  if (%s.t == VT_STR) {", rx.c_str()),
                fmt("    QStr* _k = (QStr*)%s.u.p; uint64_t _kh = %s;", rx.c_str(),
                    kh.c_str()),
                fmt("    V16* _h = qotrt_dict_find1((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                    rc.c_str()),
                fmt("    if (!_h) _h = qotrt_dict_find((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                    rc.c_str()),
                fmt("    %s = _h ? *_h : qotrt_null_v();", rd.c_str()),
                "  } else {", fallback, "  }"};
    }
    if (spec == 4) {  // VT_STR
        if (unsafeIndex) {
            return {fmt("  if (%s.t == VT_NUM) {", rx.c_str()),
                    fmt("    QStr* _q = (QStr*)%s.u.p; int _j = (int)%s.u.d;", rc.c_str(),
                        rx.c_str()),
                    fmt("    { QStr* _ci = &qotrt_char_intern[(unsigned char)_q->s[_j]].q;"
                        " %s.t = VT_STR; %s.u.p = _ci; } /* unsafe-index */",
                        rd.c_str(), rd.c_str()),
                    "  } else {", fallback, "  }"};
        }
        return {fmt("  if (%s.t == VT_NUM) {", rx.c_str()),
                fmt("    QStr* _q = (QStr*)%s.u.p; int _j = (int)%s.u.d;", rc.c_str(),
                    rx.c_str()),
                fmt("    if (_j >= 0 && _j < _q->len) { QStr* _ci = &qotrt_char_intern"
                    "[(unsigned char)_q->s[_j]].q; %s.t = VT_STR; %s.u.p = _ci; }",
                    rd.c_str(), rd.c_str()),
                fmt("    else %s = qotrt_null_v();", rd.c_str()),
                "  } else {", fallback, "  }"};
    }
    if (unsafeIndex) {
        return {fmt("  if (%s.t == VT_ARR && %s.t == VT_NUM) {", rc.c_str(), rx.c_str()),
                fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                    rx.c_str()),
                fmt("    %s = _a->a[_i]; /* unsafe-index: 越界=UB（配置自担） */",
                    rd.c_str()),
                fmt("  } else if (%s.t == VT_DICT && %s.t == VT_STR) {", rc.c_str(),
                    rx.c_str()),
                fmt("    QStr* _k = (QStr*)%s.u.p; uint64_t _kh = %s;", rx.c_str(), kh.c_str()),
                fmt("    V16* _h = qotrt_dict_find1((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                    rc.c_str()),
                fmt("    if (!_h) _h = qotrt_dict_find((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                    rc.c_str()),
                fmt("    %s = _h ? *_h : qotrt_null_v();", rd.c_str()),
                fmt("  } else if (%s.t == VT_STR && %s.t == VT_NUM) {", rc.c_str(),
                    rx.c_str()),
                fmt("    QStr* _q = (QStr*)%s.u.p; int _j = (int)%s.u.d;", rc.c_str(),
                    rx.c_str()),
                fmt("    { QStr* _ci = &qotrt_char_intern[(unsigned char)_q->s[_j]].q;"
                    " %s.t = VT_STR; %s.u.p = _ci; } /* unsafe-index */",
                    rd.c_str(), rd.c_str()),
                "  } else {", fallback, "  }"};
    }
    return {fmt("  if (%s.t == VT_ARR && %s.t == VT_NUM) {", rc.c_str(), rx.c_str()),
            fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                rx.c_str()),
            fmt("    %s = (_i >= 0 && _i < _a->len) ? _a->a[_i] : qotrt_null_v();",
                rd.c_str()),
            fmt("  } else if (%s.t == VT_DICT && %s.t == VT_STR) {", rc.c_str(), rx.c_str()),
            fmt("    QStr* _k = (QStr*)%s.u.p; uint64_t _kh = %s;", rx.c_str(), kh.c_str()),
            fmt("    V16* _h = qotrt_dict_find1((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                rc.c_str()),
            fmt("    if (!_h) _h = qotrt_dict_find((QDict*)%s.u.p, _k->s, _k->len, _kh);",
                rc.c_str()),
            fmt("    %s = _h ? *_h : qotrt_null_v();", rd.c_str()),
            fmt("  } else if (%s.t == VT_STR && %s.t == VT_NUM) {", rc.c_str(), rx.c_str()),
            fmt("    QStr* _q = (QStr*)%s.u.p; int _j = (int)%s.u.d;", rc.c_str(),
                rx.c_str()),
            fmt("    if (_j >= 0 && _j < _q->len) { QStr* _ci = &qotrt_char_intern"
                "[(unsigned char)_q->s[_j]].q; %s.t = VT_STR; %s.u.p = _ci; }",
                rd.c_str(), rd.c_str()),
            fmt("    else %s = qotrt_null_v();", rd.c_str()),
            "  } else {", fallback, "  }"};
}

std::vector<std::string> Cgen::emitIndexSet(const LirInstr& i) {
    const std::string rc = vref(i.a), rx = vref(i.b), rv = vref(i.c);
    const std::string kh = keyhashExpr(i.b, rx);
    if (!safeMode) {
        const uint8_t tc = slotTypeAt(i.a, curPc), tx = slotTypeAt(i.b, curPc);
        if (tc == QVT_ARR && numLike(tx)) {
            const std::string ix = tx == QVT_INT
                                       ? fmt("(long long)%s.u.i", rx.c_str())
                                       : fmt("(long long)%s.u.d", rx.c_str());
            return {fmt("  { QArr *_a = (QArr *)%s.u.p; long long _i = %s;",
                        rc.c_str(), ix.c_str()),
                    fmt("    if (_i >= 0 && _i < _a->len) "
                        "QOTRT_COPY_V16(_a->a[(int)_i], %s); }", rv.c_str())};
        }
        if (tc == QVT_DICT && tx == QVT_STR) {
            return {fmt("  { QStr *_k = (QStr *)%s.u.p;", rx.c_str()),
                    fmt("    QOTRT_COPY_V16(*qotrt_dict_at((QDict *)%s.u.p, _k->s, _k->len, %s), %s); }",
                        rc.c_str(), kh.c_str(), rv.c_str())};
        }
    }
    const std::string fallback =
        fmt("    qotrt_index_set(%s, %s, %s);", va(i.a).c_str(), va(i.b).c_str(),
            va(i.c).c_str());
    if (!safeMode) {
        return {fmt("  qotrt_index_set(%s, %s, %s);", va(i.a).c_str(),
                    va(i.b).c_str(), va(i.c).c_str())};
    }
    const int spec = i.spec_type;
    if (spec == 5) {  // VT_ARR
        if (unsafeIndex) {
            return {fmt("  if (%s.t == VT_NUM) {", rx.c_str()),
                    fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                        rx.c_str()),
                    fmt("    _a->a[_i] = %s; /* unsafe-index */", rv.c_str()),
                    "  } else {", fallback, "  }"};
        }
        return {fmt("  if (%s.t == VT_NUM) {", rx.c_str()),
                fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                    rx.c_str()),
                fmt("    if (_i >= 0 && _i < _a->len) { _a->a[_i] = %s; }", rv.c_str()),
                "  } else {", fallback, "  }"};
    }
    if (spec == 6) {  // VT_DICT
        return {fmt("  if (%s.t == VT_STR) {", rx.c_str()),
                fmt("    QStr* _k = (QStr*)%s.u.p;", rx.c_str()),
                fmt("    *qotrt_dict_at((QDict*)%s.u.p, _k->s, _k->len, %s) = %s;",
                    rc.c_str(), kh.c_str(), rv.c_str()),
                "  } else {", fallback, "  }"};
    }
    if (unsafeIndex) {
        return {fmt("  if (%s.t == VT_ARR && %s.t == VT_NUM) {", rc.c_str(), rx.c_str()),
                fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                    rx.c_str()),
                fmt("    _a->a[_i] = %s; /* unsafe-index: 越界=UB（配置自担） */", rv.c_str()),
                fmt("  } else if (%s.t == VT_DICT && %s.t == VT_STR) {", rc.c_str(),
                    rx.c_str()),
                fmt("    QStr* _k = (QStr*)%s.u.p;", rx.c_str()),
                fmt("    *qotrt_dict_at((QDict*)%s.u.p, _k->s, _k->len, %s) = %s;",
                    rc.c_str(), kh.c_str(), rv.c_str()),
                "  } else {", fallback, "  }"};
    }
    return {fmt("  if (%s.t == VT_ARR && %s.t == VT_NUM) {", rc.c_str(), rx.c_str()),
            fmt("    QArr* _a = (QArr*)%s.u.p; int _i = (int)%s.u.d;", rc.c_str(),
                rx.c_str()),
            fmt("    if (_i >= 0 && _i < _a->len) { _a->a[_i] = %s; }", rv.c_str()),
            fmt("  } else if (%s.t == VT_DICT && %s.t == VT_STR) {", rc.c_str(), rx.c_str()),
            fmt("    QStr* _k = (QStr*)%s.u.p;", rx.c_str()),
            fmt("    *qotrt_dict_at((QDict*)%s.u.p, _k->s, _k->len, %s) = %s;",
                rc.c_str(), kh.c_str(), rv.c_str()),
            "  } else {", fallback, "  }"};
}

std::vector<std::string> Cgen::emitOmethod(const LirInstr& i,
                                           const std::vector<std::string>& nt, int pc,
                                           bool isMain, const char* depthParam) {
    std::vector<std::string> E;
    E.push_back(fmt("  { V16 a%d[%d];", pc, std::max(1, i.argc)));
    for (int k = 0; k < (int)i.args.size(); k++) {
        E.push_back(argCopyLine(safeMode, pc, k, vref(i.args[(size_t)k])));
    }
    const std::string depthExpr = isMain ? std::string("1")
                                        : fmt("(%s + 1)", depthParam);
    E.push_back(fmt("    if (a%d[0].t == VT_OBJ) {", pc));
    E.push_back(fmt("      QObj *_o = (QObj *)a%d[0].u.p;", pc));
    E.push_back(fmt("      QotCloFn _mf = qotrt_types[_o->tid].mfns[%d];", i.pred));
    E.push_back(fmt("      if (_mf) { _mf(%s, a%d, %d, %s, (QEnv *)0); }",
                   va(i.dst).c_str(), pc, i.argc, depthExpr.c_str()));
    E.push_back(fmt("      else { %s = qotrt_null_v(); }", vref(i.dst).c_str()));
    E.push_back("    } else {");
    const std::string nm =
        (0 <= i.name_idx && i.name_idx < (int)nt.size()) ? nt[(size_t)i.name_idx]
                                                         : std::string();
    const char* symSuffix = aotBuiltinSymbol(nm);
    if (symSuffix != nullptr) {
        // 退路 = 内置（对象路径已在前，退路是冷臂）。
        if (nm == "output") {
            E.push_back(fmt("      qotrt_output(a%d, %d);", pc, i.argc));
            E.push_back(fmt("      %s = qotrt_null_v();", vref(i.dst).c_str()));
        } else {
            E.push_back(fmt("      %s = qotrt_%s(a%d, %d);", vref(i.dst).c_str(),
                            symSuffix, pc, i.argc));
        }
    } else {
        auto it = fnByName.find(nm);
        if (it == fnByName.end()) {
            // 名字不是内置/用户函数：若是某类的类方法名 → 退路按宽松定价得 null。
            const bool isMethod = prog->hasObjMeta &&
                                  prog->objmeta.methodIds.count(nm) != 0;
            if (isMethod) {
                E.push_back(fmt("      %s = qotrt_null_v();", vref(i.dst).c_str()));
            } else {
                throw CgenError(fmt("方法调用 %s() 的退路解析失败：既不是 AOT 支持的内置，"
                                    "也不是用户函数或类方法（接收者不是对象时的 -> 调用定价）",
                                    nm.c_str()));
            }
        } else {
            const LirFunction* callee = it->second;
            const std::string sym = symbol(*callee);
            const std::string depthArg = isMain ? std::string(", 1")
                                                : fmt(", %s + 1", depthParam);
            std::string envArg;
            if (fnHasEnv(*callee)) {
                envArg = fmt(", %s", curEnv0.empty() ? "(QEnv *)0" : curEnv0.c_str());
            }
            E.push_back(fmt("      %s(%s, a%d, %d%s%s);", sym.c_str(),
                            va(i.dst).c_str(), pc, i.argc, depthArg.c_str(),
                            envArg.c_str()));
        }
    }
    E.push_back("    }");
    E.push_back("  }");
    return E;
}

std::vector<std::string> Cgen::emitInstr(const LirFunction& f, const LirInstr& i,
                                         const std::vector<std::string>& nt, int pc,
                                         bool isMain, const char* depthParam) {
    (void)f;
    std::vector<std::string> E;
    switch (i.op) {
        case LIR_NOP:
            return E;
        case LIR_GUARD_NUM: {
            // N-02 形态守卫：全部槽为 NUM 才落下（进入去装箱快循环）。
            std::string conds;
            for (size_t k = 0; k < i.args.size(); k++) {
                if (k) conds += " && ";
                conds += vref(i.args[k]) + ".t == VT_NUM";
            }
            E.push_back(fmt("  if (!(%s)) goto L%d;", conds.c_str(), i.target));
            return E;
        }
        case LIR_GUARD_TYPE: {
            // PROMAX-G4：类型不变量守卫（判据 = 槽 tag == pred）。
            if (i.args.empty()) throw CgenError("GUARD_TYPE 缺操作数");
            E.push_back(fmt("  if (!(%s.t == %d)) goto L%d;",
                            vref(i.args[0]).c_str(), (int)i.pred, i.target));
            return E;
        }
        case LIR_CONST_F64:
            E.push_back(fmt("  f%d = %s;", (int)i.dst, cLiteralDouble(i.imm).c_str()));
            return E;
        case LIR_CONST_VAL:
            if (!safeMode) {
                std::vector<std::string> nat;
                if (nativeConstVal(i, &nat)) return nat;
            }
            return emitConstVal(i);
        case LIR_MOV_V:
            if (!safeMode && i.dst >= 0 && i.a >= 0 && isNativeSlot(i.dst) &&
                isNativeSlot(i.a) && nativeTypeOf(i.dst) == nativeTypeOf(i.a)) {
                std::vector<std::string> mv = {fmt("  %s = %s;", nativeSlotName(i.dst).c_str(),
                                                    nativeSlotName(i.a).c_str())};
                const std::string shadow = nativeShadowStore(i.dst);
                if (!shadow.empty()) mv.push_back(shadow);
                return mv;
            }
            if (safeMode) {
                E.push_back(fmt("  %s = %s;", vref(i.dst).c_str(), vref(i.a).c_str()));
            } else {
                E.push_back(fmt("  QOTRT_COPY_V16(%s, %s);", vref(i.dst).c_str(),
                                vref(i.a).c_str()));
            }
            return E;
        case LIR_MOV_F:
            E.push_back(fmt("  f%d = f%d;", (int)i.dst, (int)i.a));
            return E;
        case LIR_ADD_F:
        case LIR_SUB_F:
        case LIR_MUL_F:
        case LIR_DIV_F:
        case LIR_MOD_F:
        case LIR_POW_F: {
            const int dst = i.dst, a = i.a, b = i.b;
            if (i.op == LIR_ADD_F) {
                E.push_back(fmt("  f%d = f%d + f%d;", dst, a, b));
            } else if (i.op == LIR_SUB_F) {
                E.push_back(fmt("  f%d = f%d - f%d;", dst, a, b));
            } else if (i.op == LIR_MUL_F) {
                E.push_back(fmt("  f%d = f%d * f%d;", dst, a, b));
            } else if (i.op == LIR_DIV_F) {
                E.push_back(fmt("  f%d = qotrt_fdiv(f%d, f%d);", dst, a, b));
            } else if (i.op == LIR_MOD_F) {
                E.push_back(fmt("  f%d = qotrt_fmod_(f%d, f%d);", dst, a, b));
            } else {
                E.push_back(fmt("  f%d = pow(f%d, f%d);", dst, a, b));
            }
            return E;
        }
        case LIR_NEG_F:
            E.push_back(fmt("  f%d = -f%d;", (int)i.dst, (int)i.a));
            return E;
        case LIR_CMP_F: {
            const char* pred = i.pred == 7 ? ">" : (i.pred == 8 ? "<" : (i.pred == 9 ? ">=" :
                              (i.pred == 10 ? "<=" : (i.pred == 11 ? "==" : "!="))));
            E.push_back(fmt("  %s = qotrt_bool(f%d %s f%d);", vref(i.dst).c_str(),
                            (int)i.a, pred, (int)i.b));
            return E;
        }
        case LIR_LOAD_F64: {
            // guard：非数字 → 保守按 0.0（推断保证不发生）。
            E.push_back(fmt("  f%d = (%s).t == VT_NUM ? (%s).u.d : 0.0;", (int)i.dst,
                            vref(i.a).c_str(), vref(i.a).c_str()));
            return E;
        }
        case LIR_STORE_F64:
            E.push_back(fmt("  %s = qotrt_num(f%d);", vref(i.dst).c_str(), (int)i.a));
            return E;
        case LIR_ARITH_GEN: {
            if (!safeMode) {
                std::vector<std::string> nat;
                if (nativeArith(i, &nat)) return nat;
            }
            std::vector<std::string> gen = emitArithGen(i);
            if (safeMode) {
                // 【C】safe 档：typed 整数 + - * 仍确定性中止（三档一致）。
                const std::string guard = typedArithGuardLine(i);
                if (!guard.empty()) gen.insert(gen.begin(), guard);
            }
            return gen;
        }
        case LIR_UNARY_GEN:
            return emitUnaryGen(i);
        case LIR_BR_IF_NOT: {
            std::vector<std::string> U;
            emitTryUnwind(i, pc, &U);
            if (!U.empty()) {
                E.push_back(fmt("  if (!qotrt_truthy_str(%s)) {", va(i.a).c_str()));
                E.insert(E.end(), U.begin(), U.end());
                E.push_back(fmt("    goto L%d;", i.target));
                E.push_back("  }");
            } else {
                E.push_back(fmt("  if (!qotrt_truthy_str(%s)) goto L%d;",
                                va(i.a).c_str(), i.target));
            }
            return E;
        }
        case LIR_BR_IF: {
            std::vector<std::string> U;
            emitTryUnwind(i, pc, &U);
            if (!U.empty()) {
                E.push_back(fmt("  if (qotrt_truthy_str(%s)) {", va(i.a).c_str()));
                E.insert(E.end(), U.begin(), U.end());
                E.push_back(fmt("    goto L%d;", i.target));
                E.push_back("  }");
            } else {
                E.push_back(fmt("  if (qotrt_truthy_str(%s)) goto L%d;",
                                va(i.a).c_str(), i.target));
            }
            return E;
        }
        case LIR_BR_F:
            E.push_back(fmt("  if (f%d == 0.0) goto L%d;", (int)i.a, i.target));
            return E;
        case LIR_JMP: {
            std::vector<std::string> U;
            emitTryUnwind(i, pc, &U);
            E.insert(E.end(), U.begin(), U.end());
            E.push_back(fmt("  goto L%d;", i.target));
            return E;
        }
        case LIR_ARENA_PUSH:
            E.push_back("  qotrt_arena_push();");
            return E;
        case LIR_ARENA_RESET:
            E.push_back("  qotrt_arena_pop();");
            return E;
        case LIR_RET_V:
            if (curStaticReturn && !safeMode && i.a >= 0 && isNativeSlot(i.a)) {
                if (curVolatile) {
                    E.push_back("  while (qotrt_landings != (QotrtLanding *)qot_ldbase) "
                                "qotrt_landings = qotrt_landings->prev;");
                }
                E.push_back(fmt("  return %s;", nativeSlotName(i.a).c_str()));
                return E;
            }
            if (!safeMode && i.a >= 0 && isNativeSlot(i.a)) {
                const NativeType t = nativeTypeOf(i.a);
                const char* ctor = isNativeInteger(t) ? "qotrt_int"
                                  : isNativeFloat(t) ? "qotrt_num"
                                  : (t == NativeType::Bool) ? "qotrt_bool"
                                  : nullptr;
                if (ctor) {
                    if (curVolatile) {
                        E.push_back("  while (qotrt_landings != (QotrtLanding *)qot_ldbase) "
                                    "qotrt_landings = qotrt_landings->prev;");
                    }
                    E.push_back(fmt("  *ret = %s(%s); return;", ctor,
                                    nativeSlotName(i.a).c_str()));
                    return E;
                }
            }
            if (curVolatile) {
                E.push_back("  while (qotrt_landings != (QotrtLanding *)qot_ldbase) "
                            "qotrt_landings = qotrt_landings->prev;");
            }
            E.push_back(safeMode ? fmt("  *ret = %s; return;", vref(i.a).c_str())
                                 : fmt("  QOTRT_COPY_V16(*ret, %s); return;", vref(i.a).c_str()));
            return E;
        case LIR_RET_F:
            if (curVolatile) {
                E.push_back("  while (qotrt_landings != (QotrtLanding *)qot_ldbase) "
                            "qotrt_landings = qotrt_landings->prev;");
            }
            E.push_back(fmt("  *ret = qotrt_num(f%d); return;", (int)i.a));
            return E;
        case LIR_CALL_USER:
        case LIR_CALL_BUILTIN: {
            const LirFunction* callee = nullptr;
            if (i.op == LIR_CALL_USER && 0 <= i.func_idx && i.func_idx < (int)nt.size()) {
                auto it = fnByName.find(nt[(size_t)i.func_idx]);
                if (it != fnByName.end()) callee = it->second;
            }
            if (i.op == LIR_CALL_BUILTIN) {
                const std::string nm =
                    (0 <= i.name_idx && i.name_idx < (int)nt.size())
                        ? nt[(size_t)i.name_idx]
                        : std::string();
                const char* symSuffix = aotBuiltinSymbol(nm);
                if (symSuffix == nullptr) {
                    // 【M1】错误必须说清「这是引擎归属问题」还是「根本没这个内置」。
                    std::vector<std::string> eng = engineOfBuiltin(nm);
                    if (!eng.empty()) {
                        std::string joined;
                        for (size_t k = 0; k < eng.size(); k++) {
                            if (k) joined += "/";
                            joined += eng[k];
                        }
                        throw CgenError(fmt(
                            "内置函数 %s() 属于 [%s] 引擎，AOT（native）不支持："
                            "该调用无法编译。请在 builtins.toml 里为它补上 "
                            "native 引擎与 qotrt 符号，或改用 AOT 支持的写法。",
                            nm.c_str(), joined.c_str()));
                    }
                    throw CgenError(fmt("未知内置函数 %s：builtins.toml 未登记该名字"
                                        "（单一清单见 builtins.toml）", nm.c_str()));
                }
                // 【可鉴符】typed builtin 快路径（原生运算，免 V16 拆装箱）。
                if (!safeMode) {
                    std::vector<std::string> nb;
                    if (nativeBuiltin(nm, i, &nb)) {
                        E.insert(E.end(), nb.begin(), nb.end());
                        return E;
                    }
                }
                // 【C】未走原生路径时，typed 整数的 int_div/int_mod 仍要确定性
                // 中止（裸档内联 void 检查已在 nativeBuiltin 里发过，这里只补
                // 没走到原生的那一半 —— 三档对同一份代码同一结果）。
                {
                    const std::string dg = typedDivGuardLine(nm, i);
                    if (!dg.empty()) E.push_back(dg);
                }
                std::string core;
                const bool hasCore = builtinCore(nm, i, &core);
                if (hasCore && core == "qotrt_push2") {
                    E.push_back(fmt("  %s = qotrt_push2(%s, %s);", vref(i.dst).c_str(),
                                    va(i.args[0]).c_str(), va(i.args[1]).c_str()));
                } else if (hasCore) {
                    // N-05 快速通道：argc 匹配时直连核心入口，免 V16 args[] 构建。
                    if (nm == "output") {
                        E.push_back(fmt("  qotrt_output1(%s);", va(i.args[0]).c_str()));
                        E.push_back(fmt("  %s = qotrt_null_v();", vref(i.dst).c_str()));
                    } else {
                        E.push_back(fmt("  %s = %s(%s);", vref(i.dst).c_str(),
                                        core.c_str(), va(i.args[0]).c_str()));
                    }
                } else if (nm == "output") {
                    E.push_back(fmt("  { V16 a%d[%d];", pc, std::max(1, i.argc)));
                    for (int k = 0; k < (int)i.args.size(); k++) {
                        E.push_back(argCopyLine(safeMode, pc, k, vref(i.args[(size_t)k])));
                    }
                    E.push_back(fmt("    qotrt_output(a%d, %d); }", pc, i.argc));
                    E.push_back(fmt("  %s = qotrt_null_v();", vref(i.dst).c_str()));
                } else {
                    E.push_back(fmt("  { V16 a%d[%d];", pc, std::max(1, i.argc)));
                    for (int k = 0; k < (int)i.args.size(); k++) {
                        E.push_back(argCopyLine(safeMode, pc, k, vref(i.args[(size_t)k])));
                    }
                    E.push_back(fmt("    %s = qotrt_%s(a%d, %d); }", vref(i.dst).c_str(),
                                    symSuffix, pc, i.argc));
                }
                return E;
            }
            if (callee == nullptr) {
                throw CgenError(fmt("CALL_USER 目标解析失败 idx=%d", (int)i.func_idx));
            }
            // 【可鉴符】静态调用：callee 有 typed ABI 且实参与形参同型 → 直连核心。
            // 实参也允许常量槽（`tadd(s, 1)`：报告 §2 A3 的负收益就死在这里）。
            if (!safeMode && isTypedCallable(*callee) &&
                (int)i.args.size() == (int)callee->nativeParamTypes.size()) {
                bool allNative = true;
                std::vector<std::string> argExprs(i.args.size());
                for (size_t k = 0; k < i.args.size(); k++) {
                    if (!nativeOperand(i.args[k], callee->nativeParamTypes[k],
                                       &argExprs[k])) {
                        allNative = false;
                        break;
                    }
                }
                if (allNative) {
                    std::string callArgs;
                    for (size_t k = 0; k < i.args.size(); k++) {
                        if (k) callArgs += ", ";
                        callArgs += argExprs[k];
                    }
                    if (!callArgs.empty()) callArgs += ", ";
                    callArgs += isMain ? "1" : fmt("%s + 1", depthParam);
                    const std::string call = fmt("%s(%s)", typedSymbol(*callee).c_str(),
                                                 callArgs.c_str());
                    if (isNativeSlot(i.dst) &&
                        nativeTypeOf(i.dst) == callee->nativeReturn) {
                        E.push_back(fmt("  %s = %s;", nativeSlotName(i.dst).c_str(),
                                        call.c_str()));
                        const std::string shadow = nativeShadowStore(i.dst);
                        if (!shadow.empty()) E.push_back(shadow);
                    } else {
                        const NativeType rt = callee->nativeReturn;
                        const char* ctor = isNativeInteger(rt) ? "qotrt_int"
                                          : isNativeFloat(rt) ? "qotrt_num"
                                          : "qotrt_bool";
                        E.push_back(fmt("  %s = %s(%s);", vref(i.dst).c_str(),
                                        ctor, call.c_str()));
                    }
                    return E;
                }
            }
            const std::string sym = symbol(*callee);
            // 深度实参永远存在：main（无 depth 形参）起始深度 = 1；
            // 用户函数内 = depth + 1。（is_main 指【enclosing 函数】）
            const std::string depthArg = isMain ? std::string(", 1")
                                               : fmt(", %s + 1", depthParam);
            const std::string& fname = callee->name;
            std::pair<std::string, int> fkey;
            const bool useFast =
                fast != nullptr && !fname.empty() && fast->fastKey(fname, i.argc, &fkey);
            bool hasGuard = false;
            std::string guard;
            if (useFast && !i.args.empty()) {
                // N-04：数字到数字直连快入口（guard 全真时省掉 args[] 构建）。
                for (size_t k = 0; k < i.args.size(); k++) {
                    if (k) guard += " && ";
                    guard += vref(i.args[k]) + ".t == VT_NUM";
                }
                hasGuard = true;
            }
            const auto lstripDepth = [](const std::string& s) {
                const size_t p = s.find_first_not_of(", ");
                return p == std::string::npos ? std::string() : s.substr(p);
            };
            if (useFast && hasGuard) {
                std::string fargs;
                for (size_t k = 0; k < i.args.size(); k++) {
                    if (k) fargs += ", ";
                    fargs += vref(i.args[k]) + ".u.d";
                }
                if (!fargs.empty()) fargs += ", ";
                fargs += lstripDepth(depthArg);
                E.push_back(fmt("  if (%s) {", guard.c_str()));
                E.push_back(fmt("    %s = qotrt_num(%s(%s));", vref(i.dst).c_str(),
                                fast->symbol(fname, i.argc).c_str(), fargs.c_str()));
                E.push_back("  } else {");
            } else if (useFast) {
                const std::string fargs = lstripDepth(depthArg);
                E.push_back(fmt("  %s = qotrt_num(%s(%s));", vref(i.dst).c_str(),
                                fast->symbol(fname, i.argc).c_str(), fargs.c_str()));
            }
            if (!(useFast && !hasGuard)) {
                E.push_back(fmt("  { V16 a%d[%d];", pc, std::max(1, i.argc)));
                for (int k = 0; k < (int)i.args.size(); k++) {
                    E.push_back(fmt("    a%d[%d] = %s;", pc, k,
                                    vref(i.args[(size_t)k]).c_str()));
                }
                std::string envArg;
                if (fnHasEnv(*callee)) {
                    // F1：被调方需要词法环境链 → 传调用方的激活环境。
                    envArg = fmt(", %s", curEnv0.empty() ? "(QEnv *)0" : curEnv0.c_str());
                }
                E.push_back(fmt("    %s(%s, a%d, %d%s%s); }", sym.c_str(),
                                va(i.dst).c_str(), pc, i.argc, depthArg.c_str(),
                                envArg.c_str()));
            }
            if (useFast && hasGuard) E.push_back("  }");
            return E;
        }
        case LIR_CALL_MODULE:
            throw CgenError("AOT 不支持模块调用（require 未内联）");
        case LIR_CALL_DYNAMIC: {
            // F1：闭包调用。callee 槽必须持 VT_CLOSURE；经入口表分派。
            const std::string depthExpr = isMain ? std::string("1")
                                                 : fmt("(%s + 1)", depthParam);
            const int ntabN = std::max(1, (int)nt.size());
            E.push_back(fmt("  { V16 a%d[%d];", pc, std::max(1, i.argc)));
            for (int k = 0; k < (int)i.args.size(); k++) {
                E.push_back(fmt("    a%d[%d] = %s;", pc, k,
                                vref(i.args[(size_t)k]).c_str()));
            }
            E.push_back(fmt("    if (%s.t == VT_CLOSURE) {", vref(i.a).c_str()));
            E.push_back(fmt("      QClosure *_cl = (QClosure *)%s.u.p;",
                            vref(i.a).c_str()));
            E.push_back(fmt("      if (_cl->fn < 0 || _cl->fn >= %d) "
                            "qotrt_fail_not_callable(VT_CLOSURE);", ntabN));
            E.push_back(fmt("      qot_clo_fns[_cl->fn](%s, a%d, %d, %s, _cl->env);",
                            va(i.dst).c_str(), pc, i.argc, depthExpr.c_str()));
            E.push_back("    } else {");
            E.push_back(fmt("      qotrt_fail_not_callable(%s.t);", vref(i.a).c_str()));
            E.push_back("    }");
            E.push_back("  }");
            return E;
        }
        case LIR_FIELD_GET:
            // M4：obj->f —— 内联快路径（类型表偏移 + 直接下标，无调用帧）。
            E.push_back(fmt("  if (%s.t == VT_OBJ) {", vref(i.a).c_str()));
            E.push_back(fmt("    QObj *_o = (QObj *)%s.u.p;", vref(i.a).c_str()));
            E.push_back(fmt("    int32_t _off = qotrt_types[_o->tid].foff[%d];", i.pred));
            E.push_back(fmt("    %s = (_off >= 0) ? _o->a[_off] : qotrt_null_v();",
                            vref(i.dst).c_str()));
            E.push_back("  } else {");
            E.push_back(fmt("    %s = qotrt_null_v();", vref(i.dst).c_str()));
            E.push_back("  }");
            return E;
        case LIR_FIELD_SET:
            // M4：obj->f = v —— 缺席字段/非对象 = 忽略（两侧同律）。
            E.push_back(fmt("  if (%s.t == VT_OBJ) {", vref(i.a).c_str()));
            E.push_back(fmt("    QObj *_o = (QObj *)%s.u.p;", vref(i.a).c_str()));
            E.push_back(fmt("    int32_t _off = qotrt_types[_o->tid].foff[%d];", i.pred));
            E.push_back(fmt("    if (_off >= 0) _o->a[_off] = %s;", vref(i.c).c_str()));
            E.push_back("  }");
            return E;
        case LIR_CALL_OMETHOD:
            return emitOmethod(i, nt, pc, isMain, depthParam);
        case LIR_REQUIRE:
            throw CgenError("AOT 不支持 require（运行期模块加载）");
        case LIR_ENV_NEW: {
            // F1：激活环境分配。n_caps==0 的激活环境用运行时按父环境缓存的
            // 共享节点（qotrt_env_link0）——链节内容由 parent 唯一决定。
            const std::string parent = curEnv0.empty() ? "0" : "envp";
            const int nCaps = (int)i.a;
            if (nCaps == 0) {
                E.push_back(fmt("  env0 = qotrt_env_link0(%s);", parent.c_str()));
            } else {
                E.push_back(fmt("  env0 = qotrt_env_new(%d, %s);", nCaps, parent.c_str()));
            }
            E.push_back(fmt("  %s = qotrt_env_v(env0);", vref(i.dst).c_str()));
            return E;
        }
        case LIR_MAKE_CLOSURE: {
            const std::string nm =
                (0 <= i.func_idx && i.func_idx < (int)nt.size()) ? nt[(size_t)i.func_idx]
                                                                 : std::string();
            auto it = cloIndex.find(nm);
            if (it == cloIndex.end()) {
                throw CgenError(fmt("MAKE_CLOSURE 目标 '%s' 不在闭包入口表中", nm.c_str()));
            }
            const std::string envExpr =
                i.a >= 0 ? fmt("qotrt_env_of(%s)", vref(i.a).c_str()) : std::string("(QEnv *)0");
            E.push_back(fmt("  %s = qotrt_closure_new(%d, %s);", vref(i.dst).c_str(),
                            it->second, envExpr.c_str()));
            return E;
        }
        case LIR_THROW:
            E.push_back(fmt("  qotrt_throw(%s);", vref(i.a).c_str()));
            return E;
        case LIR_THROWVAL:
            E.push_back(fmt("  %s = qotrt_thrown;", vref(i.dst).c_str()));
            return E;
        case LIR_TRY_PUSH: {
            // F2：着陆点入栈 + setjmp。打开的 { 花括号到 TRY_POP 才闭合。
            const std::string tag = fmt("qld_%d", pc);
            tryStack.push_back(tag);
            E.push_back(fmt("  { QotrtLanding %s; %s.prev = qotrt_landings; "
                            "qotrt_landings = &%s;",
                            tag.c_str(), tag.c_str(), tag.c_str()));
            E.push_back(fmt("    volatile int qhit_%d;", pc));
            E.push_back(fmt("    qhit_%d = QOT_SJ_SET(&%s);", pc, tag.c_str()));
            E.push_back(fmt("    if (qhit_%d) { qotrt_landings = %s.prev; goto L%d; }",
                            pc, tag.c_str(), i.target));
            return E;
        }
        case LIR_TRY_POP: {
            if (tryStack.empty()) throw CgenError("TRY_POP 无配对的 TRY_PUSH");
            const std::string tag = tryStack.back();
            tryStack.pop_back();
            E.push_back(fmt("    qotrt_landings = %s.prev;", tag.c_str()));
            E.push_back("  }");
            return E;
        }
        case LIR_INDEX_GET:
            return emitIndexGet(i);
        case LIR_INDEX_SET:
            return emitIndexSet(i);
        case LIR_MAKE_ARRAY:
            E.push_back(fmt("  %s = qotrt_arr_new(%d);", vref(i.dst).c_str(),
                            std::max(4, i.argc)));
            for (int k = 0; k < (int)i.args.size(); k++) {
                E.push_back(fmt("  qotrt_arr_push((QArr*)%s.u.p, %s);",
                                vref(i.dst).c_str(),
                                vref(i.args[(size_t)k]).c_str()));
            }
            return E;
        case LIR_MAKE_DICT:
            E.push_back(fmt("  %s = qotrt_dict_new();", vref(i.dst).c_str()));
            for (int k = 0; k < i.argc; k++) {
                const int32_t keyS = i.args[(size_t)(2 * k)];
                const int32_t valS = i.args[(size_t)(2 * k + 1)];
                E.push_back(fmt("  if (%s.t == VT_STR) { QStr* kk = (QStr*)%s.u.p; "
                                "*qotrt_dict_at((QDict*)%s.u.p, kk->s, kk->len, "
                                "qotrt_vhash(%s)) = %s; }",
                                vref(keyS).c_str(), vref(keyS).c_str(),
                                vref(i.dst).c_str(), va(keyS).c_str(),
                                vref(valS).c_str()));
            }
            return E;
        case LIR_STOP:
            if (curVolatile) {
                E.push_back("  while (qotrt_landings != (QotrtLanding *)qot_ldbase) "
                            "qotrt_landings = qotrt_landings->prev;");
            }
            E.push_back(isMain ? "  goto qot_stop;"
                               : "  *ret = qotrt_null_v(); return;");
            return E;
        default:
            break;
    }
    throw CgenError(fmt("未知 LIR op %d", (int)i.op));
}

}  // namespace qotc
