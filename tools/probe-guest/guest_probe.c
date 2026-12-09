/* guest_probe — a guest with nothing in it but arithmetic.
 *
 * Everything so far proves the console *loads* a translated image. This one proves it *runs*
 * translated code, with no game, no data, no platform layer: three leaf functions whose
 * answers are known, translated at a low address so a flat guest mapping is a small
 * allocation.
 *
 * Built for aarch64 at a chosen base (scripts/build-aot-probe.ps1), translated by snxtl, and
 * called from the console app through the image's descriptor.
 */

int snx_probe_mul3(int x) { return x * 3 + 7; }

long snx_probe_add(long a, long b) { return a + b; }

/* A backward branch, so the translated code exercises the loop and poll path. */
int snx_probe_sum(int n)
{
    int s = 0;
    for (int i = 0; i < n; i++) s += i;
    return s;
}
