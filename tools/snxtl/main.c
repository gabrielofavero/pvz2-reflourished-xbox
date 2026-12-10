/* snxtl — the build-time translator.
 *
 * It reads guest AArch64 shared libraries (the game's own .so files, straight out of the
 * APK), places them at the addresses the runtime maps them at, hands their executable
 * segments and function entry points to the ScarletNX recompiler, and writes the linked
 * module — a self-contained PE DLL — where the packaging step can find it.
 *
 * It deliberately does NOT run the guest. Running happens on the console, against an image
 * that has to be complete before it leaves this machine.
 *
 *   snxtl --layout <file> [--cache <dir>] [--out <dll>] [--hints <dir>]
 *         [--startup-entries <file>]
 *
 * The layout file is one library per line, `path base`, paths relative to it:
 *
 *   libc++_shared.so   0x5a0000088000
 *   libNimble.so       0x5a00001a4000
 *   libPVZ2.so         0x5a00001bc000
 *   libRFLib.so        0x5a00028e8000
 *
 * Those bases are not invented: they are the ones the runtime's loader gives these
 * libraries, deterministically, and translated code holds guest addresses as constants, so
 * an image is only valid for the layout it was built at.
 *
 * Environment: SNXTL_JOBS, SNXTL_OPT (0-3), SNXTL_A64 (switch|android|max), SNXTL_VERBOSE
 */

#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>

#include <scarletnx/snx_recompiler.h>

#ifdef _WIN32
#include <windows.h>
#endif

/* ---------------------------------------------------------------- ELF64 */

#define PT_LOAD 1u
#define PT_GNU_EH_FRAME 0x6474e550u
#define PF_X 1u
#define SHT_SYMTAB 2u
#define SHT_DYNSYM 11u
#define STT_FUNC 2u
#define EM_AARCH64 183u

typedef struct {
    unsigned char ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} ehdr64;

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} phdr64;

typedef struct {
    uint32_t name, type;
    uint64_t flags, addr, offset, size;
    uint32_t link, info;
    uint64_t addralign, entsize;
} shdr64;

typedef struct {
    uint32_t name;
    unsigned char info, other;
    uint16_t shndx;
    uint64_t value, size;
} sym64;

/* ---------------------------------------------------------------- state */

#define MAX_RANGES 64
#define MAX_LIBS 8
#define MAX_HINTS 400000

typedef struct {
    struct snx_code_range r[MAX_RANGES];
    size_t n;
    uint64_t total_bytes;
} ranges_t;

typedef struct {
    uint64_t *v;
    size_t n, cap;
} hints_t;

typedef struct {
    char path[600];
    char name[96];
    uint64_t base;
    unsigned char *img;
    size_t size;
    size_t ranges_added;
    uint64_t bytes;
    uint64_t lo, hi;      /* its code, in the guest's address space */
    uint64_t extent_hi;   /* the end of everything it maps, data included */
    size_t hints;
} lib_t;

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) {
        fprintf(stderr, "snxtl: out of memory\n");
        exit(2);
    }
    return q;
}

static void hint_add(hints_t *h, uint64_t pc)
{
    if (h->n >= MAX_HINTS) return;
    if (h->n == h->cap) {
        h->cap = h->cap ? h->cap * 2 : 8192;
        h->v = xrealloc(h->v, h->cap * sizeof *h->v);
    }
    h->v[h->n++] = pc;
}

static uint64_t round4(uint64_t v) { return (v + 3) & ~(uint64_t)3; }

/* Paths on this machine are UTF-8 (a checkout can sit under a folder with an accent in its
 * name) and this tool is built for Windows, where fopen reads the ANSI code page. Command
 * line arguments arrive already converted to ANSI by the CRT, so a path that is not valid
 * UTF-8 is taken as ANSI instead of being refused. */
#ifdef _WIN32
static FILE *open_utf8(const char *path, const char *mode)
{
    wchar_t wpath[1200], wmode[8];
    if (MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 8) <= 0) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1200) <= 0 &&
        MultiByteToWideChar(CP_ACP, 0, path, -1, wpath, 1200) <= 0)
        return NULL;
    return _wfopen(wpath, wmode);
}
#else
#define open_utf8 fopen
#endif

static unsigned char *read_file(const char *path, size_t *size_out)
{
    FILE *f = open_utf8(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long len = ftell(f);
    if (len <= 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    unsigned char *buf = malloc((size_t)len);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *size_out = (size_t)len;
    return buf;
}

static const char *base_name(const char *path)
{
    const char *a = strrchr(path, '/');
    const char *b = strrchr(path, '\\');
    const char *p = a && b ? (a > b ? a : b) : (a ? a : b);
    return p ? p + 1 : path;
}

/* ---------------------------------------------------------------- ELF read */

static void add_entry_hint(lib_t *L, const ranges_t *R, hints_t *H, uint64_t pc)
{
    if (pc & 3) return;
    for (size_t i = R->n - L->ranges_added; i < R->n; i++) {
        const struct snx_code_range *range = &R->r[i];
        if (pc >= range->address && pc - range->address < range->size) {
            hint_add(H, pc);
            L->hints++;
            return;
        }
    }
}

/* The Android AArch64 libraries have a DWARF .eh_frame_hdr. Its binary search table
 * lists function starts, including those that were stripped from the symbol table. */
static void add_unwind_hints(lib_t *L, const ranges_t *R, hints_t *H, const phdr64 *ph)
{
    if (ph->offset > L->size || ph->filesz > L->size - ph->offset || ph->filesz < 12) {
        fprintf(stderr, "snxtl: %s: truncated .eh_frame_hdr\n", L->name);
        return;
    }
    const unsigned char *header = L->img + ph->offset;
    /* Version 1, PC-relative sdata4 frame pointer, udata4 count, data-relative
     * sdata4 pairs (function start and FDE address), as emitted by Android lld. */
    if (memcmp(header, "\x01\x1b\x03\x3b", 4) != 0) {
        fprintf(stderr, "snxtl: %s: unsupported .eh_frame_hdr encoding\n", L->name);
        return;
    }
    uint32_t count;
    memcpy(&count, header + 8, sizeof count);
    if (count > (ph->filesz - 12) / 8) {
        fprintf(stderr, "snxtl: %s: truncated .eh_frame_hdr search table\n", L->name);
        return;
    }

    const size_t first_hint = L->hints;
    const unsigned char *entry = header + 12;
    for (uint32_t i = 0; i < count; i++, entry += 8) {
        int32_t relative_start;
        memcpy(&relative_start, entry, sizeof relative_start);
        add_entry_hint(L, R, H, L->base + ph->vaddr + (uint64_t)(int64_t)relative_start);
    }
    fprintf(stderr, "snxtl: %-22s %zu hint(s) from .eh_frame_hdr\n", L->name,
            L->hints - first_hint);
}

/* Adds this library's executable segments at base + their own virtual addresses, plus every
 * function its symbol and unwind tables describe. Returns 0 on success. */
static int add_library(lib_t *L, ranges_t *R, hints_t *H)
{
    if (!L->img) return -1;
    if (L->size < sizeof(ehdr64) || memcmp(L->img, "\x7f" "ELF", 4) != 0) return -1;
    const ehdr64 *eh = (const ehdr64 *)L->img;
    if (eh->ident[4] != 2 || eh->ident[5] != 1 || eh->machine != EM_AARCH64) return -1;
    if (eh->phentsize < sizeof(phdr64) || eh->phoff > L->size ||
        eh->phnum > (L->size - eh->phoff) / eh->phentsize) return -1;
    if (eh->shnum && (eh->shentsize < sizeof(shdr64) || eh->shoff > L->size ||
        eh->shnum > (L->size - eh->shoff) / eh->shentsize)) return -1;

    /* Where everything this library maps ends, data and .bss included: the stub page the
     * host calls through has to sit above it. */
    for (unsigned i = 0; i < eh->phnum; i++) {
        const phdr64 *ph = (const phdr64 *)(L->img + eh->phoff + (uint64_t)i * eh->phentsize);
        if (ph->type != PT_LOAD || ph->memsz == 0) continue;
        uint64_t end = L->base + ph->vaddr + ph->memsz;
        if (end > L->extent_hi) L->extent_hi = end;
    }

    for (unsigned i = 0; i < eh->phnum; i++) {
        const phdr64 *ph = (const phdr64 *)(L->img + eh->phoff + (uint64_t)i * eh->phentsize);
        if (ph->type != PT_LOAD || !(ph->flags & PF_X)) continue;
        if (ph->offset >= L->size) continue;
        uint64_t bytes = ph->filesz;
        if (bytes > L->size - ph->offset) bytes = L->size - ph->offset;
        if (R->n >= MAX_RANGES || bytes == 0) continue;
        if (round4(bytes) > L->size - ph->offset) bytes &= ~(uint64_t)3;
        if (!bytes) continue;
        R->r[R->n].address = (L->base + ph->vaddr) & ~(uint64_t)3;
        R->r[R->n].code = L->img + ph->offset;
        R->r[R->n].size = (size_t)round4(bytes);
        R->total_bytes += R->r[R->n].size;
        L->bytes += R->r[R->n].size;
        uint64_t end = R->r[R->n].address + R->r[R->n].size;
        if (!L->lo || R->r[R->n].address < L->lo) L->lo = R->r[R->n].address;
        if (end > L->hi) L->hi = end;
        R->n++;
        L->ranges_added++;
    }
    if (!L->ranges_added) return -1;

    for (unsigned i = 0; i < eh->phnum; i++) {
        const phdr64 *ph = (const phdr64 *)(L->img + eh->phoff + (uint64_t)i * eh->phentsize);
        if (ph->type == PT_GNU_EH_FRAME) add_unwind_hints(L, R, H, ph);
    }

    for (unsigned i = 0; i < eh->shnum; i++) {
        const shdr64 *sh = (const shdr64 *)(L->img + eh->shoff + (uint64_t)i * eh->shentsize);
        if (sh->type != SHT_SYMTAB && sh->type != SHT_DYNSYM) continue;
        if (sh->entsize < sizeof(sym64) || sh->offset > L->size ||
            sh->size > L->size - sh->offset) continue;
        size_t count = (size_t)(sh->size / sh->entsize);
        for (size_t k = 0; k < count; k++) {
            const sym64 *s = (const sym64 *)(L->img + sh->offset + (uint64_t)k * sh->entsize);
            if ((s->info & 0xfu) != STT_FUNC || !s->shndx || !s->value) continue;
            add_entry_hint(L, R, H, L->base + s->value);
        }
    }
    if (eh->entry) add_entry_hint(L, R, H, L->base + eh->entry);
    return 0;
}

/* Hints the symbols do not name: every pc the runtime's lazy JIT had to compile, recovered
 * from a TL_X64_MISS_LOG run (scripts/close-loop.ps1). That file holds library-relative
 * addresses, so they are re-based here — the loop's point is that the next image has them as
 * ordinary entries and no longer has to compile them. */
static size_t add_hint_file(lib_t *L, hints_t *H, const char *dir)
{
    char path[700];
    snprintf(path, sizeof path, "%s/hints-%s.txt", dir, L->name);
    FILE *f = open_utf8(path, "r");
    if (!f) {
        fprintf(stderr, "snxtl: no hint file for %s (%s)\n", L->name, path);
        return 0;
    }
    size_t added = 0, outside = 0;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        char *end = NULL;
        uint64_t vaddr = strtoull(line, &end, 16);
        if (end == line || !vaddr) continue;
        uint64_t pc = (L->base + vaddr) & ~(uint64_t)3;
        if (pc < L->lo || pc >= L->hi) {
            outside++;
            continue;
        }
        hint_add(H, pc);
        added++;
        L->hints++;
    }
    fclose(f);
    fprintf(stderr, "snxtl: %-22s %zu hint(s) from the miss log%s\n", L->name, added,
            outside ? " (some fell outside its code)" : "");
    return added;
}

static int add_startup_entries(hints_t *H, const char *path)
{
    FILE *file = open_utf8(path, "r");
    if (!file) {
        fprintf(stderr, "snxtl: cannot open startup entries: %s\n", path);
        return -1;
    }
    char line[80];
    while (fgets(line, sizeof line, file)) {
        char *end;
        uint64_t pc = strtoull(line, &end, 16);
        if (end == line || (*end && *end != '\n') || !pc || (pc & 3)) {
            fprintf(stderr, "snxtl: invalid startup entry in %s: %s", path, line);
            fclose(file);
            return -1;
        }
        hint_add(H, pc);
    }
    int failed = ferror(file);
    fclose(file);
    return failed ? -1 : 0;
}

/* ---------------------------------------------------------------- main */

static unsigned long long g_progress_done, g_progress_total_functions;

static void progress(void *user, unsigned long long weight_done, unsigned long long weight_total,
                     unsigned long long functions_done, unsigned long long functions_total)
{
    (void)user;
    (void)weight_done;
    (void)weight_total;
    g_progress_done = functions_done;
    g_progress_total_functions = functions_total;
}

static void snx_log(const char *text) { fprintf(stderr, "scarletnx: %s\n", text); }

static double now_s(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: snxtl --layout <file> [--cache <dir>] [--out <dll>] [--hints <dir>]\n"
            "             [--startup-entries <file>]\n"
            "             [--stubs <base-hex> <count>]\n"
            "       layout lines: <library.so> <base-hex>, one per library, in load order\n"
            "       --stubs appends <count> guest stubs ('svc #i; ret') at <base-hex>, so a\n"
            "       guest call to a host function has translated code to land in\n");
}

/* The cache folder holds exactly one DLL: the linked module. */
static int copy_module(const char *cache_dir, const char *out)
{
#ifdef _WIN32
    char pattern[800];
    snprintf(pattern, sizeof pattern, "%s\\*.dll", cache_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    char from[1200];
    snprintf(from, sizeof from, "%s\\%s", cache_dir, fd.cFileName);
    FindClose(h);
    if (!CopyFileA(from, out, FALSE)) return -1;
    return 0;
#else
    char cmd[1400];
    snprintf(cmd, sizeof cmd, "cp -f \"$(ls -t '%s'/*.dll | head -1)\" '%s'", cache_dir, out);
    return system(cmd) == 0 ? 0 : -1;
#endif
}

int main(int argc, char **argv)
{
    const char *layout = NULL, *cache_dir = NULL, *out_dll = NULL, *hint_dir = NULL;
    const char *startup_entries = NULL;
    uint64_t stub_base = 0;
    unsigned long stub_count = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--layout") && i + 1 < argc) layout = argv[++i];
        else if (!strcmp(argv[i], "--cache") && i + 1 < argc) cache_dir = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out_dll = argv[++i];
        else if (!strcmp(argv[i], "--hints") && i + 1 < argc) hint_dir = argv[++i];
        else if (!strcmp(argv[i], "--startup-entries") && i + 1 < argc) startup_entries = argv[++i];
        else if (!strcmp(argv[i], "--stubs") && i + 2 < argc) {
            stub_base = strtoull(argv[++i], NULL, 16);
            stub_count = strtoul(argv[++i], NULL, 0);
        } else {
            usage();
            return 2;
        }
    }
    if (!layout) {
        usage();
        return 2;
    }

    /* the layout's folder, for paths written relative to it */
    char layout_dir[600];
    snprintf(layout_dir, sizeof layout_dir, "%s", layout);
    char *slash = strrchr(layout_dir, '/');
    char *bslash = strrchr(layout_dir, '\\');
    char *cut = slash && bslash ? (slash > bslash ? slash : bslash) : (slash ? slash : bslash);
    if (cut) *cut = 0;
    else strcpy(layout_dir, ".");

    lib_t libs[MAX_LIBS];
    size_t nlibs = 0;
    memset(libs, 0, sizeof libs);
    FILE *lf = open_utf8(layout, "r");
    if (!lf) {
        fprintf(stderr, "snxtl: cannot read the layout %s\n", layout);
        return 2;
    }
    char line[1024];
    while (fgets(line, sizeof line, lf) && nlibs < MAX_LIBS) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        size_t len = strlen(p);
        while (len && (p[len - 1] == '\n' || p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t'))
            p[--len] = 0;
        if (!*p || *p == '#') continue;
        /* the base is the last token and the path is everything before it, so a checkout
         * whose folder has a space in it still works */
        char *sp = p + len;
        while (sp > p && sp[-1] != ' ' && sp[-1] != '\t') sp--;
        if (sp == p) {
            fprintf(stderr, "snxtl: bad layout line: %s\n", line);
            fclose(lf);
            return 2;
        }
        char *path_end = sp;
        while (path_end > p && (path_end[-1] == ' ' || path_end[-1] == '\t')) path_end--;
        char saved = *path_end;
        *path_end = 0;
        uint64_t base = strtoull(sp, NULL, 16);
        char rel[600];
        snprintf(rel, sizeof rel, "%s", p);   /* the path, with the base still cut off */
        *path_end = saved;

        lib_t *L = &libs[nlibs];
        if (rel[0] == '/' || (rel[0] && rel[1] == ':')) snprintf(L->path, sizeof L->path, "%s", rel);
        else snprintf(L->path, sizeof L->path, "%s/%s", layout_dir, rel);
        snprintf(L->name, sizeof L->name, "%s", base_name(rel));
        L->base = base;
        L->img = read_file(L->path, &L->size);
        if (!L->img) {
            fprintf(stderr, "snxtl: cannot read %s\n", L->path);
            fclose(lf);
            return 2;
        }
        nlibs++;
    }
    fclose(lf);
    if (!nlibs) {
        fprintf(stderr, "snxtl: the layout names no libraries\n");
        return 2;
    }

    ranges_t R;
    hints_t H;
    memset(&R, 0, sizeof R);
    memset(&H, 0, sizeof H);
    if (startup_entries && add_startup_entries(&H, startup_entries) != 0) return 1;
    for (size_t i = 0; i < nlibs; i++) {
        if (add_library(&libs[i], &R, &H) != 0) {
            fprintf(stderr, "snxtl: %s has no usable executable segment\n", libs[i].path);
            return 2;
        }
        if (hint_dir) add_hint_file(&libs[i], &H, hint_dir);
        fprintf(stderr, "snxtl: %-22s base=0x%llx  %.1f MiB  %zu range(s)  %zu hints\n", libs[i].name,
                (unsigned long long)libs[i].base, (double)libs[i].bytes / (1024.0 * 1024.0),
                libs[i].ranges_added, libs[i].hints);
    }
    /* The stub page: the host's side of every guest call into a host function. The runtime
     * makes one at run time (husk-tl-x64.c) and translates it with its JIT; there is no JIT
     * here, so the same bytes are translated along with everything else. Stub i is
     * `svc #i; ret`, and what stub i does is whatever the host's svc handler says. */
    unsigned char *stub_bytes = NULL;
    if (stub_count) {
        uint64_t highest = 0;
        for (size_t i = 0; i < nlibs; i++)
            if (libs[i].extent_hi > highest) highest = libs[i].extent_hi;
        if (stub_base < highest) {
            fprintf(stderr, "snxtl: the stub page at 0x%llx overlaps a library (which ends at 0x%llx)\n",
                    (unsigned long long)stub_base, (unsigned long long)highest);
            return 2;
        }
        if (stub_base & 0xfff) {
            fprintf(stderr, "snxtl: the stub page at 0x%llx is not page-aligned\n",
                    (unsigned long long)stub_base);
            return 2;
        }
        if (!stub_count || stub_count > 65536) {
            fprintf(stderr, "snxtl: %lu stubs is outside what svc #imm can name (1..65536)\n", stub_count);
            return 2;
        }
        if (R.n >= MAX_RANGES) {
            fprintf(stderr, "snxtl: no room for the stub page among %d code ranges\n", MAX_RANGES);
            return 2;
        }
        stub_bytes = calloc((size_t)stub_count, 8);
        if (!stub_bytes) {
            fprintf(stderr, "snxtl: out of memory for the stub page\n");
            return 2;
        }
        for (unsigned long i = 0; i < stub_count; i++) {
            uint32_t *w = (uint32_t *)(stub_bytes + i * 8);
            w[0] = 0xD4000001u | ((uint32_t)i << 5);   /* svc #i */
            w[1] = 0xD65F03C0u;                        /* ret */
            hint_add(&H, stub_base + i * 8);
        }
        R.r[R.n].address = stub_base;
        R.r[R.n].code = stub_bytes;
        R.r[R.n].size = (size_t)round4((uint64_t)stub_count * 8);
        R.total_bytes += R.r[R.n].size;
        R.n++;
        fprintf(stderr, "snxtl: %lu stub(s) at 0x%llx, %.1f KiB\n", stub_count,
                (unsigned long long)stub_base, (double)stub_count * 8.0 / 1024.0);
    }
    fprintf(stderr, "snxtl: %zu ranges, %.1f MiB of code, %zu hints\n", R.n,
            (double)R.total_bytes / (1024.0 * 1024.0), H.n);

    struct snx_recompiler *rec = snx_recompiler_new(SNX_RECOMPILER_FLAG_LLVM);
    if (!rec) {
        fprintf(stderr, "snxtl: the recompiler cannot target this machine\n");
        return 1;
    }
    snx_recompiler_set_log(snx_log);
    if (getenv("SNXTL_VERBOSE")) snx_recompiler_set_verbose(rec, 1);
    snx_recompiler_set_progress(rec, progress, NULL);

    /* The guest is an Android binary: Armv8.2, LSE, RDM, FP16, dot product, LRCPC, no
     * pointer authentication. SNXTL_A64 overrides it for an experiment. */
    int target = SNX_RECOMPILER_A64_ANDROID;
    const char *a64 = getenv("SNXTL_A64");
    if (a64 && !strcmp(a64, "switch")) target = SNX_RECOMPILER_A64_SWITCH;
    else if (a64 && !strcmp(a64, "max")) target = SNX_RECOMPILER_A64_MAX;
    snx_recompiler_set_a64_target(rec, target);

    const char *jobs = getenv("SNXTL_JOBS");
    if (jobs) snx_recompiler_set_jobs(rec, (unsigned)strtoul(jobs, NULL, 10));
    const char *opt = getenv("SNXTL_OPT");
    if (opt && opt[0] >= '0' && opt[0] <= '3') snx_recompiler_set_optimization(rec, opt[0]);
    if (cache_dir && snx_recompiler_set_cache(rec, cache_dir) != 0) {
        fprintf(stderr, "snxtl: cannot use the cache folder %s\n", cache_dir);
        return 1;
    }

    double t0 = now_s();
    clock_t c0 = clock();
    struct snx_recompiled *m = snx_recompile_ranges(rec, R.r, R.n, H.v, H.n);
    clock_t c1 = clock();
    double wall = now_s() - t0;
    if (!m) {
        fprintf(stderr, "snxtl: translation failed: %s\n", snx_recompiler_error(rec));
        return 1;
    }
    uint64_t lo = 0, hi = 0;
    snx_recompiled_range(m, &lo, &hi);

    unsigned long long slots = (hi - lo + 3) / 4;
    printf("{\n");
    printf("  \"libraries\": %zu,\n", nlibs);
    printf("  \"ranges\": %zu,\n", R.n);
    printf("  \"stub_base\": %llu,\n", (unsigned long long)(stub_count ? stub_base : 0));
    printf("  \"stub_count\": %lu,\n", stub_count);
    printf("  \"range_mib\": %.2f,\n", (double)R.total_bytes / (1024.0 * 1024.0));
    printf("  \"hints\": %zu,\n", H.n);
    printf("  \"functions\": %zu,\n", snx_recompiled_functions(m));
    printf("  \"fallbacks\": %zu,\n", snx_recompiled_fallbacks(m));
    printf("  \"code_lo\": %llu,\n", (unsigned long long)lo);
    printf("  \"code_hi\": %llu,\n", (unsigned long long)hi);
    printf("  \"dispatch_slots\": %llu,\n", slots);
    printf("  \"dispatch_mib\": %.1f,\n", (double)slots * sizeof(void *) / (1024.0 * 1024.0));
    printf("  \"wall_s\": %.2f,\n", wall);
    printf("  \"cpu_s\": %.2f,\n", (double)(c1 - c0) / (double)CLOCKS_PER_SEC);
    printf("  \"progress_functions\": %llu,\n", g_progress_total_functions ? g_progress_done : 0);
    printf("  \"cache\": \"%s\",\n", cache_dir ? cache_dir : "");
    printf("  \"out\": \"%s\"\n", out_dll ? out_dll : "");
    printf("}\n");

    snx_recompiled_free(m);
    snx_recompiler_free(rec);

    int status = 0;
    if (out_dll && cache_dir) {
        if (copy_module(cache_dir, out_dll) == 0) fprintf(stderr, "snxtl: image written to %s\n", out_dll);
        else {
            fprintf(stderr, "snxtl: could not copy the linked module from %s\n", cache_dir);
            status = 1;
        }
    }

    for (size_t i = 0; i < nlibs; i++) free(libs[i].img);
    free(H.v);
    free(stub_bytes);
    return status;
}
