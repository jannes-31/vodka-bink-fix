/* Checks what the mod does with LARP_ARENA_KEEP when it loads:
 *  - a value that is already set is left as it is;
 *  - otherwise, on a PC with more than 16 GiB of RAM, it is set to 4096;
 *  - otherwise (16 GiB or less, where vodka keeps 64 MB on purpose) it
 *    stays unset.
 * Run it with and without LARP_ARENA_KEEP set. */
#include <windows.h>
#include <stdio.h>

int main(void) {
    WCHAR before[32], after[32];
    DWORD kb = GetEnvironmentVariableW(L"LARP_ARENA_KEEP", before, 32);
    MEMORYSTATUSEX ram;
    int ok;
    const char *what;
    ram.dwLength = sizeof ram;
    GlobalMemoryStatusEx(&ram);
    if (!LoadLibraryW(L"vodka-bink-fix.dll")) {
        printf("FAIL  mod loads\n");
        return 1;
    }
    DWORD ka = GetEnvironmentVariableW(L"LARP_ARENA_KEEP", after, 32);
    if (kb) {
        ok = ka == kb && !lstrcmpW(before, after);
        what = "LARP_ARENA_KEEP set by the user is left as it is";
    } else if (ram.ullTotalPhys > (16ull << 30)) {
        ok = ka == 4 && !lstrcmpW(after, L"4096");
        what = "more than 16 GiB of RAM: the mod sets LARP_ARENA_KEEP=4096";
    } else {
        ok = ka == 0;
        what = "16 GiB of RAM or less: the mod leaves LARP_ARENA_KEEP unset";
    }
    printf("%s  %s (RAM %llu MiB, value %ls)\n", ok ? "PASS" : "FAIL", what, ram.ullTotalPhys >> 20,
           ka ? after : L"unset");
    return ok ? 0 : 1;
}
