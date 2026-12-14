/* Stands in for Bink2Scarlett.dll in tests: exports Bink's names and the
 * two kinds of access the real decoder makes. */
#include <windows.h>

__declspec(dllexport) int BinkOpen(void) { return 0; }
__declspec(dllexport) int BinkDoFrame(void) { return 0; }
__declspec(dllexport) __attribute__((noinline)) unsigned read32(volatile unsigned *p) { return *p; }
__declspec(dllexport) __attribute__((noinline)) void write32(volatile unsigned *p, unsigned v) { *p = v; }

BOOL WINAPI DllMainCRTStartup(HINSTANCE h, DWORD r, LPVOID x) { return TRUE; }
