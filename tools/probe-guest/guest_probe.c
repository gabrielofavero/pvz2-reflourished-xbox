/* guest_probe — a guest with nothing in it but arithmetic and two globals.
 *
 * Everything before this proves the console *loads* and *runs* a translated image. What it
 * does not prove is where the guest's memory lives: the first functions do no loads or
 * stores, so they never exercised an address.
 *
 * This one does. The globals are the experiment: a zero-initialized one in .bss, an
 * initialized one in .data, and functions that store to and load from them through the
 * same absolute guest addresses the guest was translated at. The host places the image's
 * bytes somewhere and sets cpu->mem, and whichever placement makes these answers right is
 * how the real guest's four libraries get mapped.
 *
 * Built for aarch64 at a chosen base (scripts/build-aot-probe.ps1), translated by snxtl, and
 * called from the console app through the image's descriptor.
 */

/* Written by snx_probe_put and read back by snx_probe_get, possibly in another call: the
 * pair only passes when both hit the same host bytes. volatile so neither is optimized out. */
volatile int snx_probe_slot;

/* The image's bytes, not the CPU's: a load of this reads the .data segment the host placed. */
volatile int snx_probe_seed = 0x5A5A1234;

int snx_probe_mul3(int x) { return x * 3 + 7; }

long snx_probe_add(long a, long b) { return a + b; }

/* A backward branch, so the translated code exercises the loop and poll path. */
int snx_probe_sum(int n)
{
    int s = 0;
    for (int i = 0; i < n; i++) s += i;
    return s;
}

/* Store, then read back from memory: the answer is whatever the store landed on. */
int snx_probe_put(int v)
{
    snx_probe_slot = v;
    return snx_probe_slot;
}

/* A separate call, so the store must have survived the return. */
int snx_probe_get(void) { return snx_probe_slot; }

/* What the image carried in .data. */
int snx_probe_seed_get(void) { return snx_probe_seed; }
