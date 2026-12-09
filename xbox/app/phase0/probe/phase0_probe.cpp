/* The probe DLL. It ships inside the MSIX next to the app; Phase 0 proves the
 * console lets us load and call it, which is the precondition for shipping the
 * AOT-translated guest as pvz2_guest.dll in Phase 1.
 *
 * Kept deliberately trivial: one integer and one string, so a failure is about
 * the loader policy and never about our code.
 *
 * SPDX-License-Identifier: MIT
 */
#include <windows.h>

#define PHASE0_PROBE_VALUE 20260101  /* YYYYMMDD of the probe, not a build number */

extern "C" {

__declspec(dllexport) int __cdecl phase0_probe_value(void)
{
    return PHASE0_PROBE_VALUE;
}

/* Reads a string out of the DLL's read-only data, so the test covers data
 * addressing as well as code. */
__declspec(dllexport) const char* __cdecl phase0_probe_build(void)
{
    return "phase0-probe/x64 aot-ready";
}

/* Takes and returns a value, so an argument-marshalling bug shows up too. */
__declspec(dllexport) int __cdecl phase0_probe_mix(int a, int b)
{
    return a * 31 + b;
}

/* Non-zero when the module really is running from inside the package. */
__declspec(dllexport) int __cdecl phase0_probe_packaged(void)
{
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? 1 : 0;
}

} /* extern "C" */

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}
