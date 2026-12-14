/* Exercises vodka-bink-fix.dll under the same conditions as the crash, with
 * larp-image-test.dll (fake_bink.c) standing in for Bink. */
#include <windows.h>
#include <stdio.h>

typedef unsigned (*read32_t)(volatile unsigned *);
typedef void (*write32_t)(volatile unsigned *, unsigned);

static volatile LONG fallback_hits;

/* Last in line, like vodka's crash reporter: counts what the mod passed on
 * and commits the page so the test can go on. */
static LONG CALLBACK fallback(PEXCEPTION_POINTERS info) {
    EXCEPTION_RECORD *r = info->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&fallback_hits);
    VirtualAlloc((LPVOID)(r->ExceptionInformation[1] & ~(ULONG_PTR)0xfff), 0x1000, MEM_COMMIT, PAGE_READWRITE);
    return EXCEPTION_CONTINUE_EXECUTION;
}

__attribute__((noinline)) static unsigned own_read(volatile unsigned *p) { return *p; }

static BYTE *reserve(void) { return VirtualAlloc(NULL, 4 << 20, MEM_RESERVE, PAGE_READWRITE); }
static void commit(BYTE *at) { VirtualAlloc(at, 0x1000, MEM_COMMIT, PAGE_READWRITE); }
static const char *state(BYTE *at) {
    MEMORY_BASIC_INFORMATION m;
    VirtualQuery(at, &m, sizeof m);
    return m.State == MEM_COMMIT ? "committed" : m.State == MEM_RESERVE ? "reserved" : "free";
}

static DWORD WINAPI late_commit(LPVOID at) {
    Sleep(40);
    commit((BYTE *)at);
    return 0;
}

static int failures;
static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

int main(void) {
    HMODULE fix = LoadLibraryW(L"vodka-bink-fix.dll");
    check(fix != NULL, "mod loads");
    AddVectoredExceptionHandler(0, fallback);
    HMODULE bink = LoadLibraryW(L"larp-image-test.dll");
    read32_t read32 = (read32_t)GetProcAddress(bink, "read32");
    write32_t write32 = (write32_t)GetProcAddress(bink, "write32");
    check(read32 && write32, "fake Bink loads");

    /* A: the crash itself: committed buffer page, read 0x90 into the next. */
    BYTE *a = reserve();
    commit(a + 0xa0000);
    a[0xa0000] = 0x55;
    LONG before = fallback_hits;
    unsigned v = read32((volatile unsigned *)(a + 0xa1090));
    check(v == 0 && fallback_hits == before, "A: Bink overread past committed page is absorbed (reads 0)");
    check(!lstrcmpA(state(a + 0xa1000), "committed"), "A: only that page got committed");
    check(!lstrcmpA(state(a + 0xa2000), "reserved"), "A: the page after it stays reserved");
    check(a[0xa0000] == 0x55, "A: the buffer's own data is untouched");

    /* B: the real crash: a read of streaming memory already handed back
     * (nothing committed anywhere near): absorbed with a zero page. */
    BYTE *b = reserve();
    before = fallback_hits;
    v = read32((volatile unsigned *)(b + 0x1090));
    check(v == 0 && fallback_hits == before, "B: read of returned memory with nothing committed nearby is absorbed");

    /* B2: a WRITE with nothing committed nearby: passed on, not absorbed. */
    BYTE *b2 = reserve();
    before = fallback_hits;
    DWORD t0 = GetTickCount();
    write32((volatile unsigned *)(b2 + 0x1090), 1);
    DWORD took = GetTickCount() - t0;
    check(fallback_hits == before + 1, "B2: write with no committed memory nearby is NOT handled");
    printf("      (B2 waited %lu ms before passing it on)\n", (unsigned long)took);

    /* C: the same overread from code that is not Bink's: left alone. */
    BYTE *c = reserve();
    commit(c);
    before = fallback_hits;
    t0 = GetTickCount();
    own_read((volatile unsigned *)(c + 0x1090));
    took = GetTickCount() - t0;
    check(fallback_hits == before + 1 && took < 100, "C: non-Bink code is ignored, immediately");

    /* D: a page mapped back a moment later (vodka remapping a view). */
    BYTE *d = reserve();
    before = fallback_hits;
    HANDLE th = CreateThread(NULL, 0, late_commit, d + 0x1000, 0, NULL);
    v = read32((volatile unsigned *)(d + 0x1090));
    WaitForSingleObject(th, INFINITE);
    check(fallback_hits == before && v == 0, "D: a page that comes back within 250 ms is waited for");

    /* E: a write past the end, same rule. */
    BYTE *e = reserve();
    commit(e);
    before = fallback_hits;
    write32((volatile unsigned *)(e + 0x1ff0), 7);
    check(fallback_hits == before && *(volatile unsigned *)(e + 0x1ff0) == 7, "E: write past committed page is absorbed");

    /* G: a read off the end of one allocation into the next reservation. */
    BYTE *g = reserve();
    VirtualFree(g, 0, MEM_RELEASE);
    BYTE *g1 = VirtualAlloc(g, 1 << 20, MEM_RESERVE, PAGE_READWRITE);
    BYTE *g2 = VirtualAlloc(g + (1 << 20), 1 << 20, MEM_RESERVE, PAGE_READWRITE);
    if (g1 == g && g2 == g + (1 << 20)) {
        commit(g1 + (1 << 20) - 0x1000);
        before = fallback_hits;
        v = read32((volatile unsigned *)(g2 + 0x90));
        check(fallback_hits == before && v == 0, "G: read off the end of an allocation into the next is absorbed");
    } else {
        printf("SKIP  G: could not place two adjacent reservations\n");
    }

    /* H: a write next to memory vodka has made read-only (one of its write
     * guards): the new page must still be writable. */
    BYTE *h = reserve();
    commit(h);
    DWORD old;
    VirtualProtect(h, 0x1000, PAGE_READONLY, &old);
    before = fallback_hits;
    write32((volatile unsigned *)(h + 0x1ff0), 5);
    write32((volatile unsigned *)(h + 0x1ff4), 6);
    check(fallback_hits == before && *(volatile unsigned *)(h + 0x1ff0) == 5 && *(volatile unsigned *)(h + 0x1ff4) == 6,
          "H: page committed next to a read-only (guarded) page is read-write");

    /* D2: a WRITE to a page that comes back within 250 ms is waited for. */
    BYTE *d2 = reserve();
    before = fallback_hits;
    th = CreateThread(NULL, 0, late_commit, d2 + 0x1000, 0, NULL);
    write32((volatile unsigned *)(d2 + 0x1090), 3);
    WaitForSingleObject(th, INFINITE);
    check(fallback_hits == before && *(volatile unsigned *)(d2 + 0x1090) == 3, "D2: a write to a page that comes back is waited for");

    printf("\n%d failure(s)\n", failures);
    return failures;
}
