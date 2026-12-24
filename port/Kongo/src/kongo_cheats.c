/* [KONGO] T073 — cheats (user 2026-12-08), switched on from the launcher's Cheats tab (environment variables).
 *
 * Game data (found 2026-12-08 from RAM dumps around a won battle and the code that touches them):
 *   *(0x800B72AC)            = game block: combatant records, 0x7C each (record 0 = the hero)
 *     record +0x00 (word)    = EXP (capped by the game at 9 999 999)
 *     record +0x62 (half)    = alignment (high byte < 0x70 Law, < 0x90 Neutral, else Chaos)
 *   game block +0xBA0 (word) = Macca (the game caps it at 999 999)
 *   game block +0xBA4 (word) = Magnetite (the game caps it at 99 999)
 *
 * 1. KONGO_CHEAT_ALIGN=1  Alignment lock: 0x8004E648 (add alignment points to record a0, returns the alignment
 *                         class like 0x8004E600) changes nothing; only the class is returned. Story events that set
 *                         the alignment outright (0x8004E6E0) still work.
 * 2. KONGO_CHEAT_MACCA=1  Macca set to 999 999 whenever it changes by anything other than the game's own add/spend
 *                         routine (0x8004C724): a new game, a loaded save. Spending works normally afterwards.
 * 3. KONGO_CHEAT_XP=N     Battle EXP x N (3, 5, 10, 16, 99, 255 or 9999). The battle overlay's reward loop gets the gain in
 *                         s0 (from 0x80124E94) and calls 0x8004BB3C (returning to 0x8011AE78) before adding it to the
 *                         record; s0 is multiplied there, so the "gained N EXP" message shows the real amount too.
 * 4. KONGO_CHEAT_MAG=1    Magnetite fixed at 9 999: the add/spend routine (0x8004C790) changes nothing, and the value
 *                         is written back every main-loop pass.
 * 5. KONGO_CHEAT_POINTS=1 5 attribute points per level instead of 1, for every character that distributes them. After
 *                         the EXP add the same loop sets the new level, puts the levels gained in s0 and calls
 *                         0x8004DF34 (returning to 0x8011AF14) right before storing s0 at 0x8012529A -- the points the
 *                         stat screen hands out. s0 x5 there. The loop walks every combatant record (index at
 *                         0x1024 of its state, raised at 0x8011AFAC) that 0x8004CB88 accepts (record +0x0C bit
 *                         0x4000: in the party), and each one that levels up goes to the same stat screen (state 0xA,
 *                         0x8011B00C with 0x8012529A); the hero-only test of the first version left the partners at 1
 *                         (user 2026-12-14).
 * 6. KONGO_CHEAT_DROPS=1  Every enemy that has an item drops it (user 2026-12-21). On a kill the battle overlay rolls
 *                         rand8 (0x8004E780) against r*r/2, r = demon record +0x15 & 0xF (0 = never drops); the item is
 *                         record +0x16. A second roll with record +0x17 gives a Magic Stone (or Jewel). Both rolls
 *                         return 0 instead. A full stack (99) still drops nothing, as in the game.
 * 7. KONGO_CHEAT_FIENDS=1 A fiend (David 291, Pale Rider 292, Daisoujou 293; Lv 99) replaces every fixed enemy that can
 *                         be one (user 2026-12-21). The fixed enemy's script rolls 1/256 with command 27 [0, label] and
 *                         jumps to a block that picks one of the three; that jump is always taken.
 */
#include <stdint.h>
#include <stdlib.h>

#include "cpu_state.h"
#include "func_override.h"

uint32_t psx_read_word(uint32_t addr);
uint16_t psx_read_half(uint32_t addr);
void psx_write_word(uint32_t addr, uint32_t v);
void psx_write_half(uint32_t addr, uint16_t v);

#define SMT1_GAME_BLOCK   0x800B72ACu  /* $gp+0x650 */
#define SMT1_ALIGN_ADD    0x8004E648u
#define SMT1_MACCA_ADD    0x8004C724u
#define SMT1_MAG_ADD      0x8004C790u
#define SMT1_EXP_LEVEL    0x8004BB3Cu  /* called by the reward loop right before the EXP add */
#define SMT1_EXP_RA       0x8011AE78u
#define SMT1_EXP_ADD_PC   0x8011AE94u  /* lw $v0,0($s2): the EXP add of that loop (overlay identity check) */
#define SMT1_EXP_ADD_OP   0x8E420000u
#define SMT1_STAT_CALL    0x8004DF34u
#define SMT1_POINTS_RA    0x8011AF14u
#define SMT1_POINTS_ST_PC 0x8011AF20u  /* sh $s0,0x529A($v1): the points store (overlay identity check) */
#define SMT1_POINTS_ST_OP 0xA470529Au
#define POINTS_PER_LEVEL  5u
#define OFF_MACCA         0xBA0u
#define OFF_MAG           0xBA4u
#define MACCA_VALUE       999999u
#define MAG_VALUE         9999u
#define EXP_MAX           9999999u

static int g_align, g_macca, g_mag, g_points;
static uint32_t g_xp = 1;
static uint32_t g_macca_seen = 0xFFFFFFFFu;  /* last value the game itself produced (or we wrote) */

static uint32_t game_block(void) {
    uint32_t b = psx_read_word(SMT1_GAME_BLOCK);
    return (b >= 0x80010000u && b < 0x801F0000u) ? b : 0;
}

static int align_add(CPUState *cpu) {
    uint32_t b = game_block();
    if (!b) return 0;
    uint32_t a = psx_read_half(b + cpu->gpr[4] * 0x7Cu + 0x62u) >> 8;
    cpu->gpr[2] = a < 0x70u ? 0u : a < 0x90u ? 1u : 2u;
    return 1;
}

static int macca_add(CPUState *cpu) {
    func_override_call_original(cpu);
    uint32_t b = game_block();
    if (b) g_macca_seen = psx_read_word(b + OFF_MACCA);
    return 1;
}

static int mag_add(CPUState *cpu) {
    uint32_t b = game_block();
    if (!b) return 0;
    psx_write_word(b + OFF_MAG, MAG_VALUE);
    cpu->gpr[2] = MAG_VALUE;
    return 1;
}

static int exp_level(CPUState *cpu) {
    if (cpu->gpr[31] == SMT1_EXP_RA && psx_read_word(SMT1_EXP_ADD_PC) == SMT1_EXP_ADD_OP) {
        uint64_t g = (uint64_t)cpu->gpr[16] * g_xp;
        cpu->gpr[16] = (uint32_t)(g > EXP_MAX ? EXP_MAX : g);
    }
    return 0;  /* the original runs */
}

static int level_points(CPUState *cpu) {
    if (cpu->gpr[31] == SMT1_POINTS_RA && psx_read_word(SMT1_POINTS_ST_PC) == SMT1_POINTS_ST_OP)
        cpu->gpr[16] = (uint32_t)(int16_t)cpu->gpr[16] * POINTS_PER_LEVEL;
    return 0;  /* the original runs */
}

/* Called once per main-loop pass (kongo_fps.c). */
void kongo_cheats_pass(void) {
    if (!g_macca && !g_mag) return;
    uint32_t b = game_block();
    if (!b) return;
    if (g_macca && psx_read_word(b + OFF_MACCA) != g_macca_seen) {
        psx_write_word(b + OFF_MACCA, MACCA_VALUE);
        g_macca_seen = MACCA_VALUE;
    }
    if (g_mag && psx_read_word(b + OFF_MAG) != MAG_VALUE) psx_write_word(b + OFF_MAG, MAG_VALUE);
}

/* 6. KONGO_CHEAT_DROPS: see the header. The two rolls of the battle overlay call the 0..255 roll 0x8004E780 from
 *    0x80123E58 (the demon's own item) and 0x80123EC8 (the Magic Stone / Jewel); both drop when the roll is <= r*r/2. */
#define SMT1_RAND8          0x8004E780u
#define SMT1_JAL_RAND8      0x0C0139E0u  /* jal 0x8004E780 */
#define SMT1_DROP_RA        0x80123E60u
#define SMT1_DROP2_RA       0x80123ED0u
static int g_drops;

static int rand8(CPUState *cpu) {
    uint32_t ra = cpu->gpr[31];
    if (g_drops && (ra == SMT1_DROP_RA || ra == SMT1_DROP2_RA) && psx_read_word(ra - 8) == SMT1_JAL_RAND8) {
        cpu->gpr[2] = 0;  /* the lowest roll: always under the drop rate */
        return 1;
    }
    return 0;
}

/* 7. KONGO_CHEAT_FIENDS: see the header. Script command 27 (0x80054378) jumps to label arg1 when the 0..255 roll is
 *    <= arg0; a fixed enemy point opens with "27 [0, label]" whose target block sets group 0/1 (commands 15/26, opcode
 *    bytes 0x4F/0x5A, two s16 args) to a fiend. The cheat takes that jump without the roll; the roll that picks which
 *    of the three fiends comes still runs. */
#define SMT1_SCRIPT_RJUMP   0x80054378u
#define SMT1_FIEND_FIRST    291  /* David; 292 Pale Rider; 293 Daisoujou */
#define SMT1_FIEND_LAST     293
static int g_fiends;

static int fiend_block(uint32_t t) {
    for (uint32_t k = 0; k < 0x40; k += 2) {
        uint16_t op = psx_read_half(t + k);
        if ((op == 0x024Fu || op == 0x025Au) && psx_read_half(t + k + 2) == 0x00CCu) {
            int16_t d = (int16_t)psx_read_half(t + k + 4);
            if (d >= SMT1_FIEND_FIRST && d <= SMT1_FIEND_LAST) return 1;
        }
    }
    return 0;
}

static int script_rjump(CPUState *cpu) {
    uint32_t c = cpu->gpr[4];
    if (psx_read_word(c + 0x60) != 0) return 0;
    uint32_t labels = psx_read_word(c + 0x10), base = psx_read_word(c + 0x0C);
    uint16_t lbl = psx_read_half(labels + 2 * psx_read_word(c + 0x64));
    if (!fiend_block(base + lbl)) return 0;
    psx_write_half(c + 0x8A, lbl);  /* what the command itself stores when the roll passes */
    psx_write_half(c + 0x88, lbl);
    return 1;
}

static int env_on(const char *n) {
    const char *v = getenv(n);
    return v && *v && *v != '0';
}

__attribute__((constructor)) static void kongo_cheats_register(void) {
    g_align = env_on("KONGO_CHEAT_ALIGN");
    g_macca = env_on("KONGO_CHEAT_MACCA");
    g_mag = env_on("KONGO_CHEAT_MAG");
    g_points = env_on("KONGO_CHEAT_POINTS");
    const char *x = getenv("KONGO_CHEAT_XP");
    if (x && *x) {
        long m = strtol(x, NULL, 10);
        if (m > 1 && m <= 9999) g_xp = (uint32_t)m;
    }
    if (g_align) func_override_add("kongo.cheat.align_lock", SMT1_ALIGN_ADD, align_add, 0);
    if (g_macca) func_override_add("kongo.cheat.macca", SMT1_MACCA_ADD, macca_add, 0);
    if (g_mag) func_override_add("kongo.cheat.mag", SMT1_MAG_ADD, mag_add, 0);
    if (g_points) func_override_add("kongo.cheat.level_points", SMT1_STAT_CALL, level_points, 0);
    if (g_xp > 1) func_override_add("kongo.cheat.exp", SMT1_EXP_LEVEL, exp_level, 0);
    g_drops = env_on("KONGO_CHEAT_DROPS");
    if (g_drops) func_override_add("kongo.cheat.rand8", SMT1_RAND8, rand8, 0);
    g_fiends = env_on("KONGO_CHEAT_FIENDS");
    if (g_fiends) func_override_add("kongo.cheat.fiends", SMT1_SCRIPT_RJUMP, script_rjump, 0);
}
