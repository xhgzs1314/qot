// Win64 SEH probe: C++ exception must unwind through QBE frames that carry
// .seh_proc/.seh_pushreg/.seh_setframe/.seh_stackalloc/.seh_endprologue,
// and RtlCaptureStackBackTrace must walk through a QBE frame.
#include <windows.h>
#include <stdio.h>
#include <string.h>

extern "C" long long qbe_throw(long long a);
extern "C" long long qbe_stack(int depth, long long out);

struct Capture {
    void *frames[32];
    unsigned count;
};

extern "C" int throw_helper(void) {
    throw 42;
}

extern "C" long long stack_capture(Capture *c) {
    void *frames[32] = {0};
    USHORT n = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
    if (c) {
        memcpy(c->frames, frames, sizeof frames);
        c->count = n;
    }
    return n;
}

int main(int argc, char **argv) {
    const char *asm_path = argc > 1 ? argv[1] : nullptr;
    int failed = 0;

    // 1) SEH metadata text checks on the generated assembly.
    if (asm_path) {
        FILE *f = fopen(asm_path, "rb");
        if (!f) {
            printf("FAIL cannot open %s\n", asm_path);
            return 1;
        }
        static char buf[1 << 20];
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n] = 0;
        const char *need[] = {
            ".seh_proc qbe_throw",
            ".seh_pushreg %rbp",
            ".seh_setframe %rbp, 0",
            ".seh_stackalloc",
            ".seh_endprologue",
            ".seh_endproc",
            ".seh_proc qbe_stack",
        };
        for (const char *s : need) {
            if (!strstr(buf, s)) {
                printf("FAIL missing directive: %s\n", s);
                failed++;
            }
        }
    }

    // 2) C++ exception crossing a QBE frame.
    int caught = 0;
    try {
        qbe_throw(7);
    } catch (int v) {
        caught = (v == 42);
    } catch (...) {
        caught = 0;
    }
    if (!caught) {
        printf("FAIL C++ exception did not unwind through QBE frame correctly\n");
        failed++;
    } else {
        printf("PASS C++ exception crossed QBE frame\n");
    }

    // 3) Stack backtrace crosses a QBE frame.
    Capture cap;
    memset(&cap, 0, sizeof cap);
    long long n = qbe_stack(1, (long long)(intptr_t)&cap);
    if (n < 4 || cap.count < 4) {
        printf("FAIL stack backtrace too short: n=%lld count=%u\n", n, cap.count);
        failed++;
    } else {
        printf("PASS stack backtrace crossed QBE frame (frames=%u)\n", cap.count);
    }

    if (failed == 0)
        printf("PASS seh probe\n");
    return failed ? 1 : 0;
}
