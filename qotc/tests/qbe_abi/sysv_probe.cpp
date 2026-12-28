// System V AMD64 DWARF .eh_frame probe: C++ exception and _Unwind_Backtrace
// must cross QBE-generated frames correctly.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unwind.h>

extern "C" int qbe_frame(int x);
extern "C" int qbe_walk(int x);

static int g_walk = 0;

static _Unwind_Reason_Code walkCb(struct _Unwind_Context*, void* p) {
    ++*static_cast<int*>(p);
    return _URC_NO_REASON;
}

extern "C" void qbe_cpp_walk(void) {
    g_walk = 0;
    _Unwind_Backtrace(walkCb, &g_walk);
}

extern "C" void qbe_cpp_throw(void) { throw 42; }

int main(int argc, char** argv) {
    (void)argc;
    const char* asmPath = argv[1] ? argv[1] : "";
    int caught = 0;
    try {
        qbe_frame(5);
    } catch (int e) {
        caught = e;
    }
    const bool excOk = caught == 42;
    printf("%s C++ exception crossed QBE frame\n", excOk ? "PASS" : "FAIL");
    qbe_walk(7);
    const bool btOk = g_walk >= 4;
    printf("%s backtrace crossed QBE frame (frames=%d)\n", btOk ? "PASS" : "FAIL", g_walk);
    // Confirm the assembly actually carries DWARF CFI directives.
    FILE* f = asmPath && *asmPath ? std::fopen(asmPath, "rb") : nullptr;
    bool hasCfi = false;
    if (f) {
        char buf[1 << 16];
        size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        buf[n] = 0;
        std::fclose(f);
        hasCfi = std::string(buf).find(".cfi_startproc") != std::string::npos &&
                 std::string(buf).find(".cfi_endproc") != std::string::npos &&
                 std::string(buf).find(".cfi_def_cfa_offset") != std::string::npos;
    }
    printf("%s DWARF CFI directives present\n", hasCfi ? "PASS" : "FAIL");
    return (excOk && btOk && hasCfi) ? 0 : 1;
}
