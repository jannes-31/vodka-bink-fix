/* Runs the real Bink 2 bit reader (Bink2Scarlett.dll+0x14f70, the function
 * that crashes at +0x14f88) from vodka's own cached copy of the DLL, on
 * memory shaped like vodka's streaming arena, with vodka-bink-fix loaded.
 * Also checks the order of exception handlers the mod relies on. */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>

typedef struct {
    uint32_t bitbuf;     /* +0x00 */
    uint32_t pad0;
    uint8_t *ptr;        /* +0x08 */
    uint32_t bitsleft;   /* +0x10 */
    uint32_t pad1;
} Reader;
typedef unsigned char (*peek_t)(Reader *, unsigned char *);

static volatile LONG last_hits;   /* handler registered last-in-line, like vodka's crash reporter */
static volatile LONG first_hits;  /* handler registered first-in-line after the mod, like vodka's own */
static BYTE *vodka_region;        /* the region the "vodka" handler owns */

static LONG CALLBACK last_in_line(PEXCEPTION_POINTERS info) {
    EXCEPTION_RECORD *r = info->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&last_hits);
    VirtualAlloc((LPVOID)(r->ExceptionInformation[1] & ~(ULONG_PTR)0xfff), 0x1000, MEM_COMMIT, PAGE_READWRITE);
    return EXCEPTION_CONTINUE_EXECUTION;
}

/* Like vodka's own handlers (added later, first in line): serves only its region. */
static LONG CALLBACK vodka_like(PEXCEPTION_POINTERS info) {
    EXCEPTION_RECORD *r = info->ExceptionRecord;
    ULONG_PTR at;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    at = r->ExceptionInformation[1];
    if (!vodka_region || at < (ULONG_PTR)vodka_region || at >= (ULONG_PTR)vodka_region + (1 << 20))
        return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&first_hits);
    VirtualAlloc((LPVOID)(at & ~(ULONG_PTR)0xfff), 0x1000, MEM_COMMIT, PAGE_READWRITE);
    return EXCEPTION_CONTINUE_EXECUTION;
}

static int failures;
static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

static BYTE *arena(SIZE_T n) {
    /* vodka's arena: MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE */
    return VirtualAlloc(NULL, n, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
}

int main(void) {
    check(LoadLibraryW(L"vodka-bink-fix.dll") != NULL, "mod loads");
    AddVectoredExceptionHandler(0, last_in_line);
    HMODULE bink = LoadLibraryW(L"larp-image-cb71456919aada87.dll");
    check(bink != NULL, "vodka's cached Bink image loads (no imports, no entry point)");
    if (!bink) return 1;
    check(GetProcAddress(bink, "BinkDoFrame") && GetProcAddress(bink, "BinkOpen"), "it exports BinkDoFrame and BinkOpen");
    peek_t peek = (peek_t)((BYTE *)bink + 0x14f70);
    const BYTE expect[] = {0x48, 0x83, 0xec, 0x08};   /* sub rsp, 8 */
    check(!memcmp((BYTE *)bink + 0x14f70, expect, 4), "Bink+0x14f70 is the bit reader's first instruction");

    /* 1. The crash: the reader's next dword lies in arena memory that was
     *    handed back (reserved, nothing committed anywhere near). */
    BYTE *a = arena(16 << 20);
    Reader r = {0, 0, a + 0xa1090, 0, 0};
    unsigned char mtf[3] = {0x11, 0x22, 0x33};
    LONG before = last_hits;
    unsigned char got = peek(&r, mtf);
    check(last_hits == before, "1: fault at Bink+0x14f88 on returned arena memory is absorbed by the mod");
    check(got == 0x33 && r.ptr == a + 0xa1094 && r.bitsleft == 29 && r.bitbuf == 0,
          "1: Bink's reader finishes normally (reads zeros, advances 4 bytes)");
    check(mtf[0] == 0x11 && mtf[1] == 0x33 && mtf[2] == 0x22, "1: Bink's own state updated as the code intends");

    /* 2. Normal operation: real data, committed: the mod stays out of it. */
    BYTE *b = arena(1 << 20);
    VirtualAlloc(b, 0x1000, MEM_COMMIT, PAGE_READWRITE);
    *(uint32_t *)(b + 0x100) = 0x00000001;   /* lowest bit set: the first branch */
    Reader r2 = {0, 0, b + 0x100, 0, 0};
    unsigned char mtf2[3] = {0x44, 0x55, 0x66};
    before = last_hits;
    got = peek(&r2, mtf2);
    check(got == 0x44 && last_hits == before, "2: on committed data Bink runs untouched");

    /* 3. Order of handlers: a handler added after the mod, first in line
     *    (as vodka adds its own), still gets its own faults first. */
    vodka_region = arena(1 << 20);
    AddVectoredExceptionHandler(1, vodka_like);
    Reader r3 = {0, 0, vodka_region + 0x2000, 0, 0};
    unsigned char mtf3[3] = {1, 2, 3};
    HANDLE log = CreateFileW(L"vodka-bink-fix.log", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD size_before = GetFileSize(log, NULL);
    CloseHandle(log);
    before = last_hits;
    peek(&r3, mtf3);
    log = CreateFileW(L"vodka-bink-fix.log", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD size_after = GetFileSize(log, NULL);
    CloseHandle(log);
    check(first_hits == 1 && last_hits == before && size_after == size_before,
          "3: vodka's own handlers still run before the mod (the mod never saw that fault)");

    /* 4. And a fault outside vodka's region still reaches the mod. */
    BYTE *d = arena(1 << 20);
    Reader r4 = {0, 0, d + 0x1090, 0, 0};
    unsigned char mtf4[3] = {7, 8, 9};
    before = last_hits;
    got = peek(&r4, mtf4);
    check(got == 9 && first_hits == 1 && last_hits == before, "4: other faults pass vodka's handler and reach the mod");

    printf("\n%d failure(s)\n", failures);
    return failures;
}
