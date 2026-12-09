/* The full-trust path is not built into the console package.
 *
 * A package that targets Windows.Xbox is an AppContainer app, and an AppContainer
 * process cannot load USER32/GDI32 - importing them makes the loader fail before
 * wWinMain runs, which is silent from inside the app. So the Win32-window
 * implementation (fulltrust.cpp) is kept in the tree but left out of the build;
 * this stub answers the one call site in wWinMain.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

int phase0_fulltrust_main(void)
{
    phase0_log("mode: full trust, but this package is built as an AppContainer app");
    return 1;
}
