// QOT 字节码编译器（qotc）—— 逐条复刻 bytecode.Compiler。
//
// 契约：compileAst 产出的 VmCode 经 qtc 序列化后必须与 Python 的
// `_compile_to_qtc` **逐字节一致**（指令序、常量池序、名字表序、flags）。
#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "qotc/native_types.h"

#include "qotc/ast.h"

namespace qotc {

// 指令号（与 bytecode.VMInstruction / vm_types.h 的 OpCode 同一套）。
enum VmOp : uint8_t {
    VM_NOP = 0,
    VM_PUSH_CONST = 1,
    VM_PUSH_VAR = 2,
    VM_STORE_VAR = 3,
    VM_STORE_CONST = 4,
    VM_POP = 5,
    VM_BINARY_OP = 10,
    VM_UNARY_OP = 11,
    VM_JUMP = 20,
    VM_JUMP_IF_FALSE = 21,
    VM_JUMP_IF_TRUE = 22,
    VM_CALL = 30,
    VM_CALL_METHOD = 31,
    VM_RETURN = 32,
    VM_CALL_STATIC = 33,
    VM_MAKE_ARRAY = 40,
    VM_MAKE_DICT = 41,
    VM_INDEX_GET = 42,
    VM_INDEX_SET = 43,
    VM_POP_STMT = 50,
    VM_STOP = 51,
    VM_BREAK = 52,
    VM_REQUIRE = 60,
    VM_ENV_NEW = 61,
    VM_MAKE_CLOSURE = 62,
    VM_CALL_VALUE = 63,
    VM_TRY_PUSH = 64,
    VM_TRY_POP = 65,
    VM_CATCH_BIND = 66,
    VM_THROW = 67,
    VM_FIELD_GET = 68,
    VM_FIELD_SET = 69,
    VM_CALL_OMETHOD = 70,
};

// PUSH_CONST 的 null 哨兵（bytecode.VMInstruction.NULL_MAGIC）。
constexpr int32_t VM_NULL_MAGIC = 0x4E554C4C;

constexpr uint32_t VM_GLOBAL_BIT = 0x40000000u;
constexpr uint32_t VM_UPVAL_BIT = 0x20000000u;

struct VmInstr {
    enum class ArgKind : uint8_t { None, Int, Str, IntPair, StrInt };
    uint8_t op = VM_NOP;
    ArgKind kind = ArgKind::None;
    int32_t i1 = 0;
    int32_t i2 = 0;
    std::string s;
};

struct VmCode;

struct VmConst {
    enum class Kind : uint8_t { None, Bool, Int, Double, String, Bytes, Code };
    Kind kind = Kind::None;
    bool b = false;
    int64_t i = 0;
    double d = 0.0;
    std::string s;  // String / Bytes
    std::shared_ptr<VmCode> code;
};

struct VmObjClass {
    std::string name;
    std::vector<std::string> fields;
    std::vector<std::pair<std::string, std::string>> methods;  // 名 → mangled
};

struct VmObjMeta {
    std::vector<VmObjClass> classes;
    std::unordered_map<std::string, int> fieldIds;   // 插入序由 nfields 递增保证
    std::unordered_map<std::string, int> methodIds;
    std::vector<std::string> fieldOrder;   // 首次出现序
    std::vector<std::string> methodOrder;
    int nfields = 0;
    int nmethods = 0;
};

struct VmCode {
    std::vector<VmInstr> instructions;
    std::vector<VmConst> constants;
    std::vector<std::string> varNames;
    std::vector<std::string> funcNames;
    std::vector<std::string> lineNumbers;  // 不参与序列化（占位）
    std::string sourceFile;
    std::unordered_set<std::string> localNames;
    bool isFunction = false;
    bool cloForm = false;
    std::vector<std::string> captured;
    std::unordered_map<std::string, int> capEnvIdx;
    bool hasObjMeta = false;
    VmObjMeta objmeta;

    std::unordered_map<std::string, int> varIndex;
    std::unordered_map<std::string, int> funcIndex;
    std::unordered_map<std::string, int> constIndex;
    // 【可鉴符】不参与序列化/bytecode 对拍，只供 qotc AOT 的 lower/Cgen 使用。
    std::unordered_map<std::string, NativeType> nativeVarTypes;
    struct NativeFuncSig {
        NativeType ret = NativeType::None;
        std::vector<NativeType> params;
    };
    std::unordered_map<std::string, NativeFuncSig> nativeFuncs;

    int internVar(const std::string& name);
    int internFunc(const std::string& name);
    int internConst(const VmConst& c);
    int addCodeConst(std::shared_ptr<VmCode> code);
};

class BytecodeCompiler {
  public:
    explicit BytecodeCompiler(Ast* ast) : ast_(ast) {}
    std::shared_ptr<VmCode> compileAst(uint32_t root, const std::string& sourceFile);
    bool aggressive() const;

  private:
    // 【F-REST】形参语法糖签名（顶层函数的可变参下标与必填个数）。
    struct ParamSugar {
        int restIdx = -1;
        int required = 0;
    };
    void collectParamSugar(uint32_t root);
    std::unordered_map<std::string, ParamSugar> sugar_;
    // 方法（obj->m）的可变参下标：鸭子类型下同名方法签名可能不同，
    // 出现分歧 → 记冲突且不打包（防止把实参塞进错误槽位）。
    std::unordered_map<std::string, int> methRest_;
    std::unordered_set<std::string> methRestConflict_;

    struct CaptureInfo {
        std::unordered_set<std::string> captured;
        std::unordered_set<std::string> freeNames;
        bool nested = false;
    };
    struct Frame {
        std::unordered_set<std::string> declared;
        std::unordered_set<std::string> funcs;
        std::unordered_map<std::string, int> envIdx;
        std::unordered_set<std::string> captured;
    };
    struct LoopInfo {
        int start = 0;
        int jumpOutPos = 0;
        std::vector<int> breakPositions;
        std::vector<int> continuePositions;
        // 【F-FINALLY】循环入口处的 finally 栈深度与 TRY_PUSH 深度：
        // stop/continue 只展开「在该循环内部建立的」finally 与异常帧。
        size_t finMark = 0;
        int tryDepthMark = 0;
    };
    struct ClassInfo {
        int cid = 0;
        std::vector<std::string> fields;
        std::unordered_map<std::string, std::string> methods;  // 名 → mangled
    };

    // 捕获分析
    void analyzeCaptures(uint32_t root);
    void scanScope(uint32_t nodeId, std::unordered_set<std::string>* declared,
                   std::unordered_set<std::string>* used, std::vector<uint32_t>* nested);
    // astcomopt 会把 if 折叠成「语句位上的嵌套 list」，Python 侧
    // _scan_scope 对 list 递归。这里给 Slot 级入口保持同一语义。
    void scanScopeSlot(const Slot& s, std::unordered_set<std::string>* declared,
                       std::unordered_set<std::string>* used, std::vector<uint32_t>* nested);
    void visitFuncNode(uint32_t nodeId, bool isLambda, bool isNested,
                       std::unordered_set<std::string>* escapedOut);

    // 编译
    void compileNode(uint32_t nodeId, VmCode* code, bool isLvalue = false);
    void compileList(uint32_t listId, VmCode* code);
    // Python `_compile_node(x)` 的 Slot 版：None（短 tuple 丢字段/字面 null
    // 被 astcomopt 抹成 None）→ PUSH_CONST None；标量 → 作为常量压栈。
    void compileValueSlot(const Slot& s, VmCode* code);
    // Python `if stmt:` 的真值判定（语句位跳过 falsy 项用）。
    bool truthySlot(const Slot& s) const;
    void compileLoop(VmCode* code, const Slot& condition, uint32_t bodyListId,
                     const Slot* incStmt);
    void compileForPlain(VmCode* code, const std::string& varName, const Slot& rangeExpr,
                         uint32_t bodyListId);
    void compileForRange(VmCode* code, const std::string& varName, uint32_t rangeNodeId,
                         uint32_t bodyListId);
    void compileForStepped(VmCode* code, const std::string& varName, uint32_t rangeNodeId,
                           uint32_t bodyListId);
    void compileMethodCallAsFunction(const Slot& node, VmCode* code, bool isStatement);
    int compileFuncValue(VmCode* code, const std::string& funcName,
                         const std::vector<std::string>& params, uint32_t bodyListId,
                         const std::unordered_set<std::string>& captured, bool nestedFlag,
                         bool cloForm = false, int* outerEnvOut = nullptr,
                         bool bodyIsNull = false);
    void compileClassDeclaration(uint32_t nodeId, VmCode* code);
    void compileArrayIndexForAssign(const Slot& node, VmCode* code);
    void compileArrayIndexChainForAssign(const Slot& node, VmCode* code);
    uint32_t rewriteThisNode(uint32_t nodeId, const std::string& thisVar);
    uint32_t rewriteThisList(uint32_t listId, const std::string& thisVar);
    CaptureInfo analyzeClassFunc(const std::string& mangled,
                                 const std::vector<std::string>& params,
                                 uint32_t bodyListId);
    Slot strListSlot(const std::vector<std::string>& items);

    int varOperand(VmCode* code, const std::string& name, bool declaring = false);

    // 【F-FINALLY】finally 的字节码降级（零新增 VM/LIR 指令：只用既有的
    // TRY_PUSH/TRY_POP/CATCH_BIND/THROW）。
    //   布局：var @thr=false; var @val=null;
    //         TRY_PUSH→A; body; TRY_POP; JMP→FIN;
    //       A[有 catch]：CATCH_BIND e; TRY_PUSH→EXC; cbody; TRY_POP; JMP→FIN;
    //       EXC：CATCH_BIND @val; @thr=true; JMP→FIN;
    //       FIN：finally 体；if(@thr) throw @val;
    //   finally 体只有**一份**（正常/异常两路汇合到 FIN）。
    struct PendingFinally {
        uint32_t bodyList = UINT32_MAX;
        int tryDepth = 0;
        std::string runName;  // 「finally 正在执行」标志槽（重入守卫）
    };
    std::vector<PendingFinally> finallyStack_;
    int tryDepth_ = 0;
    int finCounter_ = 0;
    int fretCounter_ = 0;
    void compileTryFinally(uint32_t nodeId, VmCode* code);
    int emitTryPush(VmCode* code);
    void emitTryPop(VmCode* code);
    int emitJumpPlaceholder(VmCode* code, uint8_t op = VM_JUMP);
    void emitFinallyForExit(VmCode* code, size_t mark);
    void emitBoolAssign(VmCode* code, const std::string& name, bool v);
    int internGlobal(const std::string& name);
    int objFieldId(const std::string& name);
    int objMethodId(const std::string& name);
    bool rangeIsStaticallyNumeric(const Slot& s) const;
    static double forStepValue(const Slot& stepExpr, Ast* ast);

    // 临时节点构造
    uint32_t mk(NodeKind k, std::initializer_list<Slot> fields);
    Slot strSlot(const std::string& s);
    Slot idSlot(const std::string& name);
    Slot argsSlot(std::initializer_list<Slot> items);

    Ast* ast_;
    std::unordered_map<uint32_t, CaptureInfo> captures_;

    std::unordered_map<std::string, int> globalIndex_;
    std::vector<std::string> globalNames_;

    std::unordered_map<std::string, ClassInfo> classes_;
    std::vector<std::string> objClassOrder_;  // 类声明序（Python dict 插入序）
    std::unordered_map<std::string, int> objFieldIds_;
    std::vector<std::string> objFieldOrder_;
    std::unordered_map<std::string, int> objMethodIds_;
    std::vector<std::string> objMethodOrder_;
    int objThisCounter_ = 0;

    std::vector<Frame> frames_;
    std::unordered_set<std::string> topVars_;
    std::vector<LoopInfo> loopStack_;
    int forCounter_ = 0;
    int ternCounter_ = 0;
    int lambdaCounter_ = 0;
};

// .qtc v2 序列化（与 index._write_qtc 逐字节一致）。
std::string serializeQtc(const std::shared_ptr<VmCode>& code, bool aggressive,
                         const std::string& sourceFile);

// index._can_aggressive_optimize 的等价实现。
bool canAggressiveOptimize(const std::shared_ptr<VmCode>& code);

}  // namespace qotc
