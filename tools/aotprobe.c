/* aotprobe — loads a translated image the way the console will, and reads its descriptor.
 *
 *   aotprobe <pvz2_native.dll>
 *
 * The image is a PE32+ DLL with no imports that exports one function, snx_lib_module,
 * returning the module's descriptor. Loading it and reading a sane descriptor is the whole
 * "can this run somewhere" question; doing it here means the console test starts from a
 * known-good artifact rather than from a guess.
 *
 * Exit code 0 when the descriptor is sane and its code lives inside the loaded module.
 */
#include <stdio.h>
#include <stdint.h>
#include <windows.h>

/* library.c's Descriptor, field for field */
typedef struct {
    uint32_t abi;
    uint32_t reserved;
    uint64_t count;
    const uint64_t *addresses;
    void *const *functions;
    void *interp;
    uint8_t *stale;
} descriptor;

typedef const descriptor *(*descriptor_fn)(void);

/* SNX_ABI of the cpu.h the image was translated with (ScarletNX src/common/cpu/aarch64/cpu.h).
 * It is the binary contract for the CPU layout, so a mismatch is not recoverable at run time. */
#define SNX_ABI_EXPECTED 18

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: aotprobe <image.dll>\n");
        return 2;
    }
    HMODULE dll = LoadLibraryA(argv[1]);
    if (!dll) {
        fprintf(stderr, "aotprobe: LoadLibrary failed (%lu)\n", GetLastError());
        return 1;
    }
    printf("loaded at 0x%p\n", (void *)dll);

    descriptor_fn get = (descriptor_fn)(void *)GetProcAddress(dll, "snx_lib_module");
    if (!get) {
        fprintf(stderr, "aotprobe: no snx_lib_module export (%lu)\n", GetLastError());
        return 1;
    }
    const descriptor *d = get();
    if (!d) {
        fprintf(stderr, "aotprobe: the descriptor function returned nothing\n");
        return 1;
    }
    printf("descriptor at 0x%p\n", (const void *)d);
    printf("  abi      %u\n", d->abi);
    printf("  entries  %llu\n", (unsigned long long)d->count);
    printf("  interp   0x%p (none when null)\n", d->interp);

    int ok = 1;
    if (d->abi != SNX_ABI_EXPECTED) {
        fprintf(stderr, "aotprobe: ABI %u, expected %u\n", d->abi, SNX_ABI_EXPECTED);
        ok = 0;
    }
    if (!d->count || !d->addresses || !d->functions) {
        fprintf(stderr, "aotprobe: empty or incomplete table\n");
        return 1;
    }
    printf("  first    pc=0x%llx -> fn 0x%p\n",
           (unsigned long long)d->addresses[0], d->functions[0]);

    /* The function pointer must resolve back to this module: the loader mapped real code,
     * not a table of numbers. */
    HMODULE owner = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)(void *)d->functions[0], &owner) ||
        owner != dll) {
        fprintf(stderr, "aotprobe: the first function is not in the loaded image\n");
        ok = 0;
    }

    /* A last one: the last entry too, so a truncated table shows up here and not on the console. */
    uint64_t last = d->count - 1;
    printf("  last     pc=0x%llx -> fn 0x%p\n",
           (unsigned long long)d->addresses[last], d->functions[last]);
    owner = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)(void *)d->functions[last], &owner) ||
        owner != dll) {
        fprintf(stderr, "aotprobe: the last function is not in the loaded image\n");
        ok = 0;
    }

    printf("%s\n", ok ? "IMAGE PASS" : "IMAGE FAIL");
    return ok ? 0 : 1;
}
