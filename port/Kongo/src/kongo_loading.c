/* [KONGO] T078 — fast loading (user 2026-12-08): data reads from the disc run at a multiple of the drive speed, so
 * scene changes, battles, menus and the title load sooner. Switched from the launcher (KONGO_DISC_SPEED = 1, 2, 4,
 * 8 or 16; 1 = original timing). Unset means the launcher's default, 8.
 *
 * Only the sector delay of DATA reads is divided (cdrom.c apply_read_speed): XA audio, FMV/STR streams and the
 * XA/filter drive modes keep the original timing, so movies and their sound are unchanged.
 *
 * Why it also fixes the slow title: skipping the opening movie (START during OP01.STR) leaves the game's loader
 * re-reading DATA.BIN at LBA 10478 every 4 frames -- each try gets 3 sectors at 1x before the loader pauses -- until
 * its 1200-frame timeout (0x800AE1C0, recovery 0x800720F4) restarts the drive: 20+ s of black screen. DuckStation
 * reaches the title ~4 s after the same skip, so it is an emulation timing difference, not the original game; at
 * 8x the first try reads all 33 sectors and the title shows ~1 s after the skip.
 *
 * The runtime resets its speed at boot and when a savestate is loaded, so the divisor is re-applied right before
 * every CD command the game sends: 0x8006F8D8 is the game's CD command writer (every Setloc/ReadN/Pause...).
 */
#include <stdint.h>
#include <stdlib.h>

#include "cdrom.h"
#include "cpu_state.h"
#include "func_override.h"

#define SMT1_CD_COMMAND 0x8006F8D8u

static int g_divisor = 8;

static int cd_command(CPUState *cpu) {
    (void)cpu;
    if (cdrom_get_speed() != g_divisor) cdrom_set_speed(g_divisor);
    return 0;  /* the original runs */
}

__attribute__((constructor)) static void kongo_loading_register(void) {
    const char *e = getenv("KONGO_DISC_SPEED");
    if (e && *e) {
        const long v = strtol(e, NULL, 10);
        g_divisor = (v == 2 || v == 4 || v == 8 || v == 16) ? (int)v : 1;
    }
    if (g_divisor > 1) func_override_add("kongo.fast_loading", SMT1_CD_COMMAND, cd_command, 0);
}
