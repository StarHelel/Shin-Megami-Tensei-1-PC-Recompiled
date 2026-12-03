/* [KONGO] T021 — 60 FPS for the whole game.
 *
 * Shin Megami Tensei (SLPS-03170, English patch v1.1) runs its main loop at 0x800141BC and ends every pass with
 * VSync(2) (PsyQ VSync at 0x80080A2C, call site 0x800141E4): one game step per two VBlanks = 30 steps per second.
 * The 60 FPS mode makes that wait one VBlank. Every per-step quantity (movement, rotation, animation, timers, key
 * repeat) is then converted to a 60-step value by the other hooks in this file, so the game keeps its original speed.
 *
 * Selected by the launcher through KONGO_FPS=60 (read once; it never changes mid-session). Until every system is
 * converted (docs/dev/tasks.md T021) the hook also needs KONGO_FPS60_DEV=1, so players keep the original 30.
 * Pointers handed back to the guest are guest addresses; no mutable host state lives here (rollback-safe).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cpu_state.h"
#include "func_override.h"

#define SMT1_VSYNC          0x80080A2Cu  /* PsyQ libetc VSync(int mode) */
#define SMT1_MAIN_VSYNC_RA  0x800141ECu  /* return address of the main loop's VSync(2) */

static int g_fps60 = -1;  /* host config, fixed for the session */

static int kongo_fps60(void) {
    if (g_fps60 < 0) {
        const char *e = getenv("KONGO_FPS");
        const char *dev = getenv("KONGO_FPS60_DEV");
        g_fps60 = (e && !strcmp(e, "60") && dev && !strcmp(dev, "1")) ? 1 : 0;
    }
    return g_fps60;
}

/* Pre-hook: the main loop's VSync(2) becomes VSync(0) (wait for the next VBlank); the original then runs. */
static int smt1_vsync(CPUState *cpu) {
    if (kongo_fps60() && cpu->gpr[31] == SMT1_MAIN_VSYNC_RA && cpu->gpr[4] == 2)
        cpu->gpr[4] = 0;
    return 0;  /* decline: the original VSync runs with the (possibly changed) argument */
}

__attribute__((constructor)) static void kongo_fps_register(void) {
    func_override_add("kongo.fps60.main_vsync", SMT1_VSYNC, smt1_vsync, 0);
}
