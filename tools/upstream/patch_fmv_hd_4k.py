#!/usr/bin/env python3
"""[KONGO] T042: make the HD movie player work with Kongo's 4K pack (3840x2160 JPEG frames, 30 per second).

1. Decode budget. FMV_DECODE_MAX (256 MiB) holds 7 decoded 4K frames (31.6 MiB RGBA each), but the player keeps a
   ring of FMV_RING (32) frames and asks for 28 ahead: once the budget is full every further frame is marked failed
   and never retried, and the native frame shows instead (measured: 402 of 860 refreshes of ATLUS). The budget now
   holds the whole ring at 4K (1152 MiB; used only while a movie plays).

2. Sector window tolerance. The runtime accepts source frame f only while the delivered CD sector is inside [frame_lbas[f], frame_lbas[f+1]).
In Shin Megami Tensei the moment the game flips to the next movie frame wobbles by about one refresh (2.5 sectors at
2x speed) around a fixed point (measured 2026-12-07: frame N is on screen from sector start+10N+22..25 to +32..35).
With an exact window the last refresh of some frames falls just outside it, the lookup misses and the native frame
flashes in for one refresh. FMV_LBA_SLACK sectors on each side let the neighbouring frame be tried too; the signature
still picks the frame, and on equal signatures the frame whose exact window holds the sector wins, so identical
images keep their order. Idempotent; stops if an anchor
moved (Constitution art. VI).

3. Hand-off cost. Each new 4K picture (30 per second) was copied (32 MiB) into a private buffer and then uploaded as
   RGBA from client memory into the texture on screen, so the driver waited for the GPU: ~22 ms of the guest thread
   per picture, which slowed the game from ~57 to 35-47 refreshes per second during movies and made the audio
   stutter. The decoder threads now swizzle to BGRA and the decoded slot itself is handed out (never evicted while
   on screen or pinned), and (5) the next picture is prepared ahead: after each swap a plain copy thread fills a
   persistently mapped pixel-unpack buffer (two, alternating, fenced) with it, and after a later swap its transfer
   is queued into the texture not on screen, so it runs while the guest emulates (the D3D12 hand-off at the swap no
   longer waits for it; from an orphaned glMapBuffer'd buffer the transfer still took a whole refresh). Unforeseen pictures
   (first of a movie, a jump) are still uploaded when due. A second GL context did not help (the driver serialises
   contexts). (4) Pins keep a picture valid while that thread reads it; gpu_fmv_hd_peek gives a decoded picture.

6. Subframe phase. The game decodes each 15 fps frame twice and the runtime restarted the 30 fps subframe phase at
   every decode, so the HD frames went 14,14,15,14,16,... (a back step every 4 refreshes, visible as judder). In a
   sector-bound movie (FMVHD003) only a change of source frame restarts the phase.

7. Movie start. The first pictures of a movie were not prepared ahead and were uploaded when due, ~80 ms each on
   the guest thread (2-3 per movie start: the audio skipped). They are now sent in the background like the others
   while the original shows for a refresh or two.

8. Allocation. Every 4K picture allocated and freed ~45 MiB (picture, decoder planes, file); on Windows each free of
   a big block flushes the TLB of every core the process runs on, and with 6 decoders filling the ring at a movie
   start the game lost dozens of refreshes over ~3 s (measured 2026-12-07: 150 presents later than 25 ms per
   minute, guest 55 VBlanks/s at each start). The player now has its own stb_image whose big blocks are kept and
   reused (at most 512 MiB kept), 3 decoders at low priority (30 pictures per second need fewer than 2), and the
   picture needed soonest is decoded first. After: 10 late presents per minute (the 2 load pauses the game has
   without the pack too), guest 60.0 throughout, 30 new pictures per second as before.

    python patch_fmv_hd_4k.py <psxrecomp dir>
"""
import pathlib
import sys

EDITS = [
    ("runtime/src/gpu_fmv_hd.c",
     "#define FMV_DECODE_MAX   (256u * 1024u * 1024u)\n",
     "#define FMV_DECODE_MAX   (1152u * 1024u * 1024u)  /* [KONGO] T042: the whole ring of 4K frames */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "#define FMV_NEAR_GLOBAL  27     /* difference under which a vertical re-alignment is tried */\n",
     "#define FMV_NEAR_GLOBAL  27     /* difference under which a vertical re-alignment is tried */\n"
     "#define FMV_LBA_SLACK    4      /* [KONGO] T042: sectors of tolerance around a frame's sector window */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "                    if (mv->bound_stream && (timeline.delivered_lba < mv->frame_lbas[f] ||\n"
     "                        (f + 1 < (int)mv->h.frames && timeline.delivered_lba >= mv->frame_lbas[f + 1])))\n",
     "                    if (mv->bound_stream && (timeline.delivered_lba < mv->frame_lbas[f] - FMV_LBA_SLACK ||\n"
     "                        (f + 1 < (int)mv->h.frames &&\n"
     "                         timeline.delivered_lba >= mv->frame_lbas[f + 1] + FMV_LBA_SLACK)))  /* [KONGO] */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "                    if (d < m_d) { m_d = d; m_f = f; m_dy = dy; }\n",
     "                    /* [KONGO] on equal signatures the frame whose exact sector window holds the sector wins */\n"
     "                    const int in_win = !mv->bound_stream || (timeline.delivered_lba >= mv->frame_lbas[f] &&\n"
     "                        (f + 1 >= (int)mv->h.frames || timeline.delivered_lba < mv->frame_lbas[f + 1]));\n"
     "                    if (d < m_d || (d == m_d && in_win && !m_in)) { m_d = d; m_f = f; m_dy = dy; m_in = in_win; }\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "            unsigned m_d = ~0u; int m_f = -1, m_dy = mv->dy;\n",
     "            unsigned m_d = ~0u; int m_f = -1, m_dy = mv->dy, m_in = 0;  /* [KONGO] m_in */\n"),
    # 3. Cheap hand-off of a new picture (BGRA, no copy).
    ("runtime/src/gpu_fmv_hd.c",
     "                    if (rgba && (actual_w != w || actual_h != h)) {\n"
     "                        stbi_image_free(rgba); rgba = NULL;\n"
     "                    }\n",
     "                    if (rgba && (actual_w != w || actual_h != h)) {\n"
     "                        stbi_image_free(rgba); rgba = NULL;\n"
     "                    }\n"
     "                    if (rgba) {  /* [KONGO] T042: BGRA, the GPU's native order, swizzled here, off the guest thread */\n"
     "                        uint32_t *px = (uint32_t *)rgba;\n"
     "                        for (size_t i = 0, n4 = need / 4; i < n4; ++i) {\n"
     "                            const uint32_t v = px[i];\n"
     "                            px[i] = (v & 0xFF00FF00u) | ((v >> 16) & 0xFFu) | ((v & 0xFFu) << 16);\n"
     "                        }\n"
     "                    }\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "        if (s_ring[i].state == 4 || s_ring[i].state == 1) continue;\n",
     "        if (s_ring[i].state == 4 || s_ring[i].state == 1) continue;\n"
     "        if (s_shown_movie >= 0 && s_ring[i].movie == s_shown_movie && s_ring[i].frame == s_shown_frame)\n"
     "            continue;  /* [KONGO] T042: on screen */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "        const size_t need = (size_t)s->w * s->h * 4;\n"
     "        if (s->movie == s_shown_movie && s->frame == s_shown_frame && s_shown) {\n"
     "            ok = 1;            /* same frame as the previous refresh: no copy */\n"
     "        } else {\n"
     "            if (need > s_shown_cap) {\n"
     "                uint8_t *next = (uint8_t *)realloc(s_shown, need);\n"
     "                if (next) { s_shown = next; s_shown_cap = need; }\n"
     "                else { SDL_UnlockMutex(s_mutex); return 0; }\n"
     "            }\n"
     "            if (s_shown) {\n"
     "                memcpy(s_shown, s->rgba, need);\n"
     "                s_shown_w = s->w; s_shown_h = s->h;\n"
     "                s_shown_movie = s->movie; s_shown_frame = s->frame; ++s_shown_serial;\n"
     "                ++g_kongo_fmv_hd_changes;  /* [KONGO] */\n"
     "                ok = 1;\n"
     "            }\n"
     "        }\n"
     "        if (ok) {\n"
     "            out->rgba = s_shown; out->w = s_shown_w; out->h = s_shown_h; out->serial = s_shown_serial;\n"
     "        }\n",
     "        /* [KONGO] T042: the slot itself is handed out (slot_for never evicts the frame on screen); copying\n"
     "         * 32 MiB per new 4K picture on the guest thread slowed the game and starved the audio. */\n"
     "        if (s->movie != s_shown_movie || s->frame != s_shown_frame) {\n"
     "            s_shown_w = s->w; s_shown_h = s->h;\n"
     "            s_shown_movie = s->movie; s_shown_frame = s->frame; ++s_shown_serial;\n"
     "            ++g_kongo_fmv_hd_changes;  /* [KONGO] */\n"
     "        }\n"
     "        ok = 1;\n"
     "        out->rgba = s->rgba; out->w = s_shown_w; out->h = s_shown_h; out->serial = s_shown_serial;\n"),
    ("runtime/include/gpu_fmv_hd.h",
     "    const uint8_t *rgba;    /* 8-bit RGBA, valid until the next call */\n",
     "    const uint8_t *rgba;    /* [KONGO] T042: 8-bit BGRA (bytes B,G,R,A), valid until the next call */\n"),
    # 6. Subframe phase of sector-bound movies.
    ("runtime/src/gpu_fmv_hd.c",
     "    if (best_m != s_cur_movie || best_f != s_cur_src || new_decode) {\n",
     "    /* [KONGO] T042: Shin Megami Tensei decodes each 15 fps movie frame twice; restarting the phase at the second\n"
     "     * decode showed HD frames 14,14,15,14,16,... In a sector-bound movie the sector window already tells a\n"
     "     * repeated image from the next one, so only a change of source frame restarts the phase there. */\n"
     "    if (best_m != s_cur_movie || best_f != s_cur_src || (new_decode && !s_movies[best_m].bound_stream)) {\n"),
    ("runtime/tests/test_gpu_fmv_hd.cpp",
     "    check(lookup() && output.rgba[0]==0,\n"
     "          \"new guest MDEC decode restarts phase on identical source image\");\n",
     "    check(lookup() && output.rgba[0]==255,  /* [KONGO] T042: sector-bound movies keep the phase */\n"
     "          \"new guest MDEC decode of the same sector-bound frame keeps its phase\");\n"),
    # 4. Pins: the presenter's upload thread reads a picture after the lookup returned.
    ("runtime/include/gpu_fmv_hd.h",
     "    uint64_t serial;        /* changes with the image: otherwise no need to upload it again */\n"
     "} FmvHdImage;\n",
     "    uint64_t serial;        /* changes with the image: otherwise no need to upload it again */\n"
     "    void *slot;             /* [KONGO] T042: for gpu_fmv_hd_pin/unpin */\n"
     "    int movie, frame;       /* [KONGO] T042: which picture this is */\n"
     "} FmvHdImage;\n"
     "/* [KONGO] T042: a pinned picture stays valid (never evicted) until unpinned, from any thread. */\n"
     "void gpu_fmv_hd_pin(void *slot);\n"
     "void gpu_fmv_hd_unpin(void *slot);\n"
     "/* [KONGO] T042: the decoded picture `frame` of `movie`, pinned, if it is ready (returns 1); else 0. */\n"
     "int gpu_fmv_hd_peek(int movie, int frame, FmvHdImage *out);\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "    size_t bytes;\n"
     "} Slot;\n",
     "    size_t bytes;\n"
     "    int pins;                   /* [KONGO] T042: readers outside the lookup (presenter upload thread) */\n"
     "} Slot;\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "            continue;  /* [KONGO] T042: on screen */\n",
     "            continue;  /* [KONGO] T042: on screen */\n"
     "        if (s_ring[i].pins) continue;  /* [KONGO] T042: being uploaded */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "        out->rgba = s->rgba; out->w = s_shown_w; out->h = s_shown_h; out->serial = s_shown_serial;\n",
     "        out->rgba = s->rgba; out->w = s_shown_w; out->h = s_shown_h; out->serial = s_shown_serial;\n"
     "        out->slot = s; out->movie = s->movie; out->frame = s->frame;  /* [KONGO] T042 */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "void gpu_fmv_hd_stats(",
     "/* [KONGO] T042 */\n"
     "void gpu_fmv_hd_pin(void *slot) {\n"
     "    if (!slot || !s_mutex) return;\n"
     "    SDL_LockMutex(s_mutex); ++((Slot *)slot)->pins; SDL_UnlockMutex(s_mutex);\n"
     "}\n"
     "void gpu_fmv_hd_unpin(void *slot) {\n"
     "    if (!slot || !s_mutex) return;\n"
     "    SDL_LockMutex(s_mutex); if (((Slot *)slot)->pins > 0) --((Slot *)slot)->pins; SDL_UnlockMutex(s_mutex);\n"
     "}\n"
     "int gpu_fmv_hd_peek(int movie, int frame, FmvHdImage *out) {\n"
     "    if (!out || !s_mutex) return 0;\n"
     "    int found = 0;\n"
     "    SDL_LockMutex(s_mutex);\n"
     "    for (int i = 0; i < FMV_RING && !found; ++i) {\n"
     "        Slot *s = &s_ring[i];\n"
     "        if (s->movie != movie || s->frame != frame || s->state != 2 || !s->rgba) continue;\n"
     "        ++s->pins;\n"
     "        memset(out, 0, sizeof *out);\n"
     "        out->rgba = s->rgba; out->w = s->w; out->h = s->h;\n"
     "        out->slot = s; out->movie = movie; out->frame = frame;\n"
     "        found = 1;\n"
     "    }\n"
     "    SDL_UnlockMutex(s_mutex);\n"
     "    return found;\n"
     "}\n"
     "\n"
     "void gpu_fmv_hd_stats("),
    # 5. Upload ahead: after each swap the next picture is copied (plain thread) and then queued to the GPU.
    ("runtime/src/gpu_gl_renderer.c",
     "static GLuint s_fmvhd_tex = 0;\n",
     "static GLuint s_fmvhd_tex = 0;\n"
     "static GLuint s_fmvhd_pbo = 0;  /* [KONGO] T042 */\n"
     "/* [KONGO] T042: 4K movie pictures are 32 MiB, 30 per second. Uploaded when due, on the composing (guest)\n"
     " * thread, each cost ~25 ms (copy into the driver ~11 ms, then the transfer, which the D3D12 hand-off at the\n"
     " * swap waits for): the game fell from ~57 to 35-47 refreshes per second and the audio starved (measured\n"
     " * 2026-12-07; a second GL context did not help, the driver serialises contexts). So the next picture is\n"
     " * prepared ahead: right after a swap a plain thread (no GL) copies the next decoded picture into a\n"
     " * persistently mapped pixel-unpack buffer (two, alternating, fenced); after a later swap its transfer is\n"
     " * queued into the texture not on screen, so it runs while the guest emulates the next frame, and the\n"
     " * picture is drawn, on time, from that texture. Persistent (pinned) buffers matter: from an orphaned,\n"
     " * glMapBuffer'd one the transfer took a whole refresh. A picture not on the GPU yet (first of a movie, a\n"
     " * jump) is sent the same way while the original shows (a refresh or two): uploaded when due it stopped\n"
     " * the game ~80 ms per picture. Only without persistent buffers is it still uploaded when due. */\n"
     "typedef void (APIENTRY *PFN_fmvup_BufferStorage)(GLenum, GLsizeiptr, const void *, GLbitfield);\n"
     "typedef void *(APIENTRY *PFN_fmvup_MapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);\n"
     "typedef GLenum (APIENTRY *PFN_fmvup_ClientWaitSync)(void *, GLbitfield, uint64_t);\n"
     "static PFN_fmvup_BufferStorage p_fmvup_BufferStorage;\n"
     "static PFN_fmvup_MapBufferRange p_fmvup_MapBufferRange;\n"
     "static PFN_fmvup_ClientWaitSync p_fmvup_ClientWaitSync;\n"
     "static struct {\n"
     "    SDL_Thread *thread; SDL_mutex *mx; SDL_cond *cv;\n"
     "    int failed, quit;\n"
     "    GLuint pbo[2]; void *ptr[2]; void *fence[2]; size_t cap;  /* persistent buffers, last transfer from each */\n"
     "    int buf, next_buf;              /* buffer of the picture in flight; the next one to fill */\n"
     "    int state;                      /* 0 idle, 1 mapped for the thread, 2 being copied, 3 copied */\n"
     "    FmvHdImage img;                 /* picture in the buffer (pinned while 1 or 2) */\n"
     "    GLuint tex[2];\n"
     "    int tw[2], th[2], tmovie[2], tframe[2];\n"
     "} s_fmvup = { .tmovie = { -1, -1 } };\n"
     "\n"
     "static int fmvup_thread(void *arg) {\n"
     "    (void)arg;\n"
     "    SDL_LockMutex(s_fmvup.mx);\n"
     "    for (;;) {\n"
     "        while (!s_fmvup.quit && s_fmvup.state != 1) SDL_CondWait(s_fmvup.cv, s_fmvup.mx);\n"
     "        if (s_fmvup.quit) break;\n"
     "        s_fmvup.state = 2;\n"
     "        const FmvHdImage img = s_fmvup.img;\n"
     "        void *dst = s_fmvup.ptr[s_fmvup.buf];\n"
     "        SDL_UnlockMutex(s_fmvup.mx);\n"
     "        memcpy(dst, img.rgba, (size_t)img.w * img.h * 4);\n"
     "        gpu_fmv_hd_unpin(img.slot);\n"
     "        SDL_LockMutex(s_fmvup.mx);\n"
     "        s_fmvup.state = 3;\n"
     "    }\n"
     "    SDL_UnlockMutex(s_fmvup.mx);\n"
     "    return 0;\n"
     "}\n"
     "\n"
     "static int fmvup_start(void) {\n"
     "    if (s_fmvup.thread) return 1;\n"
     "    if (s_fmvup.failed) return 0;\n"
     "    p_fmvup_BufferStorage = (PFN_fmvup_BufferStorage)SDL_GL_GetProcAddress(\"glBufferStorage\");\n"
     "    p_fmvup_MapBufferRange = (PFN_fmvup_MapBufferRange)SDL_GL_GetProcAddress(\"glMapBufferRange\");\n"
     "    p_fmvup_ClientWaitSync = (PFN_fmvup_ClientWaitSync)SDL_GL_GetProcAddress(\"glClientWaitSync\");\n"
     "    if (!p_fmvup_BufferStorage || !p_fmvup_MapBufferRange || !p_fmvup_ClientWaitSync || !p_glFenceSync ||\n"
     "        !p_glDeleteSync) { s_fmvup.failed = 1; return 0; }\n"
     "    s_fmvup.failed = 1;\n"
     "    s_fmvup.mx = SDL_CreateMutex(); s_fmvup.cv = SDL_CreateCond();\n"
     "    if (s_fmvup.mx && s_fmvup.cv) s_fmvup.thread = SDL_CreateThread(fmvup_thread, \"fmv-hd-upload\", NULL);\n"
     "    if (!s_fmvup.thread) {\n"
     "        if (s_fmvup.mx) SDL_DestroyMutex(s_fmvup.mx);\n"
     "        if (s_fmvup.cv) SDL_DestroyCond(s_fmvup.cv);\n"
     "        s_fmvup.mx = NULL; s_fmvup.cv = NULL;\n"
     "        return 0;\n"
     "    }\n"
     "    s_fmvup.failed = 0;\n"
     "    return 1;\n"
     "}\n"
     "\n"
     "/* Composing context current. */\n"
     "static void fmvup_stop(void) {\n"
     "    if (!s_fmvup.thread) return;\n"
     "    SDL_LockMutex(s_fmvup.mx);\n"
     "    s_fmvup.quit = 1;\n"
     "    SDL_CondSignal(s_fmvup.cv);\n"
     "    SDL_UnlockMutex(s_fmvup.mx);\n"
     "    SDL_WaitThread(s_fmvup.thread, NULL);\n"
     "    if (s_fmvup.state == 1) gpu_fmv_hd_unpin(s_fmvup.img.slot);\n"
     "    if (s_ctx) {\n"
     "        for (int b = 0; b < 2; ++b) {\n"
     "            if (s_fmvup.fence[b]) p_glDeleteSync(s_fmvup.fence[b]);\n"
     "            if (s_fmvup.pbo[b]) p_glDeleteBuffers(1, &s_fmvup.pbo[b]);  /* unmaps */\n"
     "        }\n"
     "        if (s_fmvup.tex[0]) glDeleteTextures(2, s_fmvup.tex);\n"
     "    }\n"
     "    SDL_DestroyMutex(s_fmvup.mx); SDL_DestroyCond(s_fmvup.cv);\n"
     "    memset(&s_fmvup, 0, sizeof s_fmvup);\n"
     "    s_fmvup.tmovie[0] = s_fmvup.tmovie[1] = -1;\n"
     "}\n"
     "\n"
     "/* The texture holding this picture; else one holding the picture just before it (the next one was not\n"
     " * ready in time: shown a refresh late); else 0 (the caller uploads it itself). */\n"
     "static GLuint fmvup_texture(const FmvHdImage *hd) {\n"
     "    if (!s_fmvup.thread) return 0;\n"
     "    GLuint prev = 0;\n"
     "    for (int t = 0; t < 2; ++t) {\n"
     "        if (!s_fmvup.tex[t] || s_fmvup.tmovie[t] != hd->movie || s_fmvup.tw[t] != hd->w || s_fmvup.th[t] != hd->h)\n"
     "            continue;\n"
     "        if (s_fmvup.tframe[t] == hd->frame) return s_fmvup.tex[t];\n"
     "        if (s_fmvup.tframe[t] < hd->frame && hd->frame - s_fmvup.tframe[t] <= 2) prev = s_fmvup.tex[t];\n"
     "    }\n"
     "    return prev;\n"
     "}\n"
     "\n"
     "/* Queue a copied picture of this movie to the GPU (into the texture not holding the picture on screen,\n"
     " * shown; -1 = none), then start copying picture want. */\n"
     "static void fmvup_pump(int movie, int shown, int want) {\n"
     "    if (!fmvup_start()) return;\n"
     "    SDL_LockMutex(s_fmvup.mx);\n"
     "    if (s_fmvup.state == 3) {\n"
     "        const FmvHdImage *im = &s_fmvup.img;\n"
     "        if (im->movie == movie && im->frame >= (shown >= 0 ? shown : want)) {\n"
     "            const int b = s_fmvup.buf;\n"
     "            p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, s_fmvup.pbo[b]);\n"
     "            int t = 0;  /* the texture not holding the picture on screen */\n"
     "            if (shown >= 0 && s_fmvup.tmovie[0] == movie && s_fmvup.tframe[0] == shown) t = 1;\n"
     "            if (!s_fmvup.tex[0]) glGenTextures(2, s_fmvup.tex);\n"
     "            glBindTexture(GL_TEXTURE_2D, s_fmvup.tex[t]);\n"
     "            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);\n"
     "            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);\n"
     "            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);\n"
     "            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);\n"
     "            if (s_fmvup.tw[t] != im->w || s_fmvup.th[t] != im->h)\n"
     "                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, im->w, im->h, 0, GL_BGRA, GL_UNSIGNED_BYTE, (const void *)0);\n"
     "            else\n"
     "                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, im->w, im->h, GL_BGRA, GL_UNSIGNED_BYTE, (const void *)0);\n"
     "            glBindTexture(GL_TEXTURE_2D, 0);\n"
     "            s_fmvup.fence[b] = p_glFenceSync(0x9117 /* GPU_COMMANDS_COMPLETE */, 0);\n"
     "            s_fmvup.tw[t] = im->w; s_fmvup.th[t] = im->h;\n"
     "            s_fmvup.tmovie[t] = im->movie; s_fmvup.tframe[t] = im->frame;\n"
     "        }\n"
     "        s_fmvup.state = 0;\n"
     "    }\n"
     "    if (s_fmvup.state == 0) {\n"
     "        int have = 0;\n"
     "        for (int t = 0; t < 2; ++t)\n"
     "            if (s_fmvup.tex[t] && s_fmvup.tmovie[t] == movie && s_fmvup.tframe[t] == want) have = 1;\n"
     "        const int b = s_fmvup.next_buf;\n"
     "        int free_buf = 1;  /* its last transfer has finished */\n"
     "        if (s_fmvup.fence[b]) {\n"
     "            if (p_fmvup_ClientWaitSync(s_fmvup.fence[b], 0, 0) == 0x911B /* TIMEOUT_EXPIRED */) free_buf = 0;\n"
     "            else { p_glDeleteSync(s_fmvup.fence[b]); s_fmvup.fence[b] = NULL; }\n"
     "        }\n"
     "        FmvHdImage next;\n"
     "        if (!have && free_buf && gpu_fmv_hd_peek(movie, want, &next)) {  /* pinned */\n"
     "            const size_t need = (size_t)next.w * next.h * 4;\n"
     "            if (need > s_fmvup.cap) {  /* (re)create both persistent buffers */\n"
     "                for (int k = 0; k < 2; ++k) {\n"
     "                    if (s_fmvup.fence[k]) { p_glDeleteSync(s_fmvup.fence[k]); s_fmvup.fence[k] = NULL; }\n"
     "                    if (s_fmvup.pbo[k]) p_glDeleteBuffers(1, &s_fmvup.pbo[k]);\n"
     "                    s_fmvup.pbo[k] = 0; s_fmvup.ptr[k] = NULL;\n"
     "                }\n"
     "                s_fmvup.cap = 0;\n"
     "                const GLbitfield fl = 0x0002 /* WRITE */ | 0x0040 /* PERSISTENT */ | 0x0080 /* COHERENT */;\n"
     "                int ok = 1;\n"
     "                for (int k = 0; k < 2 && ok; ++k) {\n"
     "                    p_glGenBuffers(1, &s_fmvup.pbo[k]);\n"
     "                    p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, s_fmvup.pbo[k]);\n"
     "                    p_fmvup_BufferStorage(PSXGL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)need, NULL, fl);\n"
     "                    s_fmvup.ptr[k] = p_fmvup_MapBufferRange(PSXGL_PIXEL_UNPACK_BUFFER, 0, (GLsizeiptr)need, fl);\n"
     "                    ok = s_fmvup.ptr[k] != NULL;\n"
     "                }\n"
     "                if (ok) s_fmvup.cap = need;\n"
     "                else s_fmvup.failed = 1;  /* every picture is uploaded when due from now on */\n"
     "            }\n"
     "            if (s_fmvup.cap >= need) {\n"
     "                s_fmvup.img = next; s_fmvup.buf = b; s_fmvup.next_buf = b ^ 1; s_fmvup.state = 1;\n"
     "                SDL_CondSignal(s_fmvup.cv);\n"
     "            } else {\n"
     "                gpu_fmv_hd_unpin(next.slot);\n"
     "            }\n"
     "        }\n"
     "    }\n"
     "    p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, 0);\n"
     "    SDL_UnlockMutex(s_fmvup.mx);\n"
     "}\n"),
    ("runtime/src/gpu_gl_renderer.c",
     "    if (s_ctx && s_fmvhd_tex) glDeleteTextures(1, &s_fmvhd_tex);\n",
     "    fmvup_stop();  /* [KONGO] T042: before the decoder ring goes */\n"
     "    if (s_ctx && s_fmvhd_tex) glDeleteTextures(1, &s_fmvhd_tex);\n"
     "    if (s_ctx && s_fmvhd_pbo) p_glDeleteBuffers(1, &s_fmvhd_pbo);  /* [KONGO] */\n"
     "    s_fmvhd_pbo = 0;\n"),
    ("runtime/src/gpu_gl_renderer.c",
     "    if (!s_fmvhd_tex) glGenTextures(1, &s_fmvhd_tex);\n"
     "    glBindTexture(GL_TEXTURE_2D, s_fmvhd_tex);\n"
     "    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);\n"
     "    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);\n"
     "    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);\n"
     "    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);\n"
     "    if (hd->w != s_fmvhd_w || hd->h != s_fmvhd_h) {\n"
     "        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, hd->w, hd->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, hd->rgba);\n"
     "        s_fmvhd_w = hd->w; s_fmvhd_h = hd->h; s_fmvhd_serial = hd->serial;\n"
     "    } else if (hd->serial != s_fmvhd_serial) {  /* 25 fps movie on a 60 Hz screen: upload on change only */\n"
     "        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, hd->w, hd->h, GL_RGBA, GL_UNSIGNED_BYTE, hd->rgba);\n"
     "        s_fmvhd_serial = hd->serial;\n"
     "    }\n",
     "    GLuint fmvhd_draw = fmvup_texture(hd);  /* [KONGO] T042: uploaded ahead */\n"
     "    if (!fmvhd_draw) {  /* [KONGO] not prepared ahead (first picture, a jump): upload here (BGRA) */\n"
     "        if (!s_fmvhd_tex) glGenTextures(1, &s_fmvhd_tex);\n"
     "        glBindTexture(GL_TEXTURE_2D, s_fmvhd_tex);\n"
     "        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);\n"
     "        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);\n"
     "        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);\n"
     "        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);\n"
     "        const int resize = hd->w != s_fmvhd_w || hd->h != s_fmvhd_h;\n"
     "        if (resize || hd->serial != s_fmvhd_serial) {  /* 30 fps movie on a 60 Hz screen: upload on change only */\n"
     "            if (!s_fmvhd_pbo) p_glGenBuffers(1, &s_fmvhd_pbo);\n"
     "            p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, s_fmvhd_pbo);\n"
     "            p_glBufferData(PSXGL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)((size_t)hd->w * hd->h * 4), hd->rgba,\n"
     "                           PSXGL_STREAM_DRAW);\n"
     "            if (resize)\n"
     "                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, hd->w, hd->h, 0, GL_BGRA, GL_UNSIGNED_BYTE, (const void *)0);\n"
     "            else\n"
     "                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, hd->w, hd->h, GL_BGRA, GL_UNSIGNED_BYTE, (const void *)0);\n"
     "            p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, 0);\n"
     "            s_fmvhd_w = hd->w; s_fmvhd_h = hd->h; s_fmvhd_serial = hd->serial;\n"
     "        }\n"
     "        fmvhd_draw = s_fmvhd_tex;\n"
     "    }\n"
     "    glBindTexture(GL_TEXTURE_2D, fmvhd_draw);\n"),
    ("runtime/src/gpu_gl_renderer.c",
     "    pres_record(GL_PRES_CPU, 0, 0, hd->w, hd->h, lx, ly, lw, lh);\n"
     "    hold_capture_drawable();\n"
     "    latency_ring_mark(LAT_SWAP_BEGIN);\n"
     "    gl_swap_with_osd();\n"
     "    latency_ring_mark(LAT_SWAP_END);\n",
     "    pres_record(GL_PRES_CPU, 0, 0, hd->w, hd->h, lx, ly, lw, lh);\n"
     "    hold_capture_drawable();\n"
     "    latency_ring_mark(LAT_SWAP_BEGIN);\n"
     "    gl_swap_with_osd();\n"
     "    latency_ring_mark(LAT_SWAP_END);\n"
     "    fmvup_pump(hd->movie, hd->frame, hd->frame + 1);  /* [KONGO] T042: the next picture, ahead */\n"),
    # 7. A picture not on the GPU yet: the original this refresh, the picture sent in the background.
    ("runtime/src/gpu_gl_renderer.c",
     "        if (gpu_fmv_hd_lookup(pixels, src_w, src_h, content_w, timeline, &hd)) { present_fmv_hd(&hd); return; }\n",
     "        if (gpu_fmv_hd_lookup(pixels, src_w, src_h, content_w, timeline, &hd)) {\n"
     "            /* [KONGO] T042: not on the GPU yet (first picture of a movie, a jump): sent in the background,\n"
     "             * the original meanwhile; uploading it here stopped the game ~80 ms per picture. */\n"
     "            int ready = 1;\n"
     "            if (!fmvup_texture(&hd) && fmvup_start()) {\n"
     "                fmvup_pump(hd.movie, -1, hd.frame);\n"
     "                ready = fmvup_texture(&hd) != 0;\n"
     "            }\n"
     "            if (ready) { present_fmv_hd(&hd); return; }\n"
     "        }\n"),
    # 8. Big blocks reused (no TLB flush of every core), 3 low-priority decoders, the picture needed soonest first.
    ("runtime/src/gpu_fmv_hd.c",
     "#define STBI_NO_STDIO\n"
     "#include \"../third_party/stb_image.h\"\n"
     "\n"
     "#ifdef PSX_FMV_HD_TESTING\n"
     "extern void *fmv_hd_test_malloc(size_t);\n"
     "extern void *fmv_hd_test_realloc(void *, size_t);\n"
     "extern SDL_Thread *fmv_hd_test_start_thread(SDL_ThreadFunction, void *);\n"
     "#define malloc fmv_hd_test_malloc\n"
     "#define realloc fmv_hd_test_realloc\n"
     "#endif\n",
     "#ifdef PSX_FMV_HD_TESTING\n"
     "extern void *fmv_hd_test_malloc(size_t);\n"
     "extern void *fmv_hd_test_realloc(void *, size_t);\n"
     "extern SDL_Thread *fmv_hd_test_start_thread(SDL_ThreadFunction, void *);\n"
     "#define malloc fmv_hd_test_malloc\n"
     "#define realloc fmv_hd_test_realloc\n"
     "#endif\n"
     "\n"
     "/* [KONGO] T042: big blocks (decoded 4K pictures, the decoder's planes, the files) are kept and reused. Freeing\n"
     " * them made Windows flush the TLB of every core the process runs on, ~60 times a second while a movie started:\n"
     " * the game lost one or two refreshes at a time and the audio stuttered. */\n"
     "#define FMV_POOL_MIN   (1u << 20)\n"
     "#define FMV_POOL_SLOTS 64\n"
     "#define FMV_POOL_MAX   (512u * 1024u * 1024u)\n"
     "typedef struct { size_t cap, size; } PoolHdr;  /* 16 bytes: the block stays 16-aligned */\n"
     "static SDL_mutex *s_pool_mx;\n"
     "static PoolHdr *s_pool[FMV_POOL_SLOTS];\n"
     "static int s_pool_n;\n"
     "static size_t s_pool_bytes;\n"
     "static void *pool_alloc(size_t n) {\n"
     "    if (n >= FMV_POOL_MIN && s_pool_mx) {\n"
     "        SDL_LockMutex(s_pool_mx);\n"
     "        int best = -1;  /* the smallest kept block that holds n, at most a quarter larger */\n"
     "        for (int i = 0; i < s_pool_n; ++i)\n"
     "            if (s_pool[i]->cap >= n && s_pool[i]->cap - n <= n / 4 + FMV_POOL_MIN &&\n"
     "                (best < 0 || s_pool[i]->cap < s_pool[best]->cap)) best = i;\n"
     "        if (best >= 0) {\n"
     "            PoolHdr *h = s_pool[best];\n"
     "            s_pool[best] = s_pool[--s_pool_n];\n"
     "            s_pool_bytes -= h->cap;\n"
     "            SDL_UnlockMutex(s_pool_mx);\n"
     "            h->size = n;\n"
     "            return h + 1;\n"
     "        }\n"
     "        SDL_UnlockMutex(s_pool_mx);\n"
     "        n = (n + FMV_POOL_MIN - 1) & ~(size_t)(FMV_POOL_MIN - 1);  /* files of nearby sizes share blocks */\n"
     "    }\n"
     "    if (n > SIZE_MAX - sizeof(PoolHdr)) return NULL;\n"
     "    PoolHdr *h = (PoolHdr *)malloc(sizeof *h + n);\n"
     "    if (!h) return NULL;\n"
     "    h->cap = n; h->size = n;\n"
     "    return h + 1;\n"
     "}\n"
     "static void pool_free(void *p) {\n"
     "    if (!p) return;\n"
     "    PoolHdr *h = (PoolHdr *)p - 1;\n"
     "    if (h->cap >= FMV_POOL_MIN && s_pool_mx) {\n"
     "        SDL_LockMutex(s_pool_mx);\n"
     "        if (s_pool_n < FMV_POOL_SLOTS && s_pool_bytes + h->cap <= FMV_POOL_MAX) {\n"
     "            s_pool[s_pool_n++] = h; s_pool_bytes += h->cap;\n"
     "            SDL_UnlockMutex(s_pool_mx);\n"
     "            return;\n"
     "        }\n"
     "        SDL_UnlockMutex(s_pool_mx);\n"
     "    }\n"
     "    free(h);\n"
     "}\n"
     "static void *pool_realloc(void *p, size_t n) {\n"
     "    if (!p) return pool_alloc(n);\n"
     "    PoolHdr *h = (PoolHdr *)p - 1;\n"
     "    if (n <= h->cap) { h->size = n; return p; }\n"
     "    void *q = pool_alloc(n);\n"
     "    if (!q) return NULL;\n"
     "    memcpy(q, p, h->size);\n"
     "    pool_free(p);\n"
     "    return q;\n"
     "}\n"
     "static void pool_release(void) {  /* shutdown, the workers stopped */\n"
     "    for (int i = 0; i < s_pool_n; ++i) free(s_pool[i]);\n"
     "    s_pool_n = 0; s_pool_bytes = 0;\n"
     "}\n"
     "\n"
     "/* A private stb_image whose memory comes from the pool (the program's own copy keeps malloc). */\n"
     "#define STBI_NO_STDIO\n"
     "#define STB_IMAGE_STATIC\n"
     "#define STB_IMAGE_IMPLEMENTATION\n"
     "#define STBI_ONLY_JPEG\n"
     "#define STBI_ONLY_PNG\n"
     "#define STBI_MALLOC(sz)        pool_alloc(sz)\n"
     "#define STBI_REALLOC(p, newsz) pool_realloc(p, newsz)\n"
     "#define STBI_FREE(p)           pool_free(p)\n"
     "#include \"../third_party/stb_image.h\"\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "#define FMV_WORKERS      6\n",
     "#define FMV_WORKERS      3  /* [KONGO] T042: 6 starved the game of memory bandwidth at a movie start */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "static void frame_path(const Movie *m, int frame, char *out, size_t cap) {\n",
     "/* [KONGO] T042: a movie picture's file, in a pooled block */\n"
     "static int read_frame_file(const char *path, uint8_t **out, size_t *len) {\n"
     "    FILE *f = fopen(path, \"rb\");\n"
     "    if (!f) return 0;\n"
     "    fseek(f, 0, SEEK_END);\n"
     "    long n = ftell(f);\n"
     "    fseek(f, 0, SEEK_SET);\n"
     "    if (n <= 0 || (unsigned long)n > FMV_FILE_MAX) { fclose(f); return 0; }\n"
     "    uint8_t *b = (uint8_t *)pool_alloc((size_t)n);\n"
     "    if (!b) { fclose(f); return 0; }\n"
     "    if (fread(b, 1, (size_t)n, f) != (size_t)n) { pool_free(b); fclose(f); return 0; }\n"
     "    fclose(f);\n"
     "    *out = b; *len = (size_t)n;\n"
     "    return 1;\n"
     "}\n"
     "\n"
     "static void frame_path(const Movie *m, int frame, char *out, size_t cap) {\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "static int worker(void *arg) {\n"
     "    (void)arg;\n"
     "    for (;;) {\n",
     "static int worker(void *arg) {\n"
     "    (void)arg;\n"
     "    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);  /* [KONGO] T042: a movie start must not slow the game */\n"
     "    for (;;) {\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "            for (int i = 0; i < FMV_RING; ++i)\n"
     "                if (s_ring[i].state == 1) { job = &s_ring[i]; break; }\n",
     "            for (int i = 0; i < FMV_RING; ++i)  /* [KONGO] T042: the picture needed soonest first */\n"
     "                if (s_ring[i].state == 1 && (!job || s_ring[i].frame < job->frame)) job = &s_ring[i];\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "        if (read_file(path, &file, &len)) {\n",
     "        if (read_frame_file(path, &file, &len)) {  /* [KONGO] T042 */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "            free(file);\n"
     "        }\n"
     "        SDL_LockMutex(s_mutex);\n",
     "            pool_free(file);  /* [KONGO] T042 */\n"
     "        }\n"
     "        SDL_LockMutex(s_mutex);\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "    s_mutex = SDL_CreateMutex();\n"
     "    s_cond = SDL_CreateCond();\n"
     "    if (!s_mutex || !s_cond) {",
     "    s_mutex = SDL_CreateMutex();\n"
     "    s_cond = SDL_CreateCond();\n"
     "    s_pool_mx = SDL_CreateMutex();  /* [KONGO] T042 */\n"
     "    if (!s_mutex || !s_cond || !s_pool_mx) {"),
    ("runtime/src/gpu_fmv_hd.c",
     "    memset(s_ring, 0, sizeof s_ring);\n"
     "    memset(s_movies, 0, sizeof s_movies);\n",
     "    memset(s_ring, 0, sizeof s_ring);\n"
     "    memset(s_movies, 0, sizeof s_movies);\n"
     "    pool_release();  /* [KONGO] T042 */\n"
     "    if (s_pool_mx) SDL_DestroyMutex(s_pool_mx);\n"
     "    s_pool_mx = NULL;\n"),
    # The unit test tells its two pictures apart by byte 0: a white second picture reads 255 there in BGRA too.
    ("runtime/tests/test_gpu_fmv_hd.cpp",
     "    const uint8_t second[16]={255,0,0,255,255,0,0,255,255,0,0,255,255,0,0,255};\n",
     "    const uint8_t second[16]={255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255}; /* [KONGO] BGRA */\n"),
]


def main(argv):
    root = pathlib.Path(argv[1])
    text, changed = {}, set()
    for rel, old, new in EDITS:
        f = root / rel
        if f not in text:
            with f.open(encoding="utf-8", newline="") as fh:  # keep the file's own line endings
                text[f] = fh.read()
        s = text[f]
        if new.replace("\n", "\r\n") in s or new in s:
            continue
        crlf = "\r\n" in s
        o, n = (old.replace("\n", "\r\n"), new.replace("\n", "\r\n")) if crlf else (old, new)
        if s.count(o) != 1:
            print(f"patch_fmv_hd_4k: anchor not found in {rel} (PSXRecomp changed?)", file=sys.stderr)
            return 1
        text[f] = s.replace(o, n)
        changed.add(f)
    for f in changed:
        f.write_text(text[f], encoding="utf-8", newline="")
    print("patch_fmv_hd_4k: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
