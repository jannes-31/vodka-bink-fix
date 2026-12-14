/*
 * vodka-bink-fix: a vodka mod for the crash in the game's Bink 2 video
 * decoder ("Crash (0xC0000005 inside game code)", faulting at
 * larp-image-cb71456919aada87.dll+0x14f88 = Bink2Scarlett.dll+0x14f88 on an
 * address that is "reserved, never committed").
 *
 * Copyright (c) 2026 jannes-31
 * SPDX-License-Identifier: MIT
 *
 * Bink's decoder thread reads video data from vodka's streaming arena (a
 * 16 GiB reservation that vodka commits where the game's streaming
 * allocator hands memory out). The pages it reads are not committed at
 * that moment, most likely because the block was already handed back and
 * vodka decommitted it, where the console still has it mapped. The read
 * faults and vodka stops the game.
 *
 * The mod installs a vectored exception handler that runs only for access
 * violations raised by Bink's own code on a reserved (uncommitted) page:
 *
 *  1. It commits that one 4 KiB page (zero-filled) and lets the instruction
 *     run again: for a read, any reserved private page; for a write, only
 *     one next to committed memory of the same reservation (within the
 *     same 2 MiB block, the console's largest page).
 *  2. Otherwise it waits up to 250 ms for the page to become committed
 *     (vodka briefly unmaps views while it changes them) and lets the
 *     instruction run again if it does.
 *  3. Anything else is passed on untouched, so vodka reports the crash
 *     exactly as before.
 *
 * At most 4096 pages (16 MiB) are ever committed by the mod; past that it
 * stops acting. Every action is written to vodka-bink-fix.log next to the
 * DLL. Set VODKA_BINKFIX_ANY=1 to apply the same rule to every title
 * module instead of Bink only.
 *
 * On PCs with more than 16 GiB of RAM the mod also sets LARP_ARENA_KEEP to
 * 4096 (MB of handed-back streaming memory vodka keeps committed, 256 by
 * default) unless it is set already. vodka reads it the first time it
 * hands memory back, after mods load; it does not affect the pipeline
 * cache.
 *
 * No C runtime: kernel32 only.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define FIX_VERSION "1.3.0"
#define ARENA_KEEP_MB L"4096"   /* LARP_ARENA_KEEP the mod sets when the user has not */
#define KEEP_MIN_RAM_BYTES (16ull << 30) /* vodka's own small-PC threshold */
#define PAGE_BYTES 0x1000ull
#define BLOCK_BYTES 0x200000ull        /* 2 MiB */
#define MAX_COMMITTED_PAGES 4096        /* 16 MiB */
#define MAX_LOG_LINES 200
#define WAIT_MS 250

static WCHAR g_log_path[MAX_PATH];
static volatile LONG g_pages_committed;
static volatile LONG g_waits_ok;
static volatile LONG g_log_lines;
static volatile LONG g_gave_up;
static volatile ULONG_PTR g_bink_base;
static volatile ULONG_PTR g_bink_end;
static int g_any_title_module;

/* The compiler may emit calls to these even without a C runtime. */
void *memset(void *d, int c, size_t n) {
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++;
    return d;
}

/* ---- tiny text output ------------------------------------------------ */

typedef struct {
    char buf[768];
    int n;
} Line;

static void put_s(Line *l, const char *s) {
    while (*s && l->n < (int)sizeof(l->buf) - 2) l->buf[l->n++] = *s++;
}
static void put_ws(Line *l, const WCHAR *s) {
    while (*s && l->n < (int)sizeof(l->buf) - 2) {
        l->buf[l->n++] = (*s < 128) ? (char)*s : '?';
        s++;
    }
}
static void put_hex(Line *l, ULONG64 v) {
    char t[16];
    int k = 0;
    do {
        t[k++] = "0123456789abcdef"[v & 15];
        v >>= 4;
    } while (v && k < 16);
    put_s(l, "0x");
    while (k && l->n < (int)sizeof(l->buf) - 2) l->buf[l->n++] = t[--k];
}
static void put_dec(Line *l, ULONG64 v) {
    char t[20];
    int k = 0;
    do {
        t[k++] = (char)('0' + v % 10);
        v /= 10;
    } while (v && k < 20);
    while (k && l->n < (int)sizeof(l->buf) - 2) l->buf[l->n++] = t[--k];
}
static void put_2(Line *l, int v) {
    if (l->n < (int)sizeof(l->buf) - 3) {
        l->buf[l->n++] = (char)('0' + v / 10 % 10);
        l->buf[l->n++] = (char)('0' + v % 10);
    }
}
static void line_start(Line *l) {
    SYSTEMTIME t;
    l->n = 0;
    GetLocalTime(&t);
    put_s(l, "[");
    put_dec(l, t.wYear);
    put_s(l, "-");
    put_2(l, t.wMonth);
    put_s(l, "-");
    put_2(l, t.wDay);
    put_s(l, " ");
    put_2(l, t.wHour);
    put_s(l, ":");
    put_2(l, t.wMinute);
    put_s(l, ":");
    put_2(l, t.wSecond);
    put_s(l, "] ");
}
static void line_end(Line *l, int always) {
    HANDLE h;
    DWORD written;
    if (!always && InterlockedIncrement(&g_log_lines) > MAX_LOG_LINES) return;
    l->buf[l->n++] = '\r';
    l->buf[l->n++] = '\n';
    h = CreateFileW(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, l->buf, (DWORD)l->n, &written, NULL);
        CloseHandle(h);
    }
}

static const char *state_name(DWORD s) {
    switch (s) {
    case MEM_COMMIT: return "committed";
    case MEM_RESERVE: return "reserved";
    case MEM_FREE: return "free";
    default: return "?";
    }
}
static const char *type_name(DWORD t) {
    switch (t) {
    case MEM_PRIVATE: return "private";
    case MEM_MAPPED: return "mapped";
    case MEM_IMAGE: return "image";
    case 0: return "none";
    default: return "?";
    }
}

static void put_region(Line *l, const MEMORY_BASIC_INFORMATION *m) {
    put_s(l, state_name(m->State));
    put_s(l, "/");
    put_s(l, type_name(m->Type));
    put_s(l, " region ");
    put_hex(l, (ULONG_PTR)m->BaseAddress);
    put_s(l, "+");
    put_hex(l, m->RegionSize);
    put_s(l, " of allocation ");
    put_hex(l, (ULONG_PTR)m->AllocationBase);
    put_s(l, " (allocation protect ");
    put_hex(l, m->AllocationProtect);
    put_s(l, ", protect ");
    put_hex(l, m->Protect);
    put_s(l, ")");
}

/* module+rva of an address, like vodka's own crash lines */
static void put_where(Line *l, ULONG_PTR at) {
    HMODULE m = NULL;
    WCHAR path[MAX_PATH];
    DWORD n;
    const WCHAR *name;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)at, &m) &&
        (n = GetModuleFileNameW(m, path, MAX_PATH)) != 0 && n < MAX_PATH) {
        path[n] = 0;
        name = path;
        for (const WCHAR *p = path; *p; p++)
            if (*p == L'\\' || *p == L'/') name = p + 1;
        put_ws(l, name);
        put_s(l, "+");
        put_hex(l, at - (ULONG_PTR)m);
    } else {
        put_hex(l, at);
    }
}

/* ---- which code we act for ------------------------------------------- */

static ULONG_PTR image_end(HMODULE m) {
    const IMAGE_DOS_HEADER *d = (const IMAGE_DOS_HEADER *)m;
    const IMAGE_NT_HEADERS64 *nt;
    if (d->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (const IMAGE_NT_HEADERS64 *)((const BYTE *)m + d->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return (ULONG_PTR)m + nt->OptionalHeader.SizeOfImage;
}

static int starts_with_ci(const WCHAR *s, const WCHAR *prefix) {
    for (; *prefix; s++, prefix++) {
        WCHAR a = *s, b = *prefix;
        if (a >= L'A' && a <= L'Z') a = (WCHAR)(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = (WCHAR)(b - L'A' + L'a');
        if (a != b) return 0;
    }
    return 1;
}

/* Whether the faulting code is Bink's (by its exports, so a new build of
 * the DLL with another hash is still recognised), or, with
 * VODKA_BINKFIX_ANY=1, any title image vodka loaded. */
static int ours_to_handle(ULONG_PTR rip) {
    HMODULE m = NULL;
    ULONG_PTR base = g_bink_base, end = g_bink_end;
    if (base && rip >= base && rip < end) return 1;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)rip, &m))
        return 0;
    if (GetProcAddress(m, "BinkDoFrame") && GetProcAddress(m, "BinkOpen")) {
        ULONG_PTR e = image_end(m);
        if (e) {
            g_bink_end = e;
            g_bink_base = (ULONG_PTR)m;
        }
        return 1;
    }
    if (g_any_title_module) {
        WCHAR path[MAX_PATH];
        DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
        const WCHAR *name = path;
        if (n == 0 || n >= MAX_PATH) return 0;
        path[n] = 0;
        for (const WCHAR *p = path; *p; p++)
            if (*p == L'\\' || *p == L'/') name = p + 1;
        return starts_with_ci(name, L"larp-image-");
    }
    return 0;
}

/* ---- the handler ----------------------------------------------------- */

static int readable(const MEMORY_BASIC_INFORMATION *m, int write) {
    DWORD p = m->Protect & 0xff;
    if (m->State != MEM_COMMIT || (m->Protect & PAGE_GUARD)) return 0;
    if (write) return p == PAGE_READWRITE || p == PAGE_EXECUTE_READWRITE;
    return p == PAGE_READWRITE || p == PAGE_EXECUTE_READWRITE || p == PAGE_READONLY || p == PAGE_EXECUTE_READ ||
           p == PAGE_WRITECOPY || p == PAGE_EXECUTE_WRITECOPY;
}

/* A committed page of the same allocation within the 2 MiB block around
 * `page`: its protection, or 0 if there is none. */
static DWORD committed_neighbour(ULONG_PTR page, ULONG_PTR allocation) {
    ULONG_PTR at = page & ~(ULONG_PTR)(BLOCK_BYTES - 1);
    ULONG_PTR end = at + BLOCK_BYTES;
    MEMORY_BASIC_INFORMATION m;
    int steps = 0;
    if (at < allocation) at = allocation;
    while (at < end && steps++ < 512) {
        if (VirtualQuery((LPCVOID)at, &m, sizeof m) == 0) break;
        if ((ULONG_PTR)m.AllocationBase == allocation && m.State == MEM_COMMIT && !(m.Protect & PAGE_GUARD) &&
            (m.Protect & 0xff) != PAGE_NOACCESS)
            return m.Protect;
        if (m.RegionSize == 0) break;
        at = (ULONG_PTR)m.BaseAddress + m.RegionSize;
    }
    return 0;
}

/* The size of the allocation at `allocation` and how much of it is
 * committed: tells vodka's streaming arena (committed where handed out)
 * from its never-backed ranges (nothing committed), for the log. */
static void put_allocation(Line *l, ULONG_PTR allocation) {
    ULONG_PTR at = allocation;
    MEMORY_BASIC_INFORMATION m;
    ULONG64 size = 0, committed = 0;
    int steps = 0;
    while (steps++ < 200000) {
        if (VirtualQuery((LPCVOID)at, &m, sizeof m) == 0) break;
        if ((ULONG_PTR)m.AllocationBase != allocation || m.State == MEM_FREE || m.RegionSize == 0) break;
        size += m.RegionSize;
        if (m.State == MEM_COMMIT) committed += m.RegionSize;
        at = (ULONG_PTR)m.BaseAddress + m.RegionSize;
    }
    put_s(l, "Allocation ");
    put_hex(l, allocation);
    put_s(l, ": ");
    put_dec(l, size >> 20);
    put_s(l, " MiB reserved, ");
    put_dec(l, committed >> 20);
    put_s(l, " MiB of it committed.");
}

/* The protection of the page right before `page` if it is committed and
 * accessible, else 0. */
static DWORD committed_before(ULONG_PTR page) {
    MEMORY_BASIC_INFORMATION m;
    if (page < PAGE_BYTES) return 0;
    if (VirtualQuery((LPCVOID)(page - PAGE_BYTES), &m, sizeof m) == 0) return 0;
    if (m.State != MEM_COMMIT || (m.Protect & PAGE_GUARD) || (m.Protect & 0xff) == PAGE_NOACCESS) return 0;
    return m.Protect;
}

static LONG CALLBACK on_fault(PEXCEPTION_POINTERS info) {
    const EXCEPTION_RECORD *r = info->ExceptionRecord;
    ULONG_PTR what, at, page, rip;
    MEMORY_BASIC_INFORMATION m;
    Line l;
    DWORD prot;
    DWORD commit_error = 0;

    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    what = r->ExceptionInformation[0];
    at = r->ExceptionInformation[1];
    if (what > 1) return EXCEPTION_CONTINUE_SEARCH; /* reads and writes only */
    if (VirtualQuery((LPCVOID)at, &m, sizeof m) == 0 || m.State != MEM_RESERVE) return EXCEPTION_CONTINUE_SEARCH;
    rip = (ULONG_PTR)r->ExceptionAddress;
    if (!ours_to_handle(rip)) return EXCEPTION_CONTINUE_SEARCH;

    page = at & ~(ULONG_PTR)(PAGE_BYTES - 1);

    /* 1. Give the decoder a page where the console would have had one:
     *    - a page of a reservation with committed memory in the same 2 MiB
     *      block, or right after committed memory (a read off the end of a
     *      buffer), for reads and writes;
     *    - for a read, any reserved page: memory the streaming allocator
     *      already took back from under Bink's decoder thread. A zero page
     *      cannot corrupt anything, and whoever commits the page later gets
     *      it as it is (zeros). */
    /* Always read-write, as vodka commits title memory: a neighbour's
     * protection may be one of vodka's temporary write guards (read-only),
     * which would make a later write to this page fault. */
    prot = 0;
    if (m.Type == MEM_PRIVATE && g_pages_committed < MAX_COMMITTED_PAGES &&
        (what == 0 || committed_neighbour(page, (ULONG_PTR)m.AllocationBase) || committed_before(page)))
        prot = PAGE_READWRITE;
    if (prot) {
        DWORD use = prot;
        LPVOID done = VirtualAlloc((LPVOID)page, PAGE_BYTES, MEM_COMMIT, use);
        if (!done) commit_error = GetLastError();
        if (done) {
            LONG n = InterlockedIncrement(&g_pages_committed);
            line_start(&l);
            put_s(&l, what ? "write at " : "read at ");
            put_hex(&l, at);
            put_s(&l, " by ");
            put_where(&l, rip);
            put_s(&l, ": ");
            put_region(&l, &m);
            put_s(&l, " -> committed the page (protect ");
            put_hex(&l, use);
            put_s(&l, "), game continues [page #");
            put_dec(&l, (ULONG64)n);
            put_s(&l, "]");
            if (n <= 3) {
                put_s(&l, " ");
                put_allocation(&l, (ULONG_PTR)m.AllocationBase);
            }
            line_end(&l, 0);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }

    /* 2. Possibly a view vodka is remapping this moment: wait for it. */
    for (int waited = 0; waited < WAIT_MS; waited++) {
        MEMORY_BASIC_INFORMATION now;
        Sleep(1);
        if (VirtualQuery((LPCVOID)at, &now, sizeof now) != 0 && readable(&now, what == 1)) {
            LONG n = InterlockedIncrement(&g_waits_ok);
            line_start(&l);
            put_s(&l, what ? "write at " : "read at ");
            put_hex(&l, at);
            put_s(&l, " by ");
            put_where(&l, rip);
            put_s(&l, ": ");
            put_region(&l, &m);
            put_s(&l, " -> mapped again after ");
            put_dec(&l, (ULONG64)(waited + 1));
            put_s(&l, " ms, game continues [wait #");
            put_dec(&l, (ULONG64)n);
            put_s(&l, "]");
            line_end(&l, 0);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }

    /* 3. Not something the mod can make safe: leave it to vodka. */
    InterlockedIncrement(&g_gave_up);
    line_start(&l);
    put_s(&l, what ? "write at " : "read at ");
    put_hex(&l, at);
    put_s(&l, " by ");
    put_where(&l, rip);
    put_s(&l, ": ");
    put_region(&l, &m);
    put_s(&l, " -> NOT handled (");
    if (m.Type != MEM_PRIVATE)
        put_s(&l, "not private memory");
    else if (g_pages_committed >= MAX_COMMITTED_PAGES)
        put_s(&l, "page limit reached");
    else if (commit_error) {
        put_s(&l, "Windows refused the commit, error ");
        put_dec(&l, commit_error);
    } else
        put_s(&l, "a write with no committed memory nearby");
    put_s(&l, "); vodka will report the crash. Pages committed so far: ");
    put_dec(&l, (ULONG64)g_pages_committed);
    put_s(&l, ". ");
    put_allocation(&l, (ULONG_PTR)m.AllocationBase);
    line_end(&l, 1);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* ---- entry ----------------------------------------------------------- */

BOOL WINAPI DllMainCRTStartup(HINSTANCE self, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        WCHAR flag[8];
        DWORD n;
        Line l;
        DisableThreadLibraryCalls(self);
        n = GetModuleFileNameW(self, g_log_path, MAX_PATH - 8);
        if (n == 0 || n >= MAX_PATH - 8) {
            g_log_path[0] = 0;
        } else {
            /* ...\vodka-bink-fix.dll -> ...\vodka-bink-fix.log */
            DWORD dot = n;
            for (DWORD i = n; i > 0; i--) {
                if (g_log_path[i - 1] == L'.') {
                    dot = i - 1;
                    break;
                }
                if (g_log_path[i - 1] == L'\\') break;
            }
            g_log_path[dot] = L'.';
            g_log_path[dot + 1] = L'l';
            g_log_path[dot + 2] = L'o';
            g_log_path[dot + 3] = L'g';
            g_log_path[dot + 4] = 0;
        }
        n = GetEnvironmentVariableW(L"VODKA_BINKFIX_ANY", flag, 8);
        g_any_title_module = (n == 1 && flag[0] == L'1');
        AddVectoredExceptionHandler(1, on_fault);
        line_start(&l);
        put_s(&l, "vodka-bink-fix " FIX_VERSION " loaded; acting for ");
        put_s(&l, g_any_title_module ? "every title module" : "Bink only");
        line_end(&l, 1);

        /* Streaming memory the game hands back stays committed on the
         * console until the unmap runs on its copy queue, so a decoder
         * thread that is still reading it reads the old bytes. vodka gives
         * such pages back to Windows at once when its keep allowance
         * (LARP_ARENA_KEEP) is full. A larger allowance keeps more of them.
         * vodka reads the variable the first time it returns a page, after
         * mods load. On PCs with 16 GiB of RAM or less vodka keeps only
         * 64 MB on purpose, to leave room for streaming, so the mod leaves
         * the setting alone there. (This alone did not stop the crash in
         * testing; the handler above is what does.) */
        {
            WCHAR keep[32];
            DWORD k = GetEnvironmentVariableW(L"LARP_ARENA_KEEP", keep, 32);
            MEMORYSTATUSEX ram;
            int big = 0;
            ram.dwLength = sizeof ram;
            if (GlobalMemoryStatusEx(&ram)) big = ram.ullTotalPhys > KEEP_MIN_RAM_BYTES;
            line_start(&l);
            if (k != 0) {
                put_s(&l, "LARP_ARENA_KEEP is already set: ");
                if (k < 32) put_ws(&l, keep);
                put_s(&l, " (left as it is)");
            } else if (big) {
                SetEnvironmentVariableW(L"LARP_ARENA_KEEP", ARENA_KEEP_MB);
                put_s(&l, "set LARP_ARENA_KEEP=");
                put_ws(&l, ARENA_KEEP_MB);
                put_s(&l, " (MB of returned streaming memory vodka keeps committed; its default here is 256)");
            } else {
                put_s(&l, "LARP_ARENA_KEEP left to vodka: this PC has ");
                put_dec(&l, ram.ullTotalPhys >> 20);
                put_s(&l, " MiB of RAM (16 GiB or less, where vodka keeps 64 MB on purpose)");
            }
            line_end(&l, 1);
        }
    }
    return TRUE;
}
