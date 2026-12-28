// QOT AST 优化（qotc）—— astcomopt.py 的逐条复刻。
//
// 形态映射：Python 的 tuple 字段可因 None 被丢弃而「前移」；这里用
// Node.nfields + 稠密打包表达同样的短 tuple。**不要**按固定字段数读
// 优化产物 —— 一律用 field(id, i)（越界返回 null，等价于 Python 的
// IndexError 之前的合法位置读取）。
#include "qotc/astopt.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qotc {
namespace {

// ---------------------------------------------------------------- 大整数
// Python 的 int 是任意精度；这里用「规范化十进制串」承载溢出情形。
std::string bigNormalize(const std::string& raw) {
    if (raw.empty()) return "0";
    bool neg = raw[0] == '-';
    size_t i = neg ? 1 : 0;
    while (i + 1 < raw.size() && raw[i] == '0') i++;
    std::string digits = raw.substr(i);
    bool zero = true;
    for (char c : digits) {
        if (c != '0') {
            zero = false;
            break;
        }
    }
    if (zero) return "0";
    return neg ? "-" + digits : digits;
}

bool bigIsZero(const std::string& s) { return s == "0"; }

int bigSign(const std::string& s) {
    if (s == "0") return 0;
    return s[0] == '-' ? -1 : 1;
}

std::string bigAbs(const std::string& s) { return bigSign(s) < 0 ? s.substr(1) : s; }

std::string bigAddAbs(const std::string& a, const std::string& b) {
    std::string out;
    int carry = 0;
    int ia = (int)a.size() - 1;
    int ib = (int)b.size() - 1;
    while (ia >= 0 || ib >= 0 || carry) {
        int d = carry;
        if (ia >= 0) d += a[(size_t)ia--] - '0';
        if (ib >= 0) d += b[(size_t)ib--] - '0';
        out.push_back((char)('0' + d % 10));
        carry = d / 10;
    }
    std::reverse(out.begin(), out.end());
    return bigNormalize(out);
}

// |a| >= |b|
std::string bigSubAbs(const std::string& a, const std::string& b) {
    std::string out;
    int borrow = 0;
    int ia = (int)a.size() - 1;
    int ib = (int)b.size() - 1;
    while (ia >= 0) {
        int d = (a[(size_t)ia--] - '0') - borrow;
        if (ib >= 0) d -= b[(size_t)ib--] - '0';
        if (d < 0) {
            d += 10;
            borrow = 1;
        } else {
            borrow = 0;
        }
        out.push_back((char)('0' + d));
    }
    std::reverse(out.begin(), out.end());
    return bigNormalize(out);
}

int bigCmpAbs(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    if (a == b) return 0;
    return a < b ? -1 : 1;
}

std::string bigAdd(const std::string& a, const std::string& b) {
    const int sa = bigSign(a), sb = bigSign(b);
    if (sa == 0) return bigNormalize(b);
    if (sb == 0) return bigNormalize(a);
    const std::string aa = bigAbs(a), bb = bigAbs(b);
    if (sa == sb) return (sa < 0 ? "-" : "") + bigAddAbs(aa, bb);
    const int cmp = bigCmpAbs(aa, bb);
    if (cmp == 0) return "0";
    if (cmp > 0) return (sa < 0 ? "-" : "") + bigSubAbs(aa, bb);
    return (sb < 0 ? "-" : "") + bigSubAbs(bb, aa);
}

std::string bigNeg(const std::string& a) {
    const std::string n = bigNormalize(a);
    if (n == "0") return "0";
    return n[0] == '-' ? n.substr(1) : "-" + n;
}

std::string bigSub(const std::string& a, const std::string& b) { return bigAdd(a, bigNeg(b)); }

std::string bigMul(const std::string& a, const std::string& b) {
    const int sa = bigSign(a), sb = bigSign(b);
    if (sa == 0 || sb == 0) return "0";
    const std::string aa = bigAbs(a), bb = bigAbs(b);
    std::vector<int> acc(aa.size() + bb.size(), 0);
    for (int i = (int)aa.size() - 1; i >= 0; i--) {
        for (int j = (int)bb.size() - 1; j >= 0; j--) {
            acc[(size_t)(i + j + 1)] += (aa[(size_t)i] - '0') * (bb[(size_t)j] - '0');
        }
    }
    for (int k = (int)acc.size() - 1; k > 0; k--) {
        acc[(size_t)(k - 1)] += acc[(size_t)k] / 10;
        acc[(size_t)k] %= 10;
    }
    std::string out;
    size_t st = 0;
    while (st + 1 < acc.size() && acc[st] == 0) st++;
    for (size_t k = st; k < acc.size(); k++) out.push_back((char)('0' + acc[k]));
    return (sa < 0) != (sb < 0) ? "-" + out : out;
}

// 幂：指数为非负且不过分巨大；超出能力返回空串（调用方按「不可折叠」处理）。
std::string bigPow(const std::string& base, int64_t exp) {
    if (exp < 0) return std::string();
    std::string result = "1";
    std::string cur = bigNormalize(base);
    int64_t e = exp;
    while (e > 0) {
        if (e & 1) result = bigMul(result, cur);
        e >>= 1;
        if (e > 0) cur = bigMul(cur, cur);
        if (result.size() > 4000) return std::string();  // 保护：天文数字不折叠
    }
    return result;
}

std::string bigFromI64(int64_t v) { return std::to_string(v); }

double bigToDouble(const std::string& s) {
    return std::strtod(s.c_str(), nullptr);  // inf 由调用方判定为溢出
}

// ---------------------------------------------------------------- 值域
struct Val {
    enum class K : uint8_t { Bool, Int, Float, Str, Bytes };
    K k = K::Int;
    bool b = false;
    bool big = false;  // Int：超出 int64（s 存规范化十进制）
    int64_t i = 0;
    double f = 0.0;
    std::string s;
};

Val mkBool(bool v) {
    Val x;
    x.k = Val::K::Bool;
    x.b = v;
    return x;
}

Val mkInt(int64_t v) {
    Val x;
    x.k = Val::K::Int;
    x.i = v;
    return x;
}

Val mkBig(std::string dec) {
    const std::string n = bigNormalize(dec);
    if (n.size() <= 19) {
        const bool fits = n.size() < 19 || n <= "9223372036854775807" || n >= "-9223372036854775808";
        if (fits) {
            errno = 0;
            char* end = nullptr;
            const long long v = std::strtoll(n.c_str(), &end, 10);
            if (end && *end == '\0' && errno == 0) return mkInt((int64_t)v);
        }
    }
    Val x;
    x.k = Val::K::Int;
    x.big = true;
    x.s = n;
    return x;
}

Val mkFloat(double v) {
    Val x;
    x.k = Val::K::Float;
    x.f = v;
    return x;
}

Val mkStr(std::string s) {
    Val x;
    x.k = Val::K::Str;
    x.s = std::move(s);
    return x;
}

Val mkBytes(std::string s) {
    Val x;
    x.k = Val::K::Bytes;
    x.s = std::move(s);
    return x;
}

bool valTruthy(const Val& v) {
    switch (v.k) {
        case Val::K::Bool: return v.b;
        case Val::K::Int: return v.big ? !bigIsZero(v.s) : v.i != 0;
        case Val::K::Float: return v.f != 0.0;
        case Val::K::Str:
        case Val::K::Bytes: return !v.s.empty();
    }
    return false;
}

bool isNumeric(const Val& v) { return v.k == Val::K::Int || v.k == Val::K::Float || v.k == Val::K::Bool; }

double numAsDouble(const Val& v) {
    switch (v.k) {
        case Val::K::Bool: return v.b ? 1.0 : 0.0;
        case Val::K::Int: return v.big ? bigToDouble(v.s) : (double)v.i;
        case Val::K::Float: return v.f;
        default: return 0.0;
    }
}

// Python 的数值相等（1 == 1.0 == True）。非数值只在本类内相等。
bool valEquals(const Val& a, const Val& b) {
    if (isNumeric(a) && isNumeric(b)) {
        if (a.k == Val::K::Int && b.k == Val::K::Int) {
            if (a.big || b.big) return bigNormalize(a.big ? a.s : bigFromI64(a.i)) ==
                                        bigNormalize(b.big ? b.s : bigFromI64(b.i));
            return a.i == b.i;
        }
        if (a.k == Val::K::Bool && b.k == Val::K::Bool) return a.b == b.b;
        return numAsDouble(a) == numAsDouble(b);  // int/float 混合：按 double 比较
    }
    if (a.k == Val::K::Str && b.k == Val::K::Str) return a.s == b.s;
    if (a.k == Val::K::Bytes && b.k == Val::K::Bytes) return a.s == b.s;
    return false;
}

// 大小比较：不可比较（Python 抛 TypeError）返回 nullopt。
std::optional<int> valOrder(const Val& a, const Val& b) {
    if (isNumeric(a) && isNumeric(b)) {
        if (a.k == Val::K::Int && b.k == Val::K::Int) {
            if (a.big || b.big) {
                const std::string x = bigNormalize(a.big ? a.s : bigFromI64(a.i));
                const std::string y = bigNormalize(b.big ? b.s : bigFromI64(b.i));
                const int sa = bigSign(x), sb = bigSign(y);
                if (sa != sb) return sa < sb ? -1 : 1;
                return sa * bigCmpAbs(bigAbs(x), bigAbs(y));
            }
            if (a.i == b.i) return 0;
            return a.i < b.i ? -1 : 1;
        }
        const double x = numAsDouble(a), y = numAsDouble(b);
        if (x == y) return 0;
        return x < y ? -1 : 1;
    }
    if (a.k == Val::K::Str && b.k == Val::K::Str) {
        if (a.s == b.s) return 0;
        return a.s < b.s ? -1 : 1;
    }
    if (a.k == Val::K::Bytes && b.k == Val::K::Bytes) {
        if (a.s == b.s) return 0;
        return a.s < b.s ? -1 : 1;
    }
    return std::nullopt;
}

// Python 的 floor 取模（符号跟随除数）。
std::optional<Val> intModFloor(const Val& a, const Val& b) {
    if (a.big || b.big) return std::nullopt;  // 大整数取模：保守不折叠
    if (b.i == 0) return std::nullopt;
    int64_t r = a.i % b.i;
    if (r != 0 && ((r < 0) != (b.i < 0))) r += b.i;
    return mkInt(r);
}

std::optional<Val> foldBinary(const std::string& op, const Val& l, const Val& r) {
    const bool ln = isNumeric(l), rn = isNumeric(r);

    if (op == "+") {
        if (l.k == Val::K::Str && r.k == Val::K::Str) return mkStr(l.s + r.s);
        if (l.k == Val::K::Bytes && r.k == Val::K::Bytes) return mkBytes(l.s + r.s);
        if (!ln || !rn) return std::nullopt;
        if (l.k == Val::K::Float || r.k == Val::K::Float) return mkFloat(numAsDouble(l) + numAsDouble(r));
        const Val a = (l.k == Val::K::Bool) ? mkInt(l.b ? 1 : 0) : l;
        const Val b = (r.k == Val::K::Bool) ? mkInt(r.b ? 1 : 0) : r;
        if (!a.big && !b.big) {
            const __int128 v = (__int128)a.i + (__int128)b.i;
            if (v >= (__int128)INT64_MIN && v <= (__int128)INT64_MAX) return mkInt((int64_t)v);
        }
        return mkBig(bigAdd(a.big ? a.s : bigFromI64(a.i), b.big ? b.s : bigFromI64(b.i)));
    }
    if (op == "-") {
        if (!ln || !rn) return std::nullopt;
        if (l.k == Val::K::Float || r.k == Val::K::Float) return mkFloat(numAsDouble(l) - numAsDouble(r));
        const Val a = (l.k == Val::K::Bool) ? mkInt(l.b ? 1 : 0) : l;
        const Val b = (r.k == Val::K::Bool) ? mkInt(r.b ? 1 : 0) : r;
        if (!a.big && !b.big) {
            const __int128 v = (__int128)a.i - (__int128)b.i;
            if (v >= (__int128)INT64_MIN && v <= (__int128)INT64_MAX) return mkInt((int64_t)v);
        }
        return mkBig(bigSub(a.big ? a.s : bigFromI64(a.i), b.big ? b.s : bigFromI64(b.i)));
    }
    if (op == "*") {
        // 字符串/字节重复：Python 的 str * int
        if ((l.k == Val::K::Str || l.k == Val::K::Bytes) && rn) {
            const double cnt = numAsDouble(r);
            if (cnt < 0) return l.k == Val::K::Str ? mkStr("") : mkBytes("");
            if (cnt > 1e6) return std::nullopt;
            std::string out;
            for (int k = 0; k < (int)cnt; k++) out += l.s;
            return l.k == Val::K::Str ? mkStr(out) : mkBytes(out);
        }
        if ((r.k == Val::K::Str || r.k == Val::K::Bytes) && ln) {
            const double cnt = numAsDouble(l);
            if (cnt < 0) return r.k == Val::K::Str ? mkStr("") : mkBytes("");
            if (cnt > 1e6) return std::nullopt;
            std::string out;
            for (int k = 0; k < (int)cnt; k++) out += r.s;
            return r.k == Val::K::Str ? mkStr(out) : mkBytes(out);
        }
        if (!ln || !rn) return std::nullopt;
        if (l.k == Val::K::Float || r.k == Val::K::Float) return mkFloat(numAsDouble(l) * numAsDouble(r));
        const Val a = (l.k == Val::K::Bool) ? mkInt(l.b ? 1 : 0) : l;
        const Val b = (r.k == Val::K::Bool) ? mkInt(r.b ? 1 : 0) : r;
        if (!a.big && !b.big) {
            const __int128 v = (__int128)a.i * (__int128)b.i;
            if (v >= (__int128)INT64_MIN && v <= (__int128)INT64_MAX) return mkInt((int64_t)v);
        }
        return mkBig(bigMul(a.big ? a.s : bigFromI64(a.i), b.big ? b.s : bigFromI64(b.i)));
    }
    if (op == "/") {
        if (!ln || !rn) return std::nullopt;
        if (numAsDouble(r) == 0.0) return std::nullopt;
        const double out = numAsDouble(l) / numAsDouble(r);
        if (!std::isfinite(out)) return std::nullopt;  // Python: OverflowError
        return mkFloat(out);
    }
    if (op == "%") {
        if (!ln || !rn) return std::nullopt;
        if (l.k != Val::K::Float && r.k != Val::K::Float) return intModFloor(l, r);
        const double b = numAsDouble(r);
        if (b == 0.0) return std::nullopt;
        const double a = numAsDouble(l);
        double m = std::fmod(a, b);
        if (m != 0.0 && ((m < 0) != (b < 0))) m += b;
        return mkFloat(m);
    }
    if (op == "^") {
        if (!ln || !rn) return std::nullopt;
        if (l.k != Val::K::Float && r.k != Val::K::Float) {
            Val exp = (r.k == Val::K::Bool) ? mkInt(r.b ? 1 : 0) : r;
            if (exp.big) return std::nullopt;
            Val base = (l.k == Val::K::Bool) ? mkInt(l.b ? 1 : 0) : l;
            if (exp.i < 0) {
                const double out = std::pow(numAsDouble(base), (double)exp.i);
                if (!std::isfinite(out)) return std::nullopt;
                return mkFloat(out);
            }
            if (exp.i > 100000) return std::nullopt;
            if (!base.big) {
                // 小指数走 __int128 快路径，溢出转大整数
                if (exp.i <= 40) {
                    __int128 acc = 1;
                    bool overflow = false;
                    for (int64_t k = 0; k < exp.i; k++) {
                        acc *= base.i;
                        if (acc > (__int128)INT64_MAX || acc < (__int128)INT64_MIN) {
                            overflow = true;
                            break;
                        }
                    }
                    if (!overflow) return mkInt((int64_t)acc);
                }
            }
            const std::string out = bigPow(base.big ? base.s : bigFromI64(base.i), exp.i);
            if (out.empty()) return std::nullopt;
            return mkBig(out);
        }
        const double a = numAsDouble(l), b = numAsDouble(r);
        const double out = std::pow(a, b);
        if (!std::isfinite(out)) return std::nullopt;  // 复数/溢出：Python 得 complex 或异常
        return mkFloat(out);
    }
    if (op == ">" || op == "<" || op == ">=" || op == "<=") {
        auto c = valOrder(l, r);
        if (!c) return std::nullopt;
        if (op == ">") return mkBool(*c > 0);
        if (op == "<") return mkBool(*c < 0);
        if (op == ">=") return mkBool(*c >= 0);
        return mkBool(*c <= 0);
    }
    if (op == "==") return mkBool(valEquals(l, r));
    if (op == "!=") return mkBool(!valEquals(l, r));
    if (op == "AND" || op == "&&") return valTruthy(l) ? r : l;
    if (op == "OR" || op == "||") return valTruthy(l) ? l : r;
    return std::nullopt;
}

}  // namespace

// ---------------------------------------------------------------- 优化器
namespace {

class AstOpt {
  public:
    explicit AstOpt(Ast* ast) : ast_(ast) {}

    Slot run(uint32_t root) {
        collectUsage(Slot::ofNode(root));
        Slot opt = optSlot(Slot::ofNode(root));
        return cleanup(opt);
    }

  private:
    // ---- 基础访问
    Slot field(uint32_t id, int i) const {
        const Node& n = ast_->nodeAt(id);
        if (i < 0 || i >= (int)n.nfields) return Slot::null();
        return n.f[i];
    }

    std::string strField(uint32_t id, int i) const {
        const Slot s = field(id, i);
        if (s.tag != Slot::Tag::Str) return std::string();
        return ast_->strAt(s.idx);
    }

    bool truthy(const Slot& s) const {
        switch (s.tag) {
            case Slot::Tag::Null: return false;
            case Slot::Tag::Bool: return s.ival != 0;
            case Slot::Tag::Int: return s.ival != 0;
            case Slot::Tag::BigInt: return !bigIsZero(bigNormalize(ast_->strAt(s.idx)));
            case Slot::Tag::Float: return s.fval != 0.0;
            case Slot::Tag::Str:
            case Slot::Tag::Bytes: return !ast_->strAt(s.idx).empty();
            case Slot::Tag::List: return !ast_->listAt(s.idx).empty();
            case Slot::Tag::Node: return true;
        }
        return false;
    }

    bool isEmptyList(const Slot& s) const {
        return s.tag == Slot::Tag::List && ast_->listAt(s.idx).empty();
    }

    uint32_t mkDense(NodeKind kind, const std::vector<Slot>& fields) {
        const uint32_t id = ast_->add(kind, 0);
        Node& n = ast_->nodeAt(id);
        n.nfields = 0;
        for (const Slot& s : fields) {
            if (n.nfields >= 6) break;
            n.f[n.nfields++] = s;
        }
        return id;
    }

    Slot nodeSlot(NodeKind kind, const std::vector<Slot>& fields) {
        return Slot::ofNode(mkDense(kind, fields));
    }

    Slot literalSlot(const Val& v) {
        switch (v.k) {
            case Val::K::Bool: return Slot::ofBool(v.b);
            case Val::K::Int:
                if (v.big) return Slot::ofBigInt(ast_->intern(bigNormalize(v.s)));
                return Slot::ofInt(v.i);
            case Val::K::Float: return Slot::ofFloat(v.f);
            case Val::K::Str: return Slot::ofStr(ast_->intern(v.s));
            case Val::K::Bytes: return Slot::ofBytes(ast_->intern(v.s));
        }
        return Slot::null();
    }

    Slot makeLiteral(const Val& v) { return nodeSlot(NodeKind::Literal, {literalSlot(v)}); }

    std::optional<Val> slotToVal(const Slot& s) const {
        switch (s.tag) {
            case Slot::Tag::Bool: return mkBool(s.ival != 0);
            case Slot::Tag::Int: return mkInt(s.ival);
            case Slot::Tag::BigInt: return mkBig(ast_->strAt(s.idx));
            case Slot::Tag::Float: return mkFloat(s.fval);
            case Slot::Tag::Str: return mkStr(ast_->strAt(s.idx));
            case Slot::Tag::Bytes: return mkBytes(ast_->strAt(s.idx));
            default: return std::nullopt;  // literal null → Python None（不视为常量）
        }
    }

    // ---- _collect_usage
    void collectUsage(const Slot& s) {
        if (!truthy(s)) return;
        if (s.tag == Slot::Tag::List) {
            const std::vector<Slot> items = ast_->listAt(s.idx);
            for (const Slot& it : items) collectUsage(it);
            return;
        }
        if (s.tag != Slot::Tag::Node) return;
        const Node n = ast_->nodeAt(s.idx);
        switch (n.kind) {
            case NodeKind::Identifier:
                used_.insert(strField(s.idx, 0));
                return;
            case NodeKind::FuncDeclaration: {
                const std::string name = strField(s.idx, 1);
                used_.insert(name);
                auto savedUsed = used_;
                auto savedMod = modified_;
                auto savedConst = constants_;
                used_.clear();
                modified_.clear();
                constants_.clear();
                const Slot params = field(s.idx, 2);
                if (params.tag == Slot::Tag::List) {
                    for (const Slot& p : ast_->listAt(params.idx)) {
                        if (p.tag == Slot::Tag::Str) defined_.insert(ast_->strAt(p.idx));
                    }
                }
                collectUsage(field(s.idx, 3));
                funcUsedVars_[name] = used_;
                used_ = std::move(savedUsed);
                modified_ = std::move(savedMod);
                constants_ = std::move(savedConst);
                return;
            }
            case NodeKind::ArrayIndex: {
                const Slot nm = field(s.idx, 0);
                if (nm.tag == Slot::Tag::Str) used_.insert(ast_->strAt(nm.idx));
                collectUsage(field(s.idx, 1));
                return;
            }
            case NodeKind::ArrayIndexChain:
                collectUsage(field(s.idx, 0));
                collectUsage(field(s.idx, 1));
                return;
            case NodeKind::ReturnStatement:
                if (truthy(field(s.idx, 0))) collectUsage(field(s.idx, 0));
                return;
            case NodeKind::VarDeclaration:
            case NodeKind::ConstDeclaration: {
                const Slot nm = field(s.idx, 0);
                if (nm.tag == Slot::Tag::Str) defined_.insert(ast_->strAt(nm.idx));
                collectUsage(field(s.idx, 1));
                return;
            }
            case NodeKind::Assignment: {
                const Slot nm = field(s.idx, 0);
                if (nm.tag == Slot::Tag::Str) modified_.insert(ast_->strAt(nm.idx));
                collectUsage(field(s.idx, 1));
                return;
            }
            case NodeKind::FunctionCall:
            case NodeKind::FunctionRef: {
                const Slot nm = field(s.idx, 0);
                if (nm.tag == Slot::Tag::Str) used_.insert(ast_->strAt(nm.idx));
                for (int i = 0; i < (int)n.nfields; i++) collectUsage(field(s.idx, i));
                return;
            }
            default: {
                // dict_entry 的首字段是「键节点」（Python 侧它是匿名 tuple 的
                // node[0]，不是类型名 → 走 node[1:] 分支，键不被扫描）。
                const int first = n.kind == NodeKind::DictEntry ? 1 : 0;
                for (int i = first; i < (int)n.nfields; i++) collectUsage(field(s.idx, i));
                return;
            }
        }
    }

    // ---- _const_expr
    std::optional<Val> constExpr(const Slot& s) const {
        if (s.tag != Slot::Tag::Node) return std::nullopt;
        const Node n = ast_->nodeAt(s.idx);
        if (n.kind == NodeKind::Literal) return slotToVal(field(s.idx, 0));
        if (n.kind == NodeKind::Identifier) {
            auto it = constants_.find(strField(s.idx, 0));
            if (it != constants_.end()) return it->second;
            return std::nullopt;
        }
        if (n.kind == NodeKind::UnaryOp) {
            const std::string op = strField(s.idx, 0);
            auto v = constExpr(field(s.idx, 1));
            if (!v) return std::nullopt;
            if (op == "UMINUS") {
                if (!isNumeric(*v)) return std::nullopt;  // Python 抛 TypeError
                if (v->k == Val::K::Float) return mkFloat(-v->f);
                if (v->k == Val::K::Bool) return mkInt(v->b ? -1 : 0);
                // 大整数不折叠：Python 侧同样把 `-9223372036854775808` 保留为
                // 「正字面量 + 运行期取负」（常量池里是 +2^63 的 double）。
                // 折叠成 BigInt("-…") 会让两侧常量池的符号不同 → F64 推断分叉。
                if (v->big) return std::nullopt;
                return mkInt(-v->i);
            }
            if (op == "!") return mkBool(!valTruthy(*v));  // 既有死分支（文法用 NOT）
            return std::nullopt;
        }
        if (n.kind == NodeKind::BinaryOp) {
            const std::string op = strField(s.idx, 0);
            auto l = constExpr(field(s.idx, 1));
            auto r = constExpr(field(s.idx, 2));
            if (!l || !r) return std::nullopt;
            return foldBinary(op, *l, *r);
        }
        return std::nullopt;
    }

    // ---- _has_side_effect
    bool hasSideEffect(const Slot& s) const {
        if (!truthy(s)) return false;
        if (s.tag == Slot::Tag::Node) {
            const Node n = ast_->nodeAt(s.idx);
            if (n.kind == NodeKind::FunctionCall || n.kind == NodeKind::MethodCall ||
                n.kind == NodeKind::StaticMethodCall || n.kind == NodeKind::Assignment ||
                n.kind == NodeKind::ArrayAssignment || n.kind == NodeKind::RequireStatement) {
                return true;
            }
            const int first = n.kind == NodeKind::DictEntry ? 1 : 0;
            for (int i = first; i < (int)n.nfields; i++) {
                if (hasSideEffect(field(s.idx, i))) return true;
            }
            return false;
        }
        if (s.tag == Slot::Tag::List) {
            const std::vector<Slot> items = ast_->listAt(s.idx);
            for (const Slot& it : items) {
                if (hasSideEffect(it)) return true;
            }
        }
        return false;
    }

    // ---- _is_terminator
    bool isTerminator(const Slot& s) const {
        if (s.tag != Slot::Tag::Node) return false;
        const NodeKind k = ast_->nodeAt(s.idx).kind;
        return k == NodeKind::ReturnStatement || k == NodeKind::StopStatement ||
               k == NodeKind::ContinueStatement || k == NodeKind::ThrowStatement;
    }

    // ---- _optimize_node
    Slot optSlot(const Slot& s) {
        if (!truthy(s)) return s;  // Python：if not node: return node
        if (s.tag == Slot::Tag::List) return optList(s.idx);
        if (s.tag != Slot::Tag::Node) return s;
        const Node n = ast_->nodeAt(s.idx);
        switch (n.kind) {
            case NodeKind::Start: return optStart(s.idx, n);
            case NodeKind::Annotation: return s;
            case NodeKind::RequireStatement: return s;
            case NodeKind::TryStatement: return optTry(s.idx, n);
            case NodeKind::TryFinallyStatement: return optTryFinally(s.idx, n);
            case NodeKind::ThrowStatement: return optThrow(s.idx, n);
            case NodeKind::LambdaExpr: return optLambda(s.idx, n);
            case NodeKind::Dict: return s;
            case NodeKind::DictDeclaration: return s;
            case NodeKind::VarDeclaration: return optVarDecl(s.idx, n);
            case NodeKind::TypedVarDeclaration: return s;  // 可鉴符：不做结构改写
            case NodeKind::TypedFuncDeclaration: return s; // （表达式优化在后续 LIR 层完成）
            case NodeKind::ConstDeclaration: return optConstDecl(s.idx, n);
            case NodeKind::BinaryOp: return optBinary(s.idx, n);
            case NodeKind::ClassDeclaration: return optClass(s.idx, n);
            case NodeKind::FieldAccess: return optFieldAccess(s.idx, n);
            case NodeKind::FieldAssignment: return optFieldAssign(s.idx, n);
            case NodeKind::ArrayIndex: return optArrayIndex(s.idx, n);
            case NodeKind::ArrayIndexChain: return optArrayIndexChain(s.idx, n);
            case NodeKind::ArrayAssignment:
                return nodeSlot(NodeKind::ArrayAssignment,
                                {optSlot(field(s.idx, 0)), optSlot(field(s.idx, 1))});
            case NodeKind::Assignment: return optAssign(s.idx, n);
            case NodeKind::FunctionCallStatement:
                return nodeSlot(NodeKind::FunctionCallStatement, {optSlot(field(s.idx, 0))});
            case NodeKind::ArrayDeclaration: return s;
            case NodeKind::FunctionCall: return optCall(s.idx, n);
            case NodeKind::FunctionRef: return s;
            case NodeKind::ForStatement: return optFor(s.idx, n);
            case NodeKind::RangeExpr: return optRange(s.idx, n);
            case NodeKind::SteppedExpr: return optStepped(s.idx, n);
            case NodeKind::ReturnStatement:
                return nodeSlot(NodeKind::ReturnStatement,
                                {truthy(field(s.idx, 0)) ? optSlot(field(s.idx, 0)) : Slot::null()});
            case NodeKind::FuncDeclaration: return optFunc(s.idx, n);
            case NodeKind::MethodCall:
            case NodeKind::MethodCallStatement: return s;
            case NodeKind::Identifier: return optIdentifier(s.idx, n);
            case NodeKind::Parenthesized: return s;
            case NodeKind::Array: return optArray(s.idx, n);
            case NodeKind::UnaryOp: return optUnary(s.idx, n);
            case NodeKind::StaticMethodCall:
            case NodeKind::StaticMethodCallStatement: return s;
            case NodeKind::IfStatement: return optIf(s.idx, n);
            case NodeKind::EifClause: return optEif(s.idx, n);
            case NodeKind::ElseClause: return optElse(s.idx, n);
            case NodeKind::WhileStatement: return optWhile(s.idx, n);
            case NodeKind::StopStatement: return s;
            default: return optGeneric(s.idx, n);
        }
    }

    Slot optList(uint32_t listId) {
        const std::vector<Slot> items = ast_->listAt(listId);
        std::vector<Slot> out;
        bool terminated = false;
        for (const Slot& stmt : items) {
            if (terminated) continue;  // unreachable_removed（统计无产物影响）
            Slot o = optSlot(stmt);
            if (o.tag == Slot::Tag::Null) continue;
            out.push_back(o);
            if (isTerminator(o)) terminated = true;
        }
        if (out.empty()) return Slot::null();
        return Slot::ofList(ast_->list(std::move(out)));
    }

    Slot optGeneric(uint32_t id, const Node& n) {
        const bool dictEntry = n.kind == NodeKind::DictEntry;
        const int first = dictEntry ? 1 : 0;
        std::vector<Slot> out;
        if (dictEntry) out.push_back(field(id, 0));  // 键原样（Python：typ 位）
        size_t newCount = 0;
        for (int i = first; i < (int)n.nfields; i++) {
            Slot c = optSlot(field(id, i));
            if (c.tag == Slot::Tag::Null) continue;
            out.push_back(c);
            newCount++;
        }
        if (newCount == 0 && n.nfields > 0) return Slot::null();
        return nodeSlot(n.kind, out);
    }

    Slot optStart(uint32_t id, const Node&) {
        Slot o = optSlot(field(id, 0));
        if (o.tag == Slot::Tag::Null) return Slot::null();
        return nodeSlot(NodeKind::Start, {o});
    }

    Slot optTry(uint32_t id, const Node&) {
        Slot body = optSlot(field(id, 0));
        if (body.tag == Slot::Tag::Null) body = Slot::ofList(ast_->list({}));
        const Slot catchVar = field(id, 1);
        Slot catchBody = truthy(field(id, 2)) ? optSlot(field(id, 2)) : Slot::null();
        return nodeSlot(NodeKind::TryStatement, {body, catchVar, catchBody});
    }

    // 【F-FINALLY】try/catch/finally：**不能用 optGeneric** —— 后者会丢弃
    // null 字段并左移，把 catch_var/catch_body 的位置挤掉（字段语义错位）。
    // 这里与 optTry 同款：逐位保留，finally 体必须非空（空 finally 无意义，
    // 但保留空 list 也比错位安全）。
    Slot optTryFinally(uint32_t id, const Node&) {
        Slot body = optSlot(field(id, 0));
        if (body.tag == Slot::Tag::Null) body = Slot::ofList(ast_->list({}));
        const Slot catchVar = field(id, 1);
        Slot catchBody = truthy(field(id, 2)) ? optSlot(field(id, 2)) : Slot::null();
        Slot finBody = optSlot(field(id, 3));
        if (finBody.tag == Slot::Tag::Null) finBody = Slot::ofList(ast_->list({}));
        return nodeSlot(NodeKind::TryFinallyStatement,
                        {body, catchVar, catchBody, finBody});
    }

    Slot optThrow(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::ThrowStatement, {optSlot(field(id, 0))});
    }

    Slot optLambda(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::LambdaExpr,
                        {field(id, 0), optSlot(field(id, 1))});
    }

    Slot optVarDecl(uint32_t id, const Node&) {
        const std::string name = strField(id, 0);
        Slot oe = optSlot(field(id, 1));
        bool isUsed = used_.count(name) != 0;
        if (!isUsed && inFunction_) {
            for (const auto& kv : funcUsedVars_) {
                if (kv.second.count(name)) {
                    isUsed = true;
                    break;
                }
            }
        }
        if (!isUsed && !hasSideEffect(oe)) return Slot::null();
        auto cv = constExpr(oe);
        if (cv && modified_.count(name) == 0) constants_[name] = *cv;
        return nodeSlot(NodeKind::VarDeclaration, {field(id, 0), oe});
    }

    Slot optConstDecl(uint32_t id, const Node&) {
        const std::string name = strField(id, 0);
        Slot oe = optSlot(field(id, 1));
        auto cv = constExpr(oe);
        if (cv) constants_[name] = *cv;
        if (used_.count(name) == 0) return Slot::null();
        return nodeSlot(NodeKind::ConstDeclaration, {field(id, 0), oe});
    }

    Slot optAssign(uint32_t id, const Node&) {
        const std::string name = strField(id, 0);
        constants_.erase(name);
        Slot oe = optSlot(field(id, 1));
        if (used_.count(name) == 0 && !hasSideEffect(oe)) return Slot::null();
        return nodeSlot(NodeKind::Assignment, {field(id, 0), oe});
    }

    Slot optIdentifier(uint32_t id, const Node&) {
        const std::string name = strField(id, 0);
        auto it = constants_.find(name);
        if (it != constants_.end()) return makeLiteral(it->second);
        return Slot::ofNode(id);
    }

    Slot optBinary(uint32_t id, const Node&) {
        const std::string op = strField(id, 0);
        Slot lo = optSlot(field(id, 1));
        Slot ro = optSlot(field(id, 2));
        auto lv = constExpr(lo);
        auto rv = constExpr(ro);
        if (lv && rv) {
            // 除零：Python 直接重建（跳过下面的代数化简）
            if ((op == "/" || op == "%") && numAsDouble(*rv) == 0.0 &&
                (isNumeric(*lv) && isNumeric(*rv))) {
                return nodeSlot(NodeKind::BinaryOp, {field(id, 0), lo, ro});
            }
            auto folded = foldBinary(op, *lv, *rv);
            if (folded) return makeLiteral(*folded);
        }
        if (lv && op == "+" && valEquals(*lv, mkInt(0))) return ro;
        if (rv && op == "+" && valEquals(*rv, mkInt(0))) return lo;
        if (op == "*" && ((lv && valEquals(*lv, mkInt(0))) || (rv && valEquals(*rv, mkInt(0))))) {
            return makeLiteral(mkInt(0));
        }
        if (lv && op == "*" && valEquals(*lv, mkInt(1))) return ro;
        if (rv && op == "*" && valEquals(*rv, mkInt(1))) return lo;
        if (rv && op == "-" && valEquals(*rv, mkInt(0))) return lo;
        if (rv && op == "/" && valEquals(*rv, mkInt(1))) return lo;
        return nodeSlot(NodeKind::BinaryOp, {field(id, 0), lo, ro});
    }

    Slot optUnary(uint32_t id, const Node&) {
        const std::string op = strField(id, 0);
        Slot oe = optSlot(field(id, 1));
        auto v = constExpr(oe);
        if (v) {
            if (op == "UMINUS") {
                if (v->k == Val::K::Float) return makeLiteral(mkFloat(-v->f));
                if (v->k == Val::K::Bool) return makeLiteral(mkInt(v->b ? -1 : 0));
                if (v->k == Val::K::Int) {
                    if (v->big) return makeLiteral(mkBig(bigNeg(v->s)));
                    return makeLiteral(mkInt(-v->i));
                }
            }
            if (op == "!") return makeLiteral(mkBool(!valTruthy(*v)));
        }
        return nodeSlot(NodeKind::UnaryOp, {field(id, 0), oe});
    }

    Slot optIf(uint32_t id, const Node&) {
        Slot oc = optSlot(field(id, 0));
        Slot oif = optSlot(field(id, 1));
        Slot oeifs = Slot::null();
        if (truthy(field(id, 2))) {
            std::vector<Slot> filtered;
            if (field(id, 2).tag == Slot::Tag::List) {
                const std::vector<Slot> items = ast_->listAt(field(id, 2).idx);
                for (const Slot& eif : items) {
                    if (eif.tag == Slot::Tag::Null) continue;
                    Slot oe = optSlot(eif);
                    if (oe.tag != Slot::Tag::Null) filtered.push_back(oe);
                }
            }
            if (!filtered.empty()) oeifs = Slot::ofList(ast_->list(std::move(filtered)));
        }
        Slot oelse = truthy(field(id, 3)) ? optSlot(field(id, 3)) : Slot::null();

        auto cv = constExpr(oc);
        if (cv) {
            if (valTruthy(*cv)) return oif;
            if (oeifs.tag == Slot::Tag::List) {
                const std::vector<Slot> items = ast_->listAt(oeifs.idx);
                if (!items.empty() && items[0].tag == Slot::Tag::Node) {
                    const Node fn = ast_->nodeAt(items[0].idx);
                    if (fn.kind == NodeKind::EifClause && fn.nfields >= 2) {
                        Slot newCond = field(items[0].idx, 0);
                        Slot newBlock = field(items[0].idx, 1);
                        Slot newEifs = Slot::null();
                        if (items.size() > 1) {
                            std::vector<Slot> rest(items.begin() + 1, items.end());
                            newEifs = Slot::ofList(ast_->list(std::move(rest)));
                        }
                        const uint32_t synth =
                            mkDense(NodeKind::IfStatement, {newCond, newBlock, newEifs, oelse});
                        return optIf(synth, ast_->nodeAt(synth));
                    }
                }
            }
            return truthy(oelse) ? oelse : Slot::null();
        }
        return nodeSlot(NodeKind::IfStatement, {oc, oif, oeifs, oelse});
    }

    Slot optEif(uint32_t id, const Node&) {
        Slot oc = optSlot(field(id, 0));
        Slot ob = optSlot(field(id, 1));
        auto cv = constExpr(oc);
        if (cv && cv->k == Val::K::Bool && !cv->b) return Slot::null();  // `is False`
        return nodeSlot(NodeKind::EifClause, {oc, ob});
    }

    Slot optElse(uint32_t id, const Node&) {
        Slot ob = optSlot(field(id, 0));
        if (ob.tag == Slot::Tag::Null || isEmptyList(ob)) return Slot::null();
        return nodeSlot(NodeKind::ElseClause, {ob});
    }

    Slot optWhile(uint32_t id, const Node&) {
        Slot oc = optSlot(field(id, 0));
        Slot ob = optSlot(field(id, 1));
        auto cv = constExpr(oc);
        if (cv && cv->k == Val::K::Bool && !cv->b) return Slot::null();
        return nodeSlot(NodeKind::WhileStatement, {oc, ob});
    }

    Slot optFor(uint32_t id, const Node& n) {
        Slot var = field(id, 0);
        Slot rexpr = field(id, 1);
        Slot body = n.nfields >= 3 ? field(id, 2) : Slot::null();
        Slot orx = optSlot(rexpr);
        Slot ob = truthy(body) ? optSlot(body) : Slot::null();
        auto rv = constExpr(orx);
        if (rv && isNumeric(*rv) && numAsDouble(*rv) <= 0.0) return Slot::null();
        if (ob.tag == Slot::Tag::Null || isEmptyList(ob)) return Slot::null();
        return nodeSlot(NodeKind::ForStatement, {var, orx, ob});
    }

    Slot optFunc(uint32_t id, const Node&) {
        Slot ret = field(id, 0);
        Slot name = field(id, 1);
        Slot params = field(id, 2);
        const Slot body = field(id, 3);
        auto savedConst = constants_;
        auto savedMod = modified_;
        auto savedUsed = used_;
        constants_.clear();
        modified_.clear();
        used_.clear();
        const bool oldInFunc = inFunction_;
        inFunction_ = true;
        collectUsage(body);
        Slot ob = optSlot(body);
        constants_ = std::move(savedConst);
        modified_ = std::move(savedMod);
        used_ = std::move(savedUsed);
        inFunction_ = oldInFunc;
        if (ob.tag == Slot::Tag::Null || isEmptyList(ob)) ob = Slot::null();
        return carrySugar(id, nodeSlot(NodeKind::FuncDeclaration, {ret, name, params, ob}));
    }

    // 【F-PARAMS】语法糖影子字段搬运：重建 FuncDeclaration/Method 时，若源
    // 节点带「可变参下标 / 必填个数」（f[4] 非空才代表带糖），原样搬到新节点。
    // 未带糖的节点 f[4] 恒为 Null → 这里什么都不做 → 既有节点的 dump 不变
    // （cmp_astopt 对拍闸门零影晌）。
    Slot carrySugar(uint32_t srcId, Slot out) {
        if (out.tag != Slot::Tag::Node) return out;
        const Node sn = ast_->nodeAt(srcId);
        if (sn.f[4].tag == Slot::Tag::Null) return out;
        ast_->setShadow(out.idx, 4, sn.f[4]);
        ast_->setShadow(out.idx, 5, sn.f[5]);
        return out;
    }

    Slot optCall(uint32_t id, const Node&) {
        Slot args = field(id, 1);
        Slot oa = truthy(args) ? optSlot(args) : Slot::null();
        return nodeSlot(NodeKind::FunctionCall, {field(id, 0), oa});
    }

    Slot optArray(uint32_t id, const Node&) {
        const Slot elements = field(id, 0);
        if (!truthy(elements)) return Slot::ofNode(id);
        std::vector<Slot> out;
        if (elements.tag == Slot::Tag::List) {
            const std::vector<Slot> items = ast_->listAt(elements.idx);
            for (const Slot& e : items) {
                Slot oe = optSlot(e);
                if (oe.tag != Slot::Tag::Null) out.push_back(oe);
            }
        }
        return nodeSlot(NodeKind::Array, {Slot::ofList(ast_->list(std::move(out)))});
    }

    Slot optArrayIndex(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::ArrayIndex, {field(id, 0), optSlot(field(id, 1))});
    }

    Slot optArrayIndexChain(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::ArrayIndexChain,
                        {optSlot(field(id, 0)), optSlot(field(id, 1))});
    }

    Slot optRange(uint32_t id, const Node&) {
        Slot start = optSlot(field(id, 0));
        Slot end = optSlot(field(id, 1));
        const Slot stepSlot = field(id, 2);
        Slot step = stepSlot.tag == Slot::Tag::Null ? Slot::null() : optSlot(stepSlot);
        return nodeSlot(NodeKind::RangeExpr, {start, end, step});
    }

    Slot optStepped(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::SteppedExpr,
                        {optSlot(field(id, 0)), optSlot(field(id, 1))});
    }

    Slot optFieldAccess(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::FieldAccess, {optSlot(field(id, 0)), field(id, 1)});
    }

    Slot optFieldAssign(uint32_t id, const Node&) {
        return nodeSlot(NodeKind::FieldAssignment,
                        {optSlot(field(id, 0)), field(id, 1), optSlot(field(id, 2))});
    }

    Slot optClass(uint32_t id, const Node&) {
        Slot cname = field(id, 0);
        std::vector<Slot> members;
        const Slot membersSlot = field(id, 1);
        if (membersSlot.tag == Slot::Tag::List) {
            const std::vector<Slot> items = ast_->listAt(membersSlot.idx);
            for (const Slot& m : items) {
                if (m.tag != Slot::Tag::Node) {
                    members.push_back(m);
                    continue;
                }
                const Node mn = ast_->nodeAt(m.idx);
                if (mn.kind == NodeKind::Field) {
                    const Slot init = field(m.idx, 1);
                    Slot newInit = init.tag == Slot::Tag::Null ? Slot::null() : optSlot(init);
                    members.push_back(
                        nodeSlot(NodeKind::Field, {field(m.idx, 0), newInit}));
                } else if (mn.kind == NodeKind::Method && mn.nfields >= 4) {
                    Slot body = optSlot(field(m.idx, 3));
                    if (body.tag == Slot::Tag::Null) body = Slot::ofList(ast_->list({}));
                    members.push_back(carrySugar(
                        m.idx, nodeSlot(NodeKind::Method,
                                        {field(m.idx, 0), field(m.idx, 1),
                                         field(m.idx, 2), body})));
                } else {
                    members.push_back(m);
                }
            }
        }
        return nodeSlot(NodeKind::ClassDeclaration,
                        {cname, Slot::ofList(ast_->list(std::move(members)))});
    }

    // ---- _cleanup
    // 结构化字段必须**按位保留 null**（不能像 Python 那样丢 null 左移）：
    // if_statement 的 eif/else、try 系的 catch_var/catch_body、带 finally 的
    // finally 体都是「位置即语义」。左移会让编译器把 catch_body 当 catch_var
    // （代码静默丢失）。语料的 try 都带 catch 变量 → 既有 dump 不变。
    static bool keepsNullFields(NodeKind k) {
        return k == NodeKind::IfStatement || k == NodeKind::TryStatement ||
               k == NodeKind::TryFinallyStatement;
    }

    Slot cleanup(const Slot& s) {
        if (!truthy(s)) return s;
        if (s.tag == Slot::Tag::List) {
            const std::vector<Slot> items = ast_->listAt(s.idx);
            std::vector<Slot> out;
            for (const Slot& it : items) {
                Slot c = cleanup(it);
                if (c.tag != Slot::Tag::Null) out.push_back(c);
            }
            if (out.empty()) return Slot::null();
            return Slot::ofList(ast_->list(std::move(out)));
        }
        if (s.tag != Slot::Tag::Node) return s;
        const Node n = ast_->nodeAt(s.idx);
        if (n.kind == NodeKind::IfStatement && n.nfields >= 2) {
            Slot ifBlock = field(s.idx, 1);
            Slot eifs = n.nfields > 2 ? field(s.idx, 2) : Slot::null();
            Slot elseB = n.nfields > 3 ? field(s.idx, 3) : Slot::null();
            const bool emptyIf = ifBlock.tag == Slot::Tag::Null || isEmptyList(ifBlock);
            const bool emptyEif = eifs.tag == Slot::Tag::Null || isEmptyList(eifs);
            if (emptyIf && emptyEif && elseB.tag == Slot::Tag::Null) return Slot::null();
            return nodeSlot(NodeKind::IfStatement, {field(s.idx, 0), ifBlock, eifs, elseB});
        }
        const bool dictEntry = n.kind == NodeKind::DictEntry;
        const int first = dictEntry ? 1 : 0;
        std::vector<Slot> out;
        if (dictEntry) out.push_back(field(s.idx, 0));
        size_t newCount = 0;
        for (int i = first; i < (int)n.nfields; i++) {
            const Slot orig = field(s.idx, i);
            Slot c = cleanup(orig);
            if (c.tag != Slot::Tag::Null) {
                out.push_back(c);
                newCount++;
            } else if (keepsNullFields(n.kind)) {
                out.push_back(Slot::null());
                newCount++;
            }
        }
        if (newCount == 0 && n.nfields > 0) {
            if (n.kind == NodeKind::IfStatement && n.nfields == 4) {
                return nodeSlot(NodeKind::IfStatement,
                                {field(s.idx, 0), field(s.idx, 1), field(s.idx, 2),
                                 field(s.idx, 3)});
            }
            return Slot::null();
        }
        return nodeSlot(n.kind, out);
    }

    Ast* ast_;
    std::unordered_set<std::string> modified_;
    std::unordered_set<std::string> used_;
    std::unordered_set<std::string> defined_;  // Python 只写不读，保留语义占位
    std::unordered_map<std::string, Val> constants_;
    bool inFunction_ = false;
    std::unordered_map<std::string, std::unordered_set<std::string>> funcUsedVars_;
};

}  // namespace

Slot optimizeAst(Ast* ast, uint32_t root) {
    AstOpt opt(ast);
    return opt.run(root);
}

}  // namespace qotc
