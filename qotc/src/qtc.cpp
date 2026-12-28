#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "qotc/bytecode.h"
#include "qotc/builtins.h"

namespace qotc {

namespace {

void putU8(std::string& out, uint8_t v) { out.push_back((char)v); }

void putU32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; i++) out.push_back((char)((v >> (8 * i)) & 0xFF));
}

void putI32(std::string& out, int32_t v) { putU32(out, (uint32_t)v); }

void putU64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; i++) out.push_back((char)((v >> (8 * i)) & 0xFF));
}

void putF64(std::string& out, double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, 8);
    putU64(out, bits);
}

void putStringRaw(std::string& out, const std::string& s) {
    putU32(out, (uint32_t)s.size());
    out += s;
}

void putStringList(std::string& out, const std::vector<std::string>& list) {
    putU32(out, (uint32_t)list.size());
    for (const std::string& s : list) putStringRaw(out, s);
}

std::string serializeArg(const VmInstr& ins) {
    std::string out;
    switch (ins.kind) {
        case VmInstr::ArgKind::None:
            putI32(out, 0);
            break;
        case VmInstr::ArgKind::Int:
            putI32(out, ins.i1);
            break;
        case VmInstr::ArgKind::IntPair:
            putI32(out, ins.i1);
            putI32(out, ins.i2);
            break;
        case VmInstr::ArgKind::Str:
            putU32(out, (uint32_t)ins.s.size());
            out += ins.s;
            break;
        case VmInstr::ArgKind::StrInt:
            putI32(out, (int32_t)ins.s.size());
            out += ins.s;
            putI32(out, ins.i2);
            break;
    }
    // CALL_OMETHOD 的 arg 在 Python 侧是 3 元组（_serialize_arg 不支持）→ <i 0>。
    if (ins.op == VM_CALL_OMETHOD) {
        out.clear();
        putI32(out, 0);
    }
    return out;
}

std::string serializeInstrs(const std::vector<VmInstr>& instrs) {
    std::string out;
    putU32(out, (uint32_t)instrs.size());
    for (const VmInstr& ins : instrs) {
        putU8(out, ins.op);
        const std::string arg = serializeArg(ins);
        putU32(out, (uint32_t)arg.size());
        out += arg;
    }
    return out;
}

std::string serializeConstants(const std::vector<VmConst>& consts);

std::string serializeCodeBody(const VmCode& code) {
    std::string out;
    out += serializeInstrs(code.instructions);
    const std::string c = serializeConstants(code.constants);
    putU32(out, (uint32_t)c.size());
    out += c;
    const std::string vars = [] (const std::vector<std::string>& v) {
        std::string s;
        putStringList(s, v);
        return s;
    }(code.varNames);
    putU32(out, (uint32_t)vars.size());
    out += vars;
    const std::string funcs = [] (const std::vector<std::string>& v) {
        std::string s;
        putStringList(s, v);
        return s;
    }(code.funcNames);
    putU32(out, (uint32_t)funcs.size());
    out += funcs;
    putStringRaw(out, code.sourceFile);
    return out;
}

std::string serializeConstants(const std::vector<VmConst>& consts) {
    std::string out;
    for (const VmConst& c : consts) {
        switch (c.kind) {
            case VmConst::Kind::None:
                putU8(out, 1);
                putI32(out, 0);
                break;
            case VmConst::Kind::Bool:
                putU8(out, 2);
                putU8(out, c.b ? 1 : 0);
                break;
            case VmConst::Kind::Int:
                putU8(out, 3);
                putF64(out, (double)c.i);
                break;
            case VmConst::Kind::Double:
                putU8(out, 3);
                putF64(out, c.d);
                break;
            case VmConst::Kind::String:
                putU8(out, 4);
                putU32(out, (uint32_t)c.s.size());
                out += c.s;
                break;
            case VmConst::Kind::Bytes:
                // Python `_serialize_constants` 无 bytes 分支 → 落 None。
                putU8(out, 1);
                putI32(out, 0);
                break;
            case VmConst::Kind::Code: {
                putU8(out, 5);
                std::string body = serializeCodeBody(*c.code);
                putU32(out, (uint32_t)body.size());
                out += body;
                break;
            }
        }
    }
    return out;
}

uint32_t crc32Of(const std::string& data) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        init = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char ch : data) {
        crc = table[(crc ^ ch) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

bool hasRequireDeep(const VmCode& code) {
    for (const VmInstr& ins : code.instructions) {
        if (ins.op == VM_REQUIRE) return true;
    }
    for (const VmConst& c : code.constants) {
        if (c.kind == VmConst::Kind::Code && c.code && hasRequireDeep(*c.code)) return true;
    }
    return false;
}

bool usesDynamicLoadDeep(const VmCode& code) {
    for (const std::string& fn : code.funcNames) {
        if (fn == "ScLoad" || fn == "ScExec") return true;
    }
    for (const VmConst& c : code.constants) {
        if (c.kind == VmConst::Kind::Code && c.code && usesDynamicLoadDeep(*c.code)) return true;
    }
    return false;
}

}  // namespace

bool canAggressiveOptimize(const std::shared_ptr<VmCode>& code) {
    if (!code) return false;
    return !hasRequireDeep(*code) && !usesDynamicLoadDeep(*code);
}

std::string serializeQtc(const std::shared_ptr<VmCode>& code, bool aggressive,
                         const std::string& sourceFile) {
    std::string body;
    body += 'Q';
    body += 'T';
    body += 'C';
    body.push_back('\0');
    putU32(body, 2);  // QTC_VERSION
    body += serializeInstrs(code->instructions);
    const std::string consts = serializeConstants(code->constants);
    putU32(body, (uint32_t)consts.size());
    body += consts;
    const std::string vars = [&] {
        std::string s;
        putStringList(s, code->varNames);
        return s;
    }();
    putU32(body, (uint32_t)vars.size());
    body += vars;
    const std::string funcs = [&] {
        std::string s;
        putStringList(s, code->funcNames);
        return s;
    }();
    putU32(body, (uint32_t)funcs.size());
    body += funcs;
    putStringRaw(body, sourceFile);

    // 扩展段
    const uint32_t flags = aggressive ? 1u : 0u;
    putU32(body, flags);
    const auto& hints = builtinTypeHints();
    std::vector<std::string> builtinNames;
    for (const std::string& n : code->funcNames) {
        if (hints.count(n)) builtinNames.push_back(n);
    }
    std::sort(builtinNames.begin(), builtinNames.end());
    const std::string hintBytes = [&] {
        std::string s;
        putStringList(s, builtinNames);
        return s;
    }();
    putU32(body, (uint32_t)hintBytes.size());
    body += hintBytes;
    putU32(body, 0);  // lirLen

    putU32(body, crc32Of(body));
    return body;
}

}  // namespace qotc
