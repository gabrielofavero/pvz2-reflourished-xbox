/* The contract between the Xbox host and the translated guest.
 *
 * Phase 1 delivers the game's ARM64 libraries as ONE x64 DLL inside the MSIX
 * (build-time translation, no runtime code generation). This header is the only
 * thing both sides agree on, so the host can be finished and proven before the
 * translator exists: any DLL that exports these two symbols is a guest.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef PVZ2_GUEST_H
#define PVZ2_GUEST_H

#include <stdint.h>

#define PVZ2_GUEST_ABI 1u

/* Host services the guest calls. The translated guest reaches these through the
 * same stub mechanism the Windows build uses today (a stub page the recompiler
 * emits, dispatching on a service number), so the layout is fixed. */
typedef struct pvz2_guest_api {
    uint32_t abi_version;                 /* PVZ2_GUEST_ABI */
    uint32_t reserved;
    /* Resolve a host symbol for the guest's import table (libc, JNI, EGL...).
     * Returns a guest-callable address, or 0 when the name is unknown. */
    uint64_t (*resolve)(const char *name);
    /* The service dispatcher behind the stub page: number selects the shim. */
    int (*svc)(uint32_t number, uint64_t *args);
    /* A guest-callable trampoline for a host function, by name and signature. */
    uint64_t (*export_raw)(const char *name, void *fn, const char *signature);
} pvz2_guest_api;

/* What the guest reports once initialised. Addresses are guest virtual
 * addresses inside the image the DLL carries. */
typedef struct pvz2_guest_info {
    uint32_t abi_version;
    uint32_t flags;
    uint64_t image_base;     /* guest address of the image's first byte */
    uint64_t code_size;
    uint64_t data_size;
    uint64_t entry_pc;       /* where the driver starts the guest */
    const char *build;       /* human-readable, for the log */
} pvz2_guest_info;

#ifdef __cplusplus
extern "C" {
#endif

/* Exported by the guest DLL. Returns 0 on success. */
typedef int(__cdecl *pvz2_guest_init_fn)(const pvz2_guest_api *api, pvz2_guest_info *info);

/* A self-check the host can run before trusting the image: `seed` in, a value
 * derived from it out, computed by translated code. */
typedef int(__cdecl *pvz2_guest_probe_fn)(int seed);

#ifdef __cplusplus
}
#endif

#endif /* PVZ2_GUEST_H */
