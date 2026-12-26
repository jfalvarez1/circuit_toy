/* Linked into the build that tools/affected.py makes, and into nothing else. The compiler has every branch of the
   program call __sanitizer_cov_trace_pc_guard() with a number of its own, and the first call notes where the branch
   is. When the program ends:
     COVER_RAN    the places that ran go to a file named after this, the program and the process, since one check may
                  start several programs. A place is counted from the start of the program
     COVER_ASK    the places in this file are looked up, and COVER_TABLE gets the source line of each */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>
#include <windows.h>
#include <dbghelp.h>

/* The marks the compiler puts around the numbers. The first is eight bytes long, and the numbers start behind it. */
extern uint32_t __sancov$TracePCGuardStart[], __sancov$TracePCGuardEnd[];
extern const char __ImageBase[];
int _SancovPcGuardUsed;     /* asked for by every object; the library that has it does no more */

static const char **ran;
static size_t branches;

void __sanitizer_cov_trace_pc_guard(uint32_t *number) {
    const uint32_t k = *number;
    if (k) ran[k - 1] = _ReturnAddress(), *number = 0;
}

static void look_up(const char *ask, const char *table) {
    HANDLE me = GetCurrentProcess();
    FILE *in = fopen(ask, "r"), *out = fopen(table, "w");
    unsigned long long place;
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    if (in && out && SymInitialize(me, NULL, TRUE))
        while (fscanf(in, "%llu", &place) == 1) {
            IMAGEHLP_LINE64 line = {sizeof line};
            DWORD off;
            /* the byte before, which is still in the call */
            BOOL found = SymGetLineFromAddr64(me, (DWORD64)(uintptr_t)__ImageBase + place - 1, &off, &line);
            fprintf(out, "%llu\t%s\t%lu\n", place, found ? line.FileName : "?", found ? line.LineNumber : 0);
        }
    if (in) fclose(in);
    if (out) fclose(out);
}

static void write_ran(void) {
    const char *to = getenv("COVER_RAN"), *ask = getenv("COVER_ASK"), *table = getenv("COVER_TABLE");
    char program[MAX_PATH], name[2 * MAX_PATH];
    if (to && *to && GetModuleFileNameA(NULL, program, sizeof program)) {
        char *base = strrchr(program, '\\'), *end = strrchr(program, '.');
        if (end) *end = 0;
        snprintf(name, sizeof name, "%s.%s.%lu", to, base ? base + 1 : program, GetCurrentProcessId());
        FILE *f = fopen(name, "w");
        if (f) {
            for (size_t k = 0; k < branches; k++)
                if (ran[k]) fprintf(f, "%llu\n", (unsigned long long)(ran[k] - __ImageBase));
            fclose(f);
        }
    }
    if (ask && *ask && table && *table) look_up(ask, table);
}

/* Called before main, by its place in the list of things to start. */
static int start_cover(void) {
    uint32_t *number = __sancov$TracePCGuardStart + 2;
    branches = (size_t)(__sancov$TracePCGuardEnd - number);
    ran = calloc(branches + 1, sizeof *ran);
    if (!ran) return 1;
    for (size_t k = 0; k < branches; k++) number[k] = (uint32_t)(k + 1);
    return atexit(write_ran);
}
#pragma section(".CRT$XIU", long, read)
__declspec(allocate(".CRT$XIU")) int (*const cover_starts)(void) = start_cover;
#pragma comment(linker, "/include:cover_starts")
