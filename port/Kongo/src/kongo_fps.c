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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"

uint32_t psx_read_word(uint32_t addr);  /* runtime memory bus (psx_direct_memory.h); writes are in cpu_state.h */
uint16_t psx_read_half(uint32_t addr);
uint8_t psx_read_byte(uint32_t addr);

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
#define ST_SCENE  4           /* word: 1 = the current pass belongs to a converted scene (every pass is a game step) */

/* Converted scenes (docs/dev/FPS60_NOTES.md). In a converted scene every pass runs the whole game step and the
 * per-step quantities of that scene are halved by the hooks below; elsewhere in-between passes skip the step. */
#define SMT1_TASK_POOL_HEAD 0x800B73C0u  /* $gp + 0x764: pointer to the task list head pointer */
#define SMT1_FIELD_TASK     0x80028714u  /* 3D field view task (first-person dungeon/town view) */
#define SMT1_FIELD_PAUSED   0x80028904u  /* the same task while a menu / the automap is open over the field */
#define SMT1_FIELD_PTR      0x800B7404u  /* $gp + 0x7A8: field struct B */
#define SMT1_MOTION_STEP    0x8003102Cu  /* one step of the field motion state machine (walk, turn, waits) */
/* field struct offsets */
#define F_SPEED   0x5BA0u  /* h: units per step of the current walk/turn (turn 128 = 90 deg in 8 steps, walk 100) */
#define F_WAIT    0x5BB0u  /* h: countdown wait (steps) */
#define F_MODE6   0x5BA6u  /* h: sub-state; 3, 4 and 6 are timed (counters advance per step) */
#define F_FLAGS   0x5BB4u  /* b: bit 0 = scripted path mode */
#define F_PAUSE   0x5BC0u  /* h: settle counter after a walk/turn (counts steps 1..5) */
/* 3D view HUD animations that count game steps (found with tools/dev/ram_speed.py) */
#define SMT1_PAD_STATE       0x800B97F8u  /* 2 ports x 12 bytes: +0 held last step, +2 held, +4 pressed with key
                                            repeat, +6 newly pressed, +8 repeat counter (b), +9 repeat delay (b) */
#define SMT1_AUTOMAP_TASK    0x8003BCA0u  /* automap player marker: blinks every 10 steps (counter below) */
#define SMT1_MAP_BLOCK_PTR   0x800B743Cu  /* $gp + 0x7E0 -> map block; +0x161E h: marker blink counter */
#define SMT1_MAP_MARKER      0x800B7438u  /* $gp + 0x7DC b: marker sprite (0x22 = hidden phase) */
#define SMT1_CHANGE_CURSOR   0x800682E8u  /* CHANGE menu cursor: a0 = task, *(task+0x34) + 0x7C h = colour pulse
                                            counter (0..14, +1 per step) */
#define SMT1_ANIM8X8        0x80022AD8u  /* (a0, a1) byte pair: a1++ each call, wraps at 8 into a0++; returns *a0
                                            (HUD moon frame, task 800228D8) */
#define SMT1_HUD_SPIN       0x80023C58u  /* draws a spinning HUD part; arg 5 (stack +0x10) -> angle h, minus a
                                            per-step amount, wraps to 0x1000 below 0 (tasks 80023AB8 and 8002398x) */

/* Task callbacks of the scenes converted and measured so far (docs/dev/FPS60_NOTES.md): the 3D field view (standing,
 * turning, walking), the command bar, the COMP submenu, the automap and the first screen of every other menu. A pass is converted only while the field task
 * exists and every running task is in this list: any other task (dialog, event, battle, other menus) keeps the
 * original behaviour until it has been measured and added. Sub-screens of the menus (target lists, item use,
 * equipment choice, demon lists) start other tasks and so stay at the original rate until measured. */
static const uint32_t k_converted_tasks[] = {
    /* 3D field view */
    0x800142A4u, 0x800143DCu, 0x80028714u, 0x800389C4u, 0x80038F64u, 0x80039698u, 0x800687FCu, 0x80037C04u,
    0x8004461Cu, 0x80025504u, 0x800228D8u, 0x80022C98u, 0x80022F6Cu, 0x80023AB8u, 0x800232C8u, 0x800246B0u,
    0x8001FA28u, 0x80024040u,
    /* command bar over the field */
    0x80028904u, 0x80117F44u, 0x8011847Cu, 0x8006AC74u, 0x80044D7Cu,
    /* COMP submenu */
    0x801185E4u, 0x80066A2Cu, 0x80067E0Cu, 0x80068CA0u, 0x8001E7CCu,
    /* automap */
    0x8003DE14u, 0x80028350u, 0x8003CAC0u, 0x8003B304u, 0x8003BCA0u, 0x8003C810u, 0x8003B78Cu,
    /* message window (COMP items, MAGIC, STATUS, CHANGE prompts) */
    0x8002103Cu,
    /* MAGIC, ITEM, EQUIP, STATUS, CHANGE (first screen of each) */
    0x8011F720u, 0x8011D8E8u, 0x8004340Cu, 0x8011B9ACu, 0x8011CF54u, 0x8006C570u, 0x8006808Cu, 0x8006D800u,
};

static int scene_converted(void) {
    int field = 0;
    uint32_t t = psx_read_word(psx_read_word(SMT1_TASK_POOL_HEAD));
    for (int n = 0; n < 130 && t; n++) {
        const uint32_t next = psx_read_word(t + 0x14);
        if (next == 0xFFFFFFFFu) break;
        const uint32_t cb = psx_read_word(t + 0x20) == 1 ? psx_read_word(t + 0x08) : psx_read_word(t);
        const int dying = psx_read_word(t + 0x28) == 2;
        t = next;
        if (!cb || dying) continue;  /* sleeping, or waiting for the reaper */
        if (cb == SMT1_FIELD_TASK || cb == SMT1_FIELD_PAUSED) field = 1;
        int known = 0;
        for (size_t k = 0; k < sizeof k_converted_tasks / sizeof k_converted_tasks[0]; k++)
            if (k_converted_tasks[k] == cb) { known = 1; break; }
        if (!known) return 0;
    }
    return field;
}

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

/* Dev tools (T022), read by tools/dev/ram_tasks.py and tools/dev/ram_diff.py:
 *   KONGO_RAM_DUMP=<file>                main RAM (2 MiB) every 60 main-loop passes; <file>.tmp then renamed
 *   KONGO_RAM_SEQ=<dir>;<first>;<count>  main RAM at passes first..first+count-1 (counted from boot) as
 *                                        <dir>/seq_NNN.bin, one file per pass
 *   KONGO_RAM_WATCH=<file>,<addr>,<len>  appends, every pass, the pass number (u32) and <len> bytes at <addr> */
static void dev_write_ram(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    static uint32_t buf[0x80000];
    for (uint32_t i = 0; i < 0x80000u; i++) buf[i] = psx_read_word(0x80000000u + i * 4u);
    const size_t ok = fwrite(buf, 4, 0x80000u, f);
    fclose(f);
    if (ok == 0x80000u) { remove(path); rename(tmp, path); }
}

static void dev_ram_dump(void) {
    static int init = 0;
    static const char *path;
    static char seq_dir[900];
    static unsigned seq_first, seq_count, passes, watch_addr, watch_len;
    static FILE *watch;
    if (!init) {
        init = 1;
        path = getenv("KONGO_RAM_DUMP");
        const char *q = getenv("KONGO_RAM_SEQ");
        if (q && sscanf(q, "%899[^;];%u;%u", seq_dir, &seq_first, &seq_count) != 3) seq_count = 0;
        const char *w = getenv("KONGO_RAM_WATCH");
        char wpath[900];
        if (w && sscanf(w, "%899[^,],%x,%u", wpath, &watch_addr, &watch_len) == 3 && watch_len && watch_len <= 4096)
            watch = fopen(wpath, "wb");
    }
    if (watch) {
        uint8_t buf[4096 + 4];
        memcpy(buf, &passes, 4);
        for (unsigned i = 0; i < watch_len; i++) buf[4 + i] = psx_read_byte(watch_addr + i);
        fwrite(buf, 1, 4 + watch_len, watch);
        fflush(watch);
    }
    const unsigned n = passes++;
    if (path && *path && n % 60u == 0) dev_write_ram(path);
    if (seq_count && n >= seq_first && n < seq_first + seq_count) {
        char p[1024];
        snprintf(p, sizeof p, "%s/seq_%03u.bin", seq_dir, n - seq_first);
        dev_write_ram(p);
    }
}

/* Dev (T022): KONGO_FPS60_SCENE=all treats every scene as converted, to measure unconverted scenes at 60 with
 * tools/dev/ram_speed.py. Never set by the launcher. */
static int dev_all_scenes(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("KONGO_FPS60_SCENE"); v = (e && !strcmp(e, "all")) ? 1 : 0; }
    return v;
}

/* Key repeat counts game steps. On the in-between pass of a converted scene the pad is read (new presses count at
 * once) but a key that stays held neither advances the repeat counter nor fires a repeat: repeats keep the original
 * timing. Called from the loop hook with the pad call's arguments; runs the original itself. */
static int smt1_pad_in_between(CPUState *cpu) {
    uint8_t cnt[2], dly[2];
    uint16_t prev[2];
    for (int p = 0; p < 2; p++) {
        const uint32_t a = SMT1_PAD_STATE + 12u * (uint32_t)p;
        prev[p] = psx_read_half(a);
        cnt[p] = psx_read_byte(a + 8);
        dly[p] = psx_read_byte(a + 9);
    }
    func_override_call_original(cpu);
    for (int p = 0; p < 2; p++) {
        const uint32_t a = SMT1_PAD_STATE + 12u * (uint32_t)p;
        if (!(psx_read_half(a + 2) & prev[p])) continue;  /* not the "still held" path */
        psx_write_byte(a + 8, cnt[p]);
        psx_write_byte(a + 9, dly[p]);
        psx_write_half(a + 4, 0);
    }
    return 1;
}

void kongo_bgm_pass(void);  /* kongo_bgm.c (T071) */
void kongo_cheats_pass(void);  /* kongo_cheats.c (T073) */

/* One hook for all loop calls: which call it is comes from the return address. Returning 1 skips the call. */
static int smt1_loop_call(CPUState *cpu) {
    const uint32_t ra = cpu->gpr[31];
    if (ra == k_loop[0].ra) { dev_ram_dump(); kongo_bgm_pass(); kongo_cheats_pass(); }
    if (!kongo_fps60()) return 0;
    for (int i = 0; i < N_LOOP; i++) {
        if (k_loop[i].ra != ra) continue;
        uint32_t parity = psx_read_word(g_state + ST_PARITY);
        if (i == 0) {  /* first call of the pass: a new pass begins; the scene is fixed for the whole pass */
            parity ^= 1u;
            psx_write_word(g_state + ST_PARITY, parity);
            psx_write_word(g_state + ST_SCENE, (dev_all_scenes() || scene_converted()) ? 1u : 0u);
        }
        if (!psx_read_word(g_state + ST_SCENE)) return parity ? 1 : 0;
        if (i == 0 && parity) return smt1_pad_in_between(cpu);
        return 0;  /* converted scene: every pass is a full step */
    }
    return 0;  /* called from elsewhere: untouched */
}

/* Field motion (walk / turn / settle) at 60 steps per second. Distance-driven parts move F_SPEED per step: the two
 * passes of one original step each move half (odd speeds split exactly, so positions and angles land on the same
 * values as at 30). Time-driven parts (settle counter, waits, timed sub-states) advance only on the main pass. */
static int smt1_motion_step(CPUState *cpu) {
    if (!kongo_fps60() || !psx_read_word(g_state + ST_SCENE)) return 0;
    const uint32_t b = psx_read_word(SMT1_FIELD_PTR);
    const int in_between = (int)psx_read_word(g_state + ST_PARITY);
    const int16_t mode = (int16_t)psx_read_half(b + F_MODE6);
    const int timed = (int16_t)psx_read_half(b + F_PAUSE) != 0 || (int16_t)psx_read_half(b + F_WAIT) != 0 ||
                      (psx_read_byte(b + F_FLAGS) & 1u) || mode == 3 || mode == 4 || mode == 6;
    if (timed) {
        if (in_between) return 1;  /* skipped: the timed part keeps the original 30 per second */
        return 0;
    }
    const uint16_t full = psx_read_half(b + F_SPEED);
    const uint16_t half = in_between ? (uint16_t)((int16_t)full / 2) : (uint16_t)((int16_t)full - (int16_t)full / 2);
    psx_write_half(b + F_SPEED, half);
    func_override_call_original(cpu);
    if (psx_read_half(b + F_SPEED) == half) psx_write_half(b + F_SPEED, full);  /* unless the step set a new speed */
    return 1;
}

static int in_converted_pass(int *in_between) {
    if (!kongo_fps60() || !psx_read_word(g_state + ST_SCENE)) return 0;
    *in_between = (int)psx_read_word(g_state + ST_PARITY);
    return 1;
}

/* Step-counted animation (the HUD moon's frame): advances on the main pass only, so it keeps the original speed. The
 * function returns the current frame (*a0), which the caller uses to pick the sprite: a skipped call still returns it. */
static int smt1_anim8x8(CPUState *cpu) {
    int in_between;
    if (!in_converted_pass(&in_between) || !in_between) return 0;
    cpu->gpr[2] = psx_read_byte(cpu->gpr[4]);
    return 1;
}

/* Spinning HUD part: drawn every pass, turned half of the original per-step amount on each pass. */
static int smt1_hud_spin(CPUState *cpu) {
    int in_between;
    if (!in_converted_pass(&in_between)) return 0;
    const uint32_t ang = psx_read_word(cpu->gpr[29] + 0x10);
    const int32_t before = (int16_t)psx_read_half(ang);
    func_override_call_original(cpu);
    const int32_t after = (int16_t)psx_read_half(ang);
    if (after <= before) {  /* no wrap: redo the turn with half the amount (the wrap to 0x1000 stays the game's) */
        const int32_t d = before - after;
        int32_t v = before - (in_between ? d / 2 : d - d / 2);
        if (v < 0) v = 0x1000;
        psx_write_half(ang, (uint16_t)v);
    }
    return 1;
}

/* Automap: the task runs (and draws) every pass; on the in-between pass the blink counter and the marker sprite are
 * put back, so the marker keeps blinking every 10 original steps. */
static int smt1_automap_task(CPUState *cpu) {
    int in_between;
    if (!in_converted_pass(&in_between) || !in_between) return 0;
    const uint32_t blk = psx_read_word(SMT1_MAP_BLOCK_PTR);
    const uint16_t cnt = psx_read_half(blk + 0x161Eu);
    const uint8_t marker = psx_read_byte(SMT1_MAP_MARKER);
    func_override_call_original(cpu);
    if (psx_read_word(SMT1_MAP_BLOCK_PTR) == blk) psx_write_half(blk + 0x161Eu, cnt);
    psx_write_byte(SMT1_MAP_MARKER, marker);
    return 1;
}

/* CHANGE menu cursor: drawn every pass; its colour pulse counter only advances on the main pass. */
static int smt1_change_cursor(CPUState *cpu) {
    int in_between;
    if (!in_converted_pass(&in_between) || !in_between) return 0;
    const uint32_t data = psx_read_word(cpu->gpr[4] + 0x34u);
    const uint16_t pulse = psx_read_half(data + 0x7Cu);
    func_override_call_original(cpu);
    psx_write_half(data + 0x7Cu, pulse);
    return 1;
}

__attribute__((constructor)) static void kongo_fps_register(void) {
    func_override_add("kongo.fps60.main_vsync", SMT1_VSYNC, smt1_vsync, 0);
    for (int i = 0; i < N_LOOP; i++)
        func_override_add(k_loop[i].id, k_loop[i].func, smt1_loop_call, 0);
    func_override_add("kongo.fps60.motion_step", SMT1_MOTION_STEP, smt1_motion_step, FO_CREDIT_SELF);
    func_override_add("kongo.fps60.anim8x8", SMT1_ANIM8X8, smt1_anim8x8, 0);
    func_override_add("kongo.fps60.automap", SMT1_AUTOMAP_TASK, smt1_automap_task, FO_CREDIT_SELF);
    func_override_add("kongo.fps60.change_cursor", SMT1_CHANGE_CURSOR, smt1_change_cursor, FO_CREDIT_SELF);
    func_override_add("kongo.fps60.hud_spin", SMT1_HUD_SPIN, smt1_hud_spin, FO_CREDIT_SELF);
}
