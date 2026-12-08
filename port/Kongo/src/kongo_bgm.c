/* [KONGO] T071 — battle music remix.
 *
 * The music of common battles (song 0x0C, a SEQ that DATA.BIN holds at 0x1473E28) is replaced by a remix made by
 * Tonica ★GF★ (https://youtu.be/rZcbfJxa5Us). tools/music/make_music.py turns the remix into
 * <exe dir>/music/battle_remix.kbgm (stereo S16 44100 Hz, loudness matched to the game's music, loop points).
 *
 * The game's sound layer reaches its SEQ player through small wrappers (0x8003F620..0x8003F6E8); its song request
 * task (0x80040284) stops and closes the current SEQ, opens the new one and plays it (measured 2026-12-07: Fight
 * requests song 0x0C, the victory fanfare 0x0B stops and closes it). Here:
 *   open: if the SEQ data is the battle song, its notes are silenced in guest RAM (every note-on velocity and every
 *         channel volume, CC7, set to 0; the timing, loops and length stay, so the game sees the song playing as
 *         before: a SEQ that is not played at all gets closed by the sound task) and its access number is kept;
 *   play: the remix starts from the beginning; pause/stop/close of that access number pause or stop it.
 * The remix is mixed into the SPU output (spu_set_pcm_overlay) on the emulation thread, after the game's own mix and
 * before the host volume, so the launcher volume applies to it too.
 * KONGO_BATTLE_MUSIC=original (launcher: Audio tab) keeps the game's own battle music; so does a missing file.
 * Dev: KONGO_WAV=<file> appends the final mix as raw stereo S16 44100 Hz (ffmpeg -f s16le -ar 44100 -ac 2 -i ...).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "cpu_state.h"
#include "func_override.h"
#include "spu.h"

uint32_t psx_read_word(uint32_t addr);
uint8_t psx_read_byte(uint32_t addr);

#define SND_SEQ_OPEN   0x8003F620u  /* (seq data, vab id) -> open, returns the access number */
#define SND_SEQ_CLOSE  0x8003F648u  /* (access) -> close */
#define SND_SEQ_LOOP   0x8003F66Cu  /* (access) -> play, repeat forever */
#define SND_SEQ_ONCE   0x8003F698u  /* (access) -> play once */
#define SND_SEQ_STOP   0x8003F6C4u  /* (access) -> stop */
#define SND_SEQ_PAUSE  0x8003F6E8u  /* (access) -> pause */

#define SEQ_HEADER 15u              /* "pQES", version, resolution, tempo, time signature */
#define SEQ_MAX    0x10000u
#define SIG_BYTES  64u

/* First 64 bytes of the battle song's SEQ (DATA.BIN 0x1473E28, 15984 bytes; unique on the disc). */
static const uint32_t k_battle_seq[SIG_BYTES / 4] = {
    0x53455170u, 0x01000000u, 0xBB06E001u, 0x00020458u, 0xC10000C0u, 0x02C20001u, 0x0003C300u, 0xC50004C4u,
    0x07B00205u, 0x07B1007Fu, 0x07B2007Fu, 0x07B3007Fu, 0x07B4007Fu, 0x07B5007Fu, 0x3690027Fu, 0x3E91003Cu};

#define XFADE 2205u  /* 50 ms crossfade at the loop jump */

static int16_t *g_pcm;           /* the remix, stereo */
static uint32_t g_frames, g_loop_start, g_loop_end;
static int g_enabled = -1;       /* -1: not loaded yet */
static int g_access = -1;        /* access number of the open battle SEQ */
static uint32_t g_seq;           /* its SEQ data in guest RAM */
static int g_playing;
static uint32_t g_pos;
static uint8_t g_sig_muted[SIG_BYTES];  /* the signature after silencing */
static FILE *g_wav;

/* Walks a SEQ event stream (standard MIDI events with running status; meta FF 51 tempo without length byte, FF 2F
 * end) and silences it: note-on velocity 0 (= note off) and CC7 value 0. Stops at the end of the buffer.
 * Returns the number of bytes used, 0 if the stream is not understood. */
static uint32_t seq_silence(uint8_t *s, uint32_t n) {
    uint32_t p = SEQ_HEADER;
    uint8_t st = 0;
    while (p < n) {
        while (p < n && (s[p++] & 0x80u)) {}  /* delta time */
        if (p >= n) break;
        if (s[p] & 0x80u) st = s[p++];
        if (st == 0xFFu) {
            if (p >= n) break;
            const uint8_t t = s[p++];
            if (t == 0x2Fu) return p;
            if (t != 0x51u) return 0;
            p += 3u;
            continue;
        }
        const uint8_t hi = st & 0xF0u;
        if (hi == 0xC0u || hi == 0xD0u) { p += 1u; continue; }
        if (hi < 0x80u) return 0;
        if (p + 1u < n) {
            if (hi == 0x90u) s[p + 1u] = 0;
            if (hi == 0xB0u && s[p] == 7u) s[p + 1u] = 0;
        }
        p += 2u;
    }
    return n;
}

static int load_remix(void) {
    const char *m = getenv("KONGO_BATTLE_MUSIC");
    if (m && !strcmp(m, "original")) return 0;
    wchar_t path[MAX_PATH + 32];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return 0;
    while (n && path[n - 1] != L'\\' && path[n - 1] != L'/') n--;
    wcscpy(path + n, L"music\\battle_remix.kbgm");
    FILE *f = _wfopen(path, L"rb");
    if (!f) return 0;
    uint32_t h[5];
    int ok = fread(h, 4, 5, f) == 5 && h[0] == 0x4D47424Bu /* "KBGM" */ && h[1] == 44100u && h[2] > XFADE &&
             h[2] < 44100u * 1200u && h[3] < h[4] && h[4] <= h[2] && h[4] - h[3] > XFADE;
    if (ok) {
        g_pcm = malloc((size_t)h[2] * 4u);
        ok = g_pcm && fread(g_pcm, 4, h[2], f) == h[2];
    }
    fclose(f);
    if (!ok) { free(g_pcm); g_pcm = NULL; return 0; }
    g_frames = h[2]; g_loop_start = h[3]; g_loop_end = h[4];
    memcpy(g_sig_muted, k_battle_seq, SIG_BYTES);
    seq_silence(g_sig_muted, SIG_BYTES);
    return 1;
}

static int enabled(void) {
    if (g_enabled < 0) g_enabled = load_remix();
    return g_enabled;
}

static int16_t sat16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static void bgm_mix(int16_t *stereo, uint32_t frames) {
    if (g_playing && g_pcm) {
        for (uint32_t i = 0; i < frames; i++) {
            int32_t l = g_pcm[g_pos * 2], r = g_pcm[g_pos * 2 + 1];
            const uint32_t left = g_loop_end - g_pos;  /* the last XFADE frames blend into the loop start */
            if (left <= XFADE) {
                const uint32_t j = g_loop_start + (XFADE - left);
                const int32_t t = (int32_t)(XFADE - left), u = (int32_t)left;
                l = (l * u + g_pcm[j * 2] * t) / (int32_t)XFADE;
                r = (r * u + g_pcm[j * 2 + 1] * t) / (int32_t)XFADE;
            }
            stereo[i * 2] = sat16(stereo[i * 2] + l);
            stereo[i * 2 + 1] = sat16(stereo[i * 2 + 1] + r);
            if (++g_pos >= g_loop_end) g_pos = g_loop_start + XFADE;
        }
    }
    if (g_wav) fwrite(stereo, 4, frames, g_wav);
}

/* 0: not the battle song, 1: the original data, 2: already silenced. */
static int seq_kind(uint32_t addr) {
    if ((addr & 3u) || (addr & 0x1FFFFFu) > 0x200000u - SIG_BYTES) return 0;
    int orig = 1, muted = 1;
    for (unsigned i = 0; i < SIG_BYTES / 4u; i++) {
        const uint32_t w = psx_read_word(addr + i * 4u);
        uint32_t m;
        memcpy(&m, g_sig_muted + i * 4u, 4);
        orig &= w == k_battle_seq[i];
        muted &= w == m;
    }
    return orig ? 1 : muted ? 2 : 0;
}

static void silence_guest(uint32_t addr) {
    static uint8_t buf[SEQ_MAX], was[SEQ_MAX];
    const uint32_t room = 0x200000u - (addr & 0x1FFFFFu);
    const uint32_t n = room < SEQ_MAX ? room : SEQ_MAX;
    for (uint32_t i = 0; i < n; i++) was[i] = buf[i] = psx_read_byte(addr + i);
    const uint32_t used = seq_silence(buf, n);
    for (uint32_t i = 0; i < used; i++)
        if (buf[i] != was[i]) psx_write_byte(addr + i, buf[i]);
}

static int16_t arg16(uint32_t v) { return (int16_t)(v & 0xFFFFu); }  /* the wrappers take shorts */

static int snd_open(CPUState *cpu) {
    const uint32_t seq = cpu->gpr[4];
    const int kind = enabled() ? seq_kind(seq) : 0;
    if (kind == 1) silence_guest(seq);
    func_override_call_original(cpu);
    const int access = arg16(cpu->gpr[2]);
    if (access == g_access) { g_access = -1; g_playing = 0; }  /* the number was reused for another SEQ */
    if (access >= 0 && kind) { g_access = access; g_seq = seq; g_pos = 0; g_playing = 0; }
    return 1;
}

static int snd_play(CPUState *cpu) {
    if (g_access >= 0 && arg16(cpu->gpr[4]) == g_access) g_playing = 1;
    return 0;
}

static int snd_stop(CPUState *cpu) {
    if (g_access >= 0 && arg16(cpu->gpr[4]) == g_access) { g_playing = 0; g_pos = 0; }
    return 0;
}

static int snd_close(CPUState *cpu) {
    if (g_access >= 0 && arg16(cpu->gpr[4]) == g_access) { g_playing = 0; g_access = -1; }
    return 0;
}

static int snd_pause(CPUState *cpu) {
    if (g_access >= 0 && arg16(cpu->gpr[4]) == g_access) g_playing = 0;  /* the next play resumes at g_pos */
    return 0;
}

/* Called once per main-loop pass (kongo_fps.c). The runtime clears the PCM overlay when a mod plan activates,
 * so it is set again on every pass. */
void kongo_bgm_pass(void) {
    static int init;
    if (!init) {
        init = 1;
        const char *w = getenv("KONGO_WAV");
        if (w && *w) g_wav = fopen(w, "wb");
    }
    if (g_access >= 0 && !seq_kind(g_seq)) { g_access = -1; g_playing = 0; }  /* a save state was loaded */
    spu_set_pcm_overlay(bgm_mix);
}

__attribute__((constructor)) static void kongo_bgm_register(void) {
    func_override_add("kongo.bgm.open", SND_SEQ_OPEN, snd_open, 0);
    func_override_add("kongo.bgm.play_loop", SND_SEQ_LOOP, snd_play, 0);
    func_override_add("kongo.bgm.play_once", SND_SEQ_ONCE, snd_play, 0);
    func_override_add("kongo.bgm.stop", SND_SEQ_STOP, snd_stop, 0);
    func_override_add("kongo.bgm.close", SND_SEQ_CLOSE, snd_close, 0);
    func_override_add("kongo.bgm.pause", SND_SEQ_PAUSE, snd_pause, 0);
}
