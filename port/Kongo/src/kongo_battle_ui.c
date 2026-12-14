/* [KONGO] T070 — battle interface changes (user 2026-12-07).
 *
 * 1. New humanoid battle icons. The status icons live in the interface sheet (DATA.BIN TIM, VRAM 704,256, 4-bit,
 *    sprite table 0x8009FC70 ids 0..0x17). Right before the game's PsyQ LoadImage (0x80092DA4) copies an image into
 *    VRAM, every icon of tools/textures/battle_icons.py that the image covers is swapped in the guest source buffer
 *    -- only when that icon still holds the stock pixels, so nothing else ever uploaded there is touched. The pixels
 *    the GPU receives are then the new ones, with or without the HD pack (extract.py applies the same patch, so the
 *    pack's hashes match).
 *
 * 4. Hero name colour by alignment (user 2026-12-07): Law blue, Chaos red, Neutral as it was. The English patch draws
 *    all sprite text (party panels, menus, status...) one glyph SPRT at a time from 0x80128F14 (its 0x8001D534 call
 *    returns to 0x801290BC, s2 = next character). A glyph that is part of the hero's name (record 0's name, as a whole
 *    word) gets the alignment colour instead of the neutral 0x808080 modulation. Alignment = what the STATUS screen
 *    shows (0x8004E600: record +0x62 high byte < 0x70 Law, < 0x90 Neutral, else Chaos).
 *
 * No host state: everything is read from and written to guest memory (rollback/savestate safe).
 */
#include <stdint.h>

#include "cpu_state.h"
#include "func_override.h"
#include "kongo_battle_icons.h"
#include "mod_plugins.h"

uint32_t psx_read_word(uint32_t addr);
uint16_t psx_read_half(uint32_t addr);
uint8_t psx_read_byte(uint32_t addr);

#define SMT1_LOAD_IMAGE 0x80092DA4u  /* PsyQ libgpu LoadImage(RECT *rect, u_long *pixels) */

static int icon_matches(uint32_t src, int stride, int ox, int oy, const uint16_t rows[16][4]) {
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 4; x++)
            if (psx_read_half(src + (uint32_t)(((oy + y) * stride + ox + x) * 2)) != rows[y][x])
                return 0;
    return 1;
}

static int smt1_load_image(CPUState *cpu) {
    uint32_t rect = cpu->gpr[4], src = cpu->gpr[5];
    int rx = (int16_t)psx_read_half(rect), ry = (int16_t)psx_read_half(rect + 2);
    int rw = (int16_t)psx_read_half(rect + 4), rh = (int16_t)psx_read_half(rect + 6);
    if (rw <= 0 || rh <= 0)
        return 0;
    for (int i = 0; i < KONGO_N_ICONS; i++) {
        const KongoIcon *ic = &k_kongo_icons[i];
        int vx = KONGO_SHEET_X + ic->u / 4, vy = KONGO_SHEET_Y + ic->v;  /* VRAM halfword position */
        int ox = vx - rx, oy = vy - ry;
        if (ox < 0 || oy < 0 || ox + 4 > rw || oy + 16 > rh)
            continue;
        if (!icon_matches(src, rw, ox, oy, ic->orig))
            continue;
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 4; x++)
                psx_write_half(src + (uint32_t)(((oy + y) * rw + ox + x) * 2), ic->repl[y][x]);
    }
    return 0;  /* the game's LoadImage runs on the patched buffer */
}

/* ---- 2. Enemy HP bars -------------------------------------------------------------------------------------------
 * Every enemy on the field gets the party panel's HP bar ("HP" label + red-orange bar that empties with damage) with
 * its current HP above it. They are drawn by the game's own panel routines, right after the battle draws that
 * enemy's status icon (task 0x801214B8, one per enemy, data +0x7C = combatant index): so they appear, hide and leave
 * exactly when the icons do. Each bar sits above its enemy's picture (3.), just over the picture's highest opaque row
 * (read from VRAM), never over the status icons. From 4 enemies on the bar narrows to the space between neighbouring
 * pictures (narrow_bar), so every bar stays over its own enemy.
 *
 * 3. Every enemy visible (user 2026-12-07). The game draws one picture for the whole group (task 0x80027094: one SPRT
 *    per frame through 0x8001D534, plus a second one when the image wraps the texture page). With more than one living
 *    enemy, that SPRT is drawn once per enemy, side by side (overlapping when they do not fit), each copy with the
 *    frame's own position, colour and animation, in the same ordering-table slot before the picture's draw mode.
 *    Only in battle (an enemy status icon task exists); a single enemy is left untouched. */
#define SMT1_SPRITE_DRAW   0x8001A830u  /* draws a sprite object (icons etc.); a0 = object */
#define SMT1_ICON_DRAW_RA  0x80121724u  /* return address of that call in the enemy icon task */
#define SMT1_ICON_DRAW_JAL 0x0C006A0Cu  /* jal 0x8001A830, at SMT1_ICON_DRAW_RA - 8 */
#define SMT1_PANEL_LABEL   0x80025A84u  /* (x, y, prims 0x14, bar) "HP"/"MP" label sprite */
#define SMT1_PANEL_NUMBER  0x80025B30u  /* (x, y, value, prims 0x3C) "%3d" in the panel digits */
#define SMT1_PANEL_BAR     0x80025C50u  /* (x, y, value, max, [sp+10] prims 0x54, [sp+14] bar) */
#define SMT1_DRAW_MODE     0x8001D478u  /* (0, dither, tpage, 0, [sp+10] OT slot, [sp+14] prim 0x0C) */
#define SMT1_BUFFER_INDEX  0x800B6D88u  /* $gp+0x12C: double-buffer index of the frame being built */
#define SMT1_GAME_BLOCK    0x800B72ACu  /* $gp+0x650: pointer to the combatant records (0x7C each, enemies 16..) */
#define SMT1_TASKS         0x800B7510u  /* task list, 128 x 0x40: +0 update function, +0x34 data */
#define SMT1_PICTURE_TASK  0x80027094u  /* big picture task (the enemy group picture in battle): data +0 SPRT */
#define SMT1_SPRT          0x8001D534u  /* (x, y, w, h, [10] u, [14] v, [18] colour, [1C] clut, [20] OT slot, [24] prim) */
#define SMT1_PICTURE_RA1   0x80027288u  /* return addresses of the picture task's two SPRT calls */
#define SMT1_PICTURE_RA2   0x8002734Cu
#define SMT1_COPY_RA       0x8002729Cu  /* return marker for the copies (not one of the two above) */
#define SMT1_ICON_TASK     0x801214B8u  /* enemy status icon task (battle overlay) */
#define SMT1_ICON_TASK_OP  0x27BDFFC0u  /* its first instruction: addiu sp, sp, -0x40 */
#define SMT1_GLYPH_RA      0x801290BCu  /* return address of the English patch's glyph SPRT call */
#define SMT1_NAME_OFFSET   0xBA8u       /* hero's name in the game block (0x8004E8B4(0)), 18 bytes */
#define ICON_BOTTOM        32           /* screen row under the top status icons */

#define FIRST_ENEMY 16
#define MAX_ENEMIES 8
#define PRIM_BYTES  0xC0u               /* label 0x14 + number 0x3C + bar 0x54 + draw mode 0x0C, rounded */
#define BAR_W       66                  /* the panel routine's bar width */
#define BAR_W_MIN   16                  /* narrowest bar (4+ enemies: the space between neighbours) */
#define BAR_W_LABEL 44                  /* narrower than this, the "HP" label is left out */

const uint16_t *gpu_get_vram(void);

static uint32_t g_prims = 0;  /* GPU-DMA reachable guest memory: [buffer][enemy] PRIM_BYTES */
static uint32_t g_copies = 0; /* GPU-DMA reachable: [buffer][sprt 1/2][copy] 0x14 SPRT */

static uint32_t record(int i) { return psx_read_word(SMT1_GAME_BLOCK) + (uint32_t)i * 0x7Cu; }

static int enemy_alive(int i) {  /* the icon task's own test: present and not dead/gone (0x8004CA5C, 0x8004C85C) */
    uint32_t r = record(i);
    return (int16_t)psx_read_half(r + 0x0C) != 0 && !(psx_read_half(r + 0x0E) & 0xC000u);
}

/* Where every living enemy stands (user 2026-12-14: a battle with two kinds of enemy froze the game).
 * An encounter can hold several groups, one picture each (task 0x80027094, data +0x1EC = its resting x, set by the
 * creator 0x80026FA0); enemies of a group share their demon id (record +0x10) and sit in consecutive records. All
 * living enemies get one slot in a row across the screen, group by group in record order, and the groups' pictures,
 * sorted by resting x (left to right), are matched to the groups in that same order. */
#define PICTURE_REST_X 0x1ECu
typedef struct {
    int n;                         /* living enemies (slots) */
    int groups;                    /* groups with a living enemy */
    int first[MAX_ENEMIES], count[MAX_ENEMIES];  /* per group: first slot, slots */
    int slot_of[MAX_ENEMIES];      /* per record 16..23: slot, -1 when not alive */
    uint32_t pic[MAX_ENEMIES];     /* per group: picture data (task +0x34), sorted by resting x; 0 if unmatched */
    int pictures;                  /* picture tasks found */
} Layout;

static void layout_get(Layout *L) {
    uint16_t id[MAX_ENEMIES];
    int gid[MAX_ENEMIES];
    L->n = L->groups = L->pictures = 0;
    for (int e = 0; e < MAX_ENEMIES; e++) {
        L->slot_of[e] = -1; L->pic[e] = 0; L->first[e] = L->count[e] = 0;
        gid[e] = -1;
        if (!enemy_alive(FIRST_ENEMY + e)) continue;
        uint16_t d = psx_read_half(record(FIRST_ENEMY + e) + 0x10);
        int g = 0;
        while (g < L->groups && id[g] != d) g++;
        if (g == L->groups) id[L->groups++] = d;
        gid[e] = g;
    }
    for (int g = 0; g < L->groups; g++) {
        L->first[g] = L->n;
        for (int e = 0; e < MAX_ENEMIES; e++)
            if (gid[e] == g) { L->slot_of[e] = L->n++; L->count[g]++; }
    }
    uint32_t pics[MAX_ENEMIES];
    for (int t = 0; t < 128 && L->pictures < MAX_ENEMIES; t++) {
        uint32_t task = SMT1_TASKS + (uint32_t)t * 0x40u;
        if (psx_read_word(task) != SMT1_PICTURE_TASK) continue;
        uint32_t p = psx_read_word(task + 0x34);
        if (p < 0x80010000u || p >= 0x80200000u || (psx_read_word(p + 4) >> 24) != 0x64u) continue;
        int k = L->pictures++;  /* insertion sort by resting x */
        while (k > 0 && (int16_t)psx_read_half(pics[k - 1] + PICTURE_REST_X) > (int16_t)psx_read_half(p + PICTURE_REST_X)) {
            pics[k] = pics[k - 1]; k--;
        }
        pics[k] = p;
    }
    if (L->pictures == L->groups)
        for (int g = 0; g < L->groups; g++) L->pic[g] = pics[g];
}

/* Horizontal distance between the centres of neighbouring copies of a w-wide picture, n copies within 304 pixels. */
static int copy_spacing(int n, int w) {
    if (n <= 1) return 0;
    int s = (304 - w) / (n - 1);
    return s < w + 2 ? s : w + 2;
}
static int copy_offset(int k, int n, int spacing) { return (2 * k - (n - 1)) * spacing / 2; }

static int in_battle(void) {
    if (psx_read_word(SMT1_ICON_TASK) != SMT1_ICON_TASK_OP) return 0;
    for (int t = 0; t < 128; t++)
        if (psx_read_word(SMT1_TASKS + (uint32_t)t * 0x40u) == SMT1_ICON_TASK) return 1;
    return 0;
}

/* Width of the widest enemy picture (0 when there is none): every slot of the row is that wide. */
static int picture_width(void) {
    int w = 0;
    for (int t = 0; t < 128; t++) {
        uint32_t task = SMT1_TASKS + (uint32_t)t * 0x40u;
        if (psx_read_word(task) != SMT1_PICTURE_TASK) continue;
        uint32_t p = psx_read_word(task + 0x34);
        if (p < 0x80010000u || p >= 0x80200000u || (psx_read_word(p + 4) >> 24) != 0x64u) continue;
        int pw = (int16_t)psx_read_half(p + 16);
        if (pw > w) w = pw;
    }
    return w;
}

/* Screen row of the enemy picture's highest opaque texel (falls back to below the icons). */
static int picture_top(void) {
    for (int t = 0; t < 128; t++) {
        uint32_t task = SMT1_TASKS + (uint32_t)t * 0x40u;
        if (psx_read_word(task) != SMT1_PICTURE_TASK) continue;
        uint32_t p = psx_read_word(task + 0x34);
        if ((psx_read_word(p + 4) >> 24) != 0x64u) continue;  /* SPRT */
        int sx = (int16_t)psx_read_half(p + 8) + 160, sy = (int16_t)psx_read_half(p + 10) + 70;
        int u0 = psx_read_byte(p + 12), v0 = psx_read_byte(p + 13);
        uint16_t clut = psx_read_half(p + 14);
        int w = (int16_t)psx_read_half(p + 16), h = (int16_t)psx_read_half(p + 18);
        uint32_t mode = psx_read_word(p + 0x2C);  /* the draw-mode prim beside it: E1 texture page */
        const uint16_t *vram = gpu_get_vram();
        if ((mode >> 24) != 0xE1u || !vram || w <= 0 || h <= 0 || sx > 320) continue;
        int tx = (int)(mode & 15u) * 64, ty = (int)((mode >> 4) & 1u) * 256, depth = (int)((mode >> 7) & 3u);
        int cx = (clut & 0x3F) * 16, cy = (clut >> 6) & 0x1FF;
        for (int y = 0; y < h; y++) {
            int vy = (ty + v0 + y) & 511;
            for (int x = 0; x < w; x++) {
                int u = (u0 + x) & 255, c;
                if (depth == 0) {
                    uint16_t hw = vram[vy * 1024 + ((tx + u / 4) & 1023)];
                    c = vram[cy * 1024 + cx + ((hw >> ((u & 3) * 4)) & 15)];
                } else if (depth == 1) {
                    uint16_t hw = vram[vy * 1024 + ((tx + u / 2) & 1023)];
                    c = vram[cy * 1024 + ((cx + ((hw >> ((u & 1) * 8)) & 255)) & 1023)];
                } else {
                    c = vram[vy * 1024 + ((tx + u) & 1023)];
                }
                if (c) return sy + y;
            }
        }
    }
    return ICON_BOTTOM + 40;
}

static uint32_t call(CPUState *cpu, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    return psx_mod_call_guest_uncharged(cpu, fn, SMT1_ICON_DRAW_RA, a0, a1, a2, a3, 0, 0);
}

/* The panel bar routine (0x80025C50) draws a fixed 66-pixel bar into its 0x54 prim bytes: +0x00 POLY_F4 (the empty
 * part, x at +8/+0xC/+0x10/+0x14), +0x18 POLY_G4 (the red-orange fill, x at +8/+0x10/+0x18/+0x20), +0x3C POLY_F4
 * (the frame, from x-1, 68 wide). Every x is squeezed toward the bar's left edge (prim coordinates are screen - 160)
 * so the same bar, fill proportion included, is w pixels wide. The prims are already in the ordering table; the GPU
 * reads them when the frame is sent. A prim the routine did not rewrite this frame is not linked, so squeezing its
 * old values again draws nothing. */
static void narrow_bar(uint32_t p, int left, int w) {
    static const uint8_t xs[] = {0x08, 0x0C, 0x10, 0x14,                 /* empty part */
                                 0x18 + 0x08, 0x18 + 0x10, 0x18 + 0x18, 0x18 + 0x20,  /* fill */
                                 0x3C + 0x08, 0x3C + 0x0C, 0x3C + 0x10, 0x3C + 0x14}; /* frame */
    for (unsigned i = 0; i < sizeof xs; i++) {
        int x = (int16_t)psx_read_half(p + xs[i]), d = x - left;
        if (d <= 0) continue;  /* the left edge and the frame's x-1 stay */
        psx_write_half(p + xs[i], (uint16_t)(left + (d * w + BAR_W / 2) / BAR_W));
    }
}

static void draw_enemy_bar(CPUState *cpu, int idx) {
    if (!g_prims && !(g_prims = psx_mod_alloc_gpu_dma_memory(2u * MAX_ENEMIES * PRIM_BYTES, 16)))
        return;
    if (idx < FIRST_ENEMY || idx >= FIRST_ENEMY + MAX_ENEMIES) return;
    Layout L;
    layout_get(&L);
    int slot = L.slot_of[idx - FIRST_ENEMY], n = L.n;
    if (slot < 0 || n == 0) return;

    /* One bar above each picture. Up to 3 enemies the stock 66-pixel bar fits; from 4 on the pictures sit closer and
     * the bar narrows to the space between neighbours (user 2026-12-14: they used to be stacked in one column). */
    int spacing = copy_spacing(n, picture_width()), bw = BAR_W;
    if (n > 1 && spacing - 4 < bw) bw = spacing - 4 < BAR_W_MIN ? BAR_W_MIN : spacing - 4;
    int bx = 160 + copy_offset(slot, n, spacing) - bw / 2;
    int by = picture_top() - 10;                          /* bar ends just above the picture */
    if (by - 12 < ICON_BOTTOM + 2) by = ICON_BOTTOM + 14; /* its number never over the status icons */

    uint32_t r = record(idx);
    int hp = (int16_t)psx_read_half(r + 0x16), maxhp = (int16_t)psx_read_half(r + 0x18);
    if (hp < 0) hp = 0;
    uint32_t buf = psx_read_word(SMT1_BUFFER_INDEX) & 1u;
    uint32_t m = g_prims + (buf * MAX_ENEMIES + (uint32_t)(idx - FIRST_ENEMY)) * PRIM_BYTES;

    uint32_t sp = cpu->gpr[29];
    cpu->gpr[29] = sp - 0x20u;  /* room for the stack arguments */
    if (bw >= BAR_W_LABEL)  /* (on a narrower bar the "HP" label alone would cover most of it) */
        call(cpu, SMT1_PANEL_LABEL, (uint32_t)(bx - 3), (uint32_t)(by - 3), m, 0);
    call(cpu, SMT1_PANEL_NUMBER, (uint32_t)(bx + bw / 2 - 15), (uint32_t)(by - 12), (uint32_t)hp, m + 0x14);
    psx_write_word(cpu->gpr[29] + 0x10, m + 0x50);
    psx_write_word(cpu->gpr[29] + 0x14, 0);
    call(cpu, SMT1_PANEL_BAR, (uint32_t)bx, (uint32_t)by, (uint32_t)hp, (uint32_t)maxhp);
    if (bw < BAR_W) narrow_bar(m + 0x50, bx - 160, bw);
    psx_write_word(cpu->gpr[29] + 0x10, 0x17);
    psx_write_word(cpu->gpr[29] + 0x14, m + 0xA4);
    call(cpu, SMT1_DRAW_MODE, 0, 1, 0x1B, 0);  /* inserted last = drawn first: the sheet's page for the sprites */
    cpu->gpr[29] = sp;
}

static int smt1_sprite_draw(CPUState *cpu) {
    if (cpu->gpr[31] != SMT1_ICON_DRAW_RA || psx_read_word(SMT1_ICON_DRAW_RA - 8) != SMT1_ICON_DRAW_JAL)
        return 0;
    uint32_t obj = cpu->gpr[4];
    func_override_call_original(cpu);
    if ((int16_t)psx_read_half(obj + 0x82) == 2)  /* icon settled (not dropping in / flying away) */
        draw_enemy_bar(cpu, (int16_t)psx_read_half(obj + 0x7C));
    return 1;
}

static int is_word_char(uint8_t c) { return (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z'); }

/* 1 when the character at cur belongs to an occurrence of the hero's name (a whole word). */
static int in_hero_name(uint32_t cur) {
    uint32_t name = psx_read_word(SMT1_GAME_BLOCK) + SMT1_NAME_OFFSET;
    int len = 0;
    while (len < 17 && psx_read_byte(name + (uint32_t)len)) len++;
    if (len == 0) return 0;
    for (int o = 0; o < len; o++) {
        uint32_t start = cur - (uint32_t)o;
        int k = 0;
        while (k < len && psx_read_byte(start + (uint32_t)k) == psx_read_byte(name + (uint32_t)k)) k++;
        if (k == len && !is_word_char(psx_read_byte(start - 1)) && !is_word_char(psx_read_byte(start + (uint32_t)len)))
            return 1;
    }
    return 0;
}

static int glyph_colour(CPUState *cpu) {
    if (psx_read_word(SMT1_GLYPH_RA - 8) != (0x0C000000u | (SMT1_SPRT >> 2 & 0x03FFFFFFu))) return 0;
    uint32_t a = psx_read_half(psx_read_word(SMT1_GAME_BLOCK) + 0x62) >> 8;  /* record 0 = the hero */
    uint32_t colour;
    /* 0x8001D534 stores the colour argument as R = byte 2, G = byte 1, B = byte 0 */
    if (a < 0x70) colour = 0x40u << 16 | 0x60u << 8 | 0xC8u;       /* Law: blue */
    else if (a < 0x90) return 0;                                  /* Neutral: the game's white */
    else colour = 0xD0u << 16 | 0x40u << 8 | 0x40u;               /* Chaos: red */
    uint32_t sp = cpu->gpr[29], c = psx_read_word(sp + 0x18);
    if ((c & 0xFFFFFFu) != 0x808080u || !in_hero_name(cpu->gpr[18] - 1)) return 0;
    psx_write_word(sp + 0x18, (c & 0xFF000000u) | colour);
    return 0;  /* the SPRT is built with the new colour */
}

/* The picture task's SPRT: drawn as given, moved to its group's first slot, then once more for every other enemy of
 * that group. Each copy has its own prim, picked by (frame buffer, which of the task's two SPRTs, slot): the slot is
 * unique across groups, so no prim is ever linked twice into one frame's ordering table. Before 2026-12-14 the copy
 * prim was picked by the copy's rank alone, so with two groups both pictures linked the same prims: the GPU list
 * became a loop and the game froze drawing it forever (user's recording: 4 + 4 enemies of two kinds). */
static uint32_t s_copy_frame[2u * 2u * MAX_ENEMIES];  /* frame serial a copy prim was last linked in (loop guard) */
static uint32_t s_frame_serial = 1, s_frame_buf = 2u;

static int smt1_sprt(CPUState *cpu) {
    uint32_t ra = cpu->gpr[31];
    if (ra == SMT1_GLYPH_RA) return glyph_colour(cpu);
    if (ra != SMT1_PICTURE_RA1 && ra != SMT1_PICTURE_RA2) return 0;
    if (psx_read_word(ra - 8) != (0x0C000000u | (SMT1_SPRT >> 2 & 0x03FFFFFFu)) || !in_battle()) return 0;
    Layout L;
    layout_get(&L);
    const int n = L.n;
    if (n <= 1 || n > MAX_ENEMIES || L.groups == 0) return 0;
    const uint32_t sp = cpu->gpr[29], prim = psx_read_word(sp + 0x24);
    int g = 0;
    if (L.groups > 1) {  /* which group's picture is drawing: the prim lives in its task data (0x1FC bytes) */
        for (g = 0; g < L.groups; g++)
            if (L.pic[g] && prim >= L.pic[g] && prim < L.pic[g] + 0x1FCu) break;
        if (g == L.groups) return 0;  /* not matched: the game draws its own picture, no copies */
    }
    if (!g_copies && !(g_copies = psx_mod_alloc_gpu_dma_memory(2u * 2u * MAX_ENEMIES * 0x14u, 16)))
        return 0;
    const int x = (int16_t)cpu->gpr[4], w = (int16_t)cpu->gpr[6] + 1;
    const uint32_t a1 = cpu->gpr[5], a2 = cpu->gpr[6], a3 = cpu->gpr[7];
    uint32_t args[6];
    for (int i = 0; i < 6; i++) args[i] = psx_read_word(sp + 0x10u + 4u * (uint32_t)i);
    const uint32_t buf = psx_read_word(SMT1_BUFFER_INDEX) & 1u;
    const uint32_t which = ra == SMT1_PICTURE_RA2 ? 1u : 0u;
    if (buf != s_frame_buf) { s_frame_buf = buf; s_frame_serial++; }
    /* One group: the copies spread around the game's own x (its slide-in animation included). Several: each slot's
     * place in the row, plus how far the game has moved this picture from its resting x. */
    const int spacing = copy_spacing(n, L.groups > 1 ? picture_width() : w);
    const int rest = L.groups > 1 ? (int16_t)psx_read_half(L.pic[g] + PICTURE_REST_X) : 0;
    const int first = L.first[g], last = L.first[g] + L.count[g];
#define SLOT_X(j) (L.groups > 1 ? x - rest + 160 - w / 2 + copy_offset((j), n, spacing) : x + copy_offset((j), n, spacing))

    cpu->gpr[4] = (uint32_t)SLOT_X(first);
    func_override_call_original(cpu);                     /* the game's own SPRT, the group's first enemy */
    cpu->gpr[29] = sp - 0x28u;
    for (int j = first + 1; j < last; j++) {
        const uint32_t c = (buf * 2u + which) * MAX_ENEMIES + (uint32_t)j;
        if (s_copy_frame[c] == s_frame_serial) continue;  /* already linked this frame: never link a prim twice */
        s_copy_frame[c] = s_frame_serial;
        const uint32_t nsp = cpu->gpr[29];
        for (int i = 0; i < 5; i++) psx_write_word(nsp + 0x10u + 4u * (uint32_t)i, args[i]);
        psx_write_word(nsp + 0x24, g_copies + c * 0x14u);
        psx_mod_call_guest_uncharged(cpu, SMT1_SPRT, SMT1_COPY_RA, (uint32_t)SLOT_X(j), a1, a2, a3, 0, 0);
    }
#undef SLOT_X
    cpu->gpr[29] = sp;
    return 1;
}

__attribute__((constructor)) static void kongo_battle_ui_register(void) {
    func_override_add("kongo.battle.icons", SMT1_LOAD_IMAGE, smt1_load_image, 0);
    func_override_add("kongo.battle.hp_bars", SMT1_SPRITE_DRAW, smt1_sprite_draw, 0);
    func_override_add("kongo.battle.all_enemies", SMT1_SPRT, smt1_sprt, 0);
}
