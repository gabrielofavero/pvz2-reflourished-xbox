/* A stand-in for the translated guest.
 *
 * It satisfies xbox/guest/pvz2_guest.h and nothing else, so Phase 1's host side
 * can be built and proven on the console today: the app loads this DLL from the
 * package, hands it the host API, and calls the probe. When the build-time
 * translator produces the real image, it replaces this file's exports and the
 * host does not change.
 *
 * The arithmetic is deliberately odd so a stale or wrong DLL is obvious.
 *
 * SPDX-License-Identifier: MIT
 */
#include "pvz2_guest.h"

#include <windows.h>

namespace {

const pvz2_guest_api *g_api = nullptr;

/* Reads a string out of this module's read-only data: a translated image keeps
 * its guest data in a section the same way, so exercising that here matters. */
const char kBuild[] = "guest-stub/x64 abi1";

} /* namespace */

extern "C" {

__declspec(dllexport) int __cdecl pvz2_guest_init(const pvz2_guest_api *api, pvz2_guest_info *info)
{
    if (!api || !info) return -1;
    if (api->abi_version != PVZ2_GUEST_ABI) return -2;
    if (!api->resolve || !api->svc || !api->export_raw) return -3;

    g_api = api;

    info->abi_version = PVZ2_GUEST_ABI;
    info->flags = 0;
    info->image_base = 0x10000000u;   /* stand-in guest base */
    info->code_size = 0x400000u;
    info->data_size = 0x200000u;
    info->entry_pc = 0x10001234u;
    info->build = kBuild;

    /* Prove the host services are reachable from inside the image. */
    if (api->resolve("pthread_create") == 0) return -4;
    return 0;
}

__declspec(dllexport) int __cdecl pvz2_guest_probe(int seed)
{
    if (!g_api) return -100;
    /* 1000003 is prime; the shift and mask keep the value recognisable. */
    return ((seed * 1000003) ^ 0x5A5A) & 0x00FFFFFF;
}

} /* extern "C" */

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}
