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
#include "mod_plugins.h"

uint32_t psx_read_word(uint32_t addr);  /* runtime memory bus (psx_direct_memory.h); write is in cpu_state.h */

/* The main loop (0x800141BC) calls, in order: */
#define SMT1_VSYNC          0x80080A2Cu  /* PsyQ libetc VSync(int mode) */
#define SMT1_MAIN_VSYNC_RA  0x800141ECu  /* return address of the main loop's VSync(2) */

typedef struct LoopCall { uint32_t func, ra; const char *id; } LoopCall;
/* Every call of one main-loop pass except VSync. In 60 FPS mode a pass is one VBlank; the game's real step runs on
 * every other pass and the passes in between run none of these, so the game advances exactly as at 30 (step 1 of T022:
 * original speed, 30 distinct images). Converted systems will later run on the in-between passes with half steps.
 * Keyed by return address: these functions are also called from elsewhere, where they must stay untouched. */
static const LoopCall k_loop[] = {
    {0x80018D44u, 0x800141C4u, "kongo.fps60.pad"},          /* pad read, key-repeat counters (counts steps) */
    {0x8001A54Cu, 0x800141CCu, "kongo.fps60.frame_begin"},  /* buffer/ordering-table setup */
    {0x8001847Cu, 0x800141D4u, "kongo.fps60.tasks"},        /* task list (0x800B7510, 128 x 0x40) + draw pass */
    {0x80019958u, 0x800141DCu, "kongo.fps60.after_tasks"},
    {0x80092AF8u, 0x800141E4u, "kongo.fps60.drawsync"},     /* called with 0 */
    {0x800186A0u, 0x800141F4u, "kongo.fps60.reaper"},       /* frees dead tasks after a 2-step delay */
    {0x80040788u, 0x800141FCu, "kongo.fps60.free_list"},
    {0x8001A610u, 0x80014204u, "kongo.fps60.frame_end"},    /* clear, draw environment, DrawOTag */
    {0x80021CB0u, 0x8001420Cu, "kongo.fps60.swap"},         /* double-buffer index toggle */
};
#define N_LOOP ((int)(sizeof k_loop / sizeof k_loop[0]))

static int g_fps60 = -1;      /* host config, fixed for the session */
static uint32_t g_state = 0;  /* guest address of Kongo's state block (Expansion 1; saved with the guest) */
#define ST_PARITY 0           /* word: 1 = the current pass is an in-between pass */

static int kongo_fps60(void) {
    if (g_fps60 < 0) {
        const char *e = getenv("KONGO_FPS");
        const char *dev = getenv("KONGO_FPS60_DEV");
        g_fps60 = (e && !strcmp(e, "60") && dev && !strcmp(dev, "1")) ? 1 : 0;
    }
    if (g_fps60 && !g_state) {
        g_state = psx_mod_alloc_guest_memory(16, 16);
        if (!g_state) g_fps60 = 0;  /* no guest memory for the state: keep the original 30 rather than run 2x */
    }
    return g_fps60;
}

/* Pre-hook: the main loop's VSync(2) becomes VSync(0) (wait for the next VBlank); the original then runs. */
static int smt1_vsync(CPUState *cpu) {
    if (kongo_fps60() && cpu->gpr[31] == SMT1_MAIN_VSYNC_RA && cpu->gpr[4] == 2)
        cpu->gpr[4] = 0;
    return 0;  /* decline: the original VSync runs with the (possibly changed) argument */
}

/* One hook for all loop calls: which call it is comes from the return address. Returning 1 skips the call. */
static int smt1_loop_call(CPUState *cpu) {
    if (!kongo_fps60()) return 0;
    const uint32_t ra = cpu->gpr[31];
    for (int i = 0; i < N_LOOP; i++) {
        if (k_loop[i].ra != ra) continue;
        uint32_t parity = psx_read_word(g_state + ST_PARITY);
        if (i == 0) {  /* first call of the pass: a new pass begins */
            parity ^= 1u;
            psx_write_word(g_state + ST_PARITY, parity);
        }
        return parity ? 1 : 0;
    }
    return 0;  /* called from elsewhere: untouched */
}

__attribute__((constructor)) static void kongo_fps_register(void) {
    func_override_add("kongo.fps60.main_vsync", SMT1_VSYNC, smt1_vsync, 0);
    for (int i = 0; i < N_LOOP; i++)
        func_override_add(k_loop[i].id, k_loop[i].func, smt1_loop_call, 0);
}
