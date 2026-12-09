// [KONGO] T074: native Direct3D 12 renderer backend (renderer = "d3d12"), the first step of the UWP / Xbox One X port
// (no OpenGL or Vulkan there). It is a port of PSXRecomp's Vulkan backend (runtime/src/gpu_vk_renderer.c, whose
// comments explain the model) to D3D12, plugged into the runtime through gr_d3d12_api (gpu_render.h, patched by
// tools/upstream/patch_d3d12_renderer.py):
//
//   - GPU-authoritative VRAM: an RGBA8 image at the internal scale S (1024S x 512S, alpha = mask bit 15), a native
//     R16_UINT "raw" mirror that textured draws sample (kept coherent by the PACK compute pass: top-left sample of each
//     SxS block), and a D24S8 depth-stencil whose stencil bit 0 mirrors bit 15 for mask test/set.
//   - Untextured and textured primitives batch into persistently mapped vertex buffers (sub-allocated, recycled at
//     gpu_sync); semi-transparent textured prims draw alone in two STP passes; PS1 blend modes are fixed-function.
//   - CPU writes to VRAM (DMA, fills, pokes) accumulate as exact rects and land in one upload before the next GPU op;
//     VRAM->VRAM copies go through a scratch image; readback (screenshots, guest reads) packs and copies the raw mirror.
//   - Present samples the displayed rect into a DXGI flip swapchain on the SDL window (letterboxed, opaque), plus the
//     host OSD overlays; 24-bit FMV frames come as CPU pixels.
//
// One command list records all work in order; gpu_sync submits it and waits (as the Vulkan backend does), and every
// present syncs first. Shaders: src/d3d12/shaders/*.hlsl, compiled by fxc at build time (shader model 5.1).
// KONGO_D3D12_DEBUG=1 turns on the D3D12 debug layer and prints its messages.
//
// [KONGO] T076: HD texture replacements (gpu_hd_textures.h, hooks from tools/upstream/patch_d3d12_hd_textures.py), as
// the GL renderer does them: while a texture pack is active the backend runs in "native authority" -- the software
// rasterizer keeps gpu.c's CPU VRAM exact (texture hashing, guest reads), the raw mirror is refreshed from that CPU
// VRAM instead of packed from the hr image (which now holds HD pixels), and every textured draw asks the pack for a
// replacement and samples it (alpha modes 1-5 as in the GL shader). Replacements live in a GPU cache with full mip
// chains (KONGO_D3D12_HD_BUDGET_MB, default 2048).
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <SDL3/SDL.h>

#include "gpu.h"
#include "gpu_hd_textures.h"
#include "gpu_gl_renderer.h"
#include "gpu_fmv_hd.h"
#include "../kongo_fsr.h"   // [KONGO] T075: AMD FSR 3.1.6 + FSR Frame Generation on the present
#include "gpu_render.h"
#include "gpu_sw_renderer.h"
#include "host_osd.h"
#include "psx_host_menu.h"
#include "psx_rewind.h"
#include "video_telemetry.h"

extern "C" {
#include "gpu_uv.h"
int psx_netplay_active(void);
}

#include "kongo_d3d12_shaders/geo_vs.h"
#include "kongo_d3d12_shaders/geo_ps.h"
#include "kongo_d3d12_shaders/tex_vs.h"
#include "kongo_d3d12_shaders/tex_ps.h"
#include "kongo_d3d12_shaders/blit_vs.h"
#include "kongo_d3d12_shaders/blit_ps.h"
#include "kongo_d3d12_shaders/pack_cs.h"
#include "kongo_d3d12_shaders/present_vs.h"
#include "kongo_d3d12_shaders/present_ps.h"

#define VRAM_W 1024
#define VRAM_H 512
#define MAX_SCALE 16   // 1024 * 16 = 16384, the D3D12 texture limit (main.cpp: D3D12_MAX_INTERNAL_SCALE)

static void dlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void dlog(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("psxrecomp: d3d12: ", stdout);
    vfprintf(stdout, fmt, ap);
    fputc('\n', stdout);
    fflush(stdout);
    va_end(ap);
}
static int die(const char *why, HRESULT hr) {
    dlog("%s (hr=0x%08lx)", why, (unsigned long)hr);
    return 0;
}

template <class T> static void release(T *&p) {
    if (p) { p->Release(); p = nullptr; }
}

// ---------------------------------------------------------------- device, queue, command list
static SDL_Window *s_win;
static HWND s_hwnd;
#ifdef KONGO_UWP
// [KONGO] T075 phase 4: a UWP app has no HWND; it presents into its CoreWindow (sdl3_uwp exposes it as an IUnknown*)
#include "kongo_uwp.h"
static IUnknown *s_corewin;
#endif
static IDXGIFactory4 *s_factory;
static ID3D12Device *s_dev;
static ID3D12CommandQueue *s_queue;
static ID3D12CommandAllocator *s_alloc;
static ID3D12GraphicsCommandList *s_cl;
static bool s_cl_open;
static ID3D12Fence *s_fence;
static UINT64 s_fence_val;
static HANDLE s_fence_ev;
static bool s_work_pending;
static ID3D12InfoQueue *s_info;   // debug layer only

// [KONGO] T075: two frames in flight. Every present used to drain the GPU (gpu_sync) before the emulation thread went
// on, so a frame cost CPU time + GPU time: on the Xbox One X (4x, Jaguar CPU) 44-50 FPS, and ~25 in movies, with the
// thread "100% busy" waiting on the fence. Now the CPU-written memory (command allocator, upload ring, vertex buffers)
// is split in two halves; after Present the next frame records into the other half, waiting only for the frame that
// last used it (two presents ago). gpu_sync (readbacks, resizes, evictions, overflow) still drains everything.
// KONGO_D3D12_SYNC_PRESENT=1 brings the old drain-every-present back (A/B checks).
static ID3D12CommandAllocator *s_allocs[2];
static UINT64 s_slot_fence[2];
static int s_frame;                  // half the current frame records into
static uint32_t s_vlo, s_vlim, s_tlo, s_tlim;   // vertex buffer halves [lo, lim)
static UINT64 s_ring_lo, s_ring_lim;            // upload ring half

static ID3D12RootSignature *s_rs_gfx, *s_rs_cs;
static ID3D12PipelineState *s_pso_pack, *s_pso_present;

// Shader-visible descriptor slots (fixed: every SRV/UAV the renderer uses has its own slot).
enum {
    SLOT_VRAM_SRV = 0, SLOT_RAW_UAV = 1,   // the pack table (t0, u0)
    SLOT_RAW_SRV, SLOT_SCRATCH_SRV, SLOT_UP_SRV, SLOT_CPRES_SRV,
    SLOT_FMV_SRV0, SLOT_FMV_SRV1, SLOT_FMV_SRV2,   // HD movie pictures (FMV_TEX, rotating)
    SLOT_FSR_OUT,                          // FSR's output, drawn into the back buffer
    SLOT_WIDE_SRV0,                        // + wide surface index
    SLOT_HD_NULL = SLOT_WIDE_SRV0 + 4,     // t1 when a textured batch has no HD replacement
    SLOT_HD0,                              // + HD cache entry index
    HD_CACHE_CAP = 2048,
    SLOT_COUNT = SLOT_HD0 + HD_CACHE_CAP
};
static ID3D12DescriptorHeap *s_heap_srv, *s_heap_rtv, *s_heap_dsv;
static UINT s_inc_srv, s_inc_rtv, s_inc_dsv;
enum { RTV_VRAM = 0, RTV_WIDE0 = 1, RTV_BACK0 = 5, RTV_FSR_COLOR = 8, RTV_FSR_DEPTH = 9, RTV_FSR_MVEC = 10, RTV_COUNT = 11 };
enum { DSV_MAIN = 0, DSV_WIDE0 = 1, DSV_COUNT = 5 };

static D3D12_CPU_DESCRIPTOR_HANDLE cpu_srv(int slot) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = s_heap_srv->GetCPUDescriptorHandleForHeapStart();
    h.ptr += (SIZE_T)slot * s_inc_srv;
    return h;
}
static D3D12_GPU_DESCRIPTOR_HANDLE gpu_srv(int slot) {
    D3D12_GPU_DESCRIPTOR_HANDLE h = s_heap_srv->GetGPUDescriptorHandleForHeapStart();
    h.ptr += (UINT64)slot * s_inc_srv;
    return h;
}
static D3D12_CPU_DESCRIPTOR_HANDLE cpu_rtv(int slot) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = s_heap_rtv->GetCPUDescriptorHandleForHeapStart();
    h.ptr += (SIZE_T)slot * s_inc_rtv;
    return h;
}
static D3D12_CPU_DESCRIPTOR_HANDLE cpu_dsv(int slot) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = s_heap_dsv->GetCPUDescriptorHandleForHeapStart();
    h.ptr += (SIZE_T)slot * s_inc_dsv;
    return h;
}

// A texture and its tracked resource state.
struct Tex {
    ID3D12Resource *res;
    D3D12_RESOURCE_STATES st;
    int w, h;
};
static const D3D12_RESOURCE_STATES ST_SRV =
    (D3D12_RESOURCE_STATES)(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

static void to(ID3D12GraphicsCommandList *cl, Tex *t, D3D12_RESOURCE_STATES want) {
    if (t->st == want) return;
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = t->res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = t->st;
    b.Transition.StateAfter = want;
    cl->ResourceBarrier(1, &b);
    t->st = want;
}

static ID3D12GraphicsCommandList *cmd(void) {
    if (!s_cl_open) {
        s_cl->Reset(s_alloc, nullptr);
        s_cl->SetDescriptorHeaps(1, &s_heap_srv);
        s_cl_open = true;
    }
    return s_cl;
}

// ---------------------------------------------------------------- renderer state (mirrors gpu_vk_renderer.c)
static int s_aspect_num = 4, s_aspect_den = 3;
static int s_present_mode_req = 1;   // 1 tear-free, 0 immediate (may tear), -1 mailbox-like
static int s_scale = 1;
static uint16_t *s_vram;             // gpu.c's CPU VRAM array (1024x512)
static int s_ready, s_ctx_ok;
static int s_texfilter;

static Tex s_vram_tex;               // RGBA8 hr render target
static Tex s_raw;                    // R16_UINT native raw mirror
static Tex s_ds;                     // D24S8, stencil = bit15 mirror
static Tex s_scratch;                // hr, VRAM->VRAM copy staging
static Tex s_up;                     // native RGBA8 CPU upload image

#define WIDE_MAX_SURF 4
static Tex s_wide[WIDE_MAX_SURF], s_wide_ds[WIDE_MAX_SURF];
static int s_wide_base[WIDE_MAX_SURF] = {-1, -1, -1, -1};
static int s_wide_w = 0, s_wide_offset = 0, s_wide_cur = -1, s_wide_cur_base = 0;
static int view_enabled, view_shift, view_pad_left, view_pad_right;

typedef struct { float shift, xoff, xhalf; } GeoPush;
typedef struct {
    float shift, xoff, xhalf;
    int semipass, maskset, filter;
    int pad[2];
    int twin[4];
} TexPush;
typedef struct {
    float shift;
    int stp_pass, maskset, src_div;
    int src_off[2];
    int pad[2];
    int rect[4];
} BlitPush;
typedef struct { int scale, off_x, off_y; } PackPush;
typedef struct { float src_rect[4]; int linear; } PresentPush;

#define PIPE_PROGS 3
#define PIPE_BLENDS 5
#define PIPE_STENCILS 3
#define PIPE_CMASKS 2
static ID3D12PipelineState *s_pipe[PIPE_PROGS * PIPE_BLENDS * PIPE_STENCILS * PIPE_CMASKS];

typedef struct { float x, y, r, g, b, a; } Vert;   // GEO vertex, stride 24
#define VBUF_VERTS 131072   // two halves (frames in flight), 65536 each
static ID3D12Resource *s_vbuf;
static Vert *s_vmap;
static uint32_t s_vcount, s_vbase;
static int s_geo_semi = -2, s_geo_mask = 0, s_geo_check = 0, s_geo_mirror_suppress = 0;

static int s_pc_valid = 0;
static float s_pc_x[3], s_pc_y[3];
static int s_pq_valid = 0;
static float s_pq[3];

#define TEXV 24   // 19 native + HD origin u/v, source w/h, alpha mode (T076)
typedef struct { float v[TEXV]; } TexVert;
#define TBUF_VERTS 49152    // two halves, 24576 each
static ID3D12Resource *s_tbuf;
static TexVert *s_tmap;
static uint32_t s_tcount, s_tbase;
static int s_tb_semi = -2, s_tb_mask = 0, s_tb_check = 0, s_tb_filter = 0;
static int s_tb_twin[4] = {0, 0, 0, 0};

static int s_da_x1, s_da_y1, s_da_x2 = VRAM_W - 1, s_da_y2 = VRAM_H - 1;
static int s_off_x, s_off_y;
static int s_semi_en = 0, s_semi_mode = 0;
static int s_mask_set = 0, s_mask_check = 0;
static int s_tw_mask_x = 0, s_tw_mask_y = 0, s_tw_off_x = 0, s_tw_off_y = 0;
static int s_mod_r = 128, s_mod_g = 128, s_mod_b = 128, s_mod_raw = 0;

typedef struct { int set, x0, y0, x1, y1; } DirtyRect;
static DirtyRect s_pack_dirty;
static int s_gpu_dirty;
static int s_depth24_skip_up;
static DirtyRect s_d24_skip_fb;
#define UP_RECTS_MAX 64
static DirtyRect s_up_rects[UP_RECTS_MAX];
static int s_up_nrects = 0;
static DirtyRect s_geo_bbox;

static void flush_geometry(void);
static void flush_tex_batch(void);
static void flush_cpu_upload(void);
static void pack_flush(void);
static void depth24_upload_policy(void);
static void ensure_cpu(void);
static void gpu_sync(void);

static float px_shift(void) { return 0.5f / (float)s_scale - 1.0f / 64.0f; }

static void rect_clear(DirtyRect *r) { r->set = 0; }
static void rect_add(DirtyRect *r, int x0, int y0, int x1, int y1) {
    if (x0 > x1 || y0 > y1) return;
    if (!r->set) { r->x0 = x0; r->y0 = y0; r->x1 = x1; r->y1 = y1; r->set = 1; return; }
    if (x0 < r->x0) r->x0 = x0;
    if (y0 < r->y0) r->y0 = y0;
    if (x1 > r->x1) r->x1 = x1;
    if (y1 > r->y1) r->y1 = y1;
}
static int rect_intersects(const DirtyRect *r, int x0, int y0, int x1, int y1) {
    if (!r->set) return 0;
    return !(x1 < r->x0 || x0 > r->x1 || y1 < r->y0 || y0 > r->y1);
}

// Exact upload rects (gpu_vk_renderer.c up_add: merge only when no uncovered pixel is added).
static void up_add(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > VRAM_W - 1) x1 = VRAM_W - 1;
    if (y1 > VRAM_H - 1) y1 = VRAM_H - 1;
    if (x0 > x1 || y0 > y1) return;
    for (int i = 0; i < s_up_nrects; i++) {
        DirtyRect *r = &s_up_rects[i];
        if (x0 >= r->x0 && x1 <= r->x1 && y0 >= r->y0 && y1 <= r->y1) return;
        if (x0 <= r->x0 && x1 >= r->x1 && y0 <= r->y0 && y1 >= r->y1) {
            r->x0 = x0; r->y0 = y0; r->x1 = x1; r->y1 = y1;
            return;
        }
        if (y0 == r->y0 && y1 == r->y1 && x0 <= r->x1 + 1 && x1 >= r->x0 - 1) {
            if (x0 < r->x0) r->x0 = x0;
            if (x1 > r->x1) r->x1 = x1;
            return;
        }
        if (x0 == r->x0 && x1 == r->x1 && y0 <= r->y1 + 1 && y1 >= r->y0 - 1) {
            if (y0 < r->y0) r->y0 = y0;
            if (y1 > r->y1) r->y1 = y1;
            return;
        }
    }
    if (s_up_nrects >= UP_RECTS_MAX) {
        if (s_ready) {
            flush_cpu_upload();
        } else {
            DirtyRect *r = &s_up_rects[0];
            for (int i = 1; i < s_up_nrects; i++) {
                if (s_up_rects[i].x0 < r->x0) r->x0 = s_up_rects[i].x0;
                if (s_up_rects[i].y0 < r->y0) r->y0 = s_up_rects[i].y0;
                if (s_up_rects[i].x1 > r->x1) r->x1 = s_up_rects[i].x1;
                if (s_up_rects[i].y1 > r->y1) r->y1 = s_up_rects[i].y1;
            }
            if (x0 < r->x0) r->x0 = x0;
            if (y0 < r->y0) r->y0 = y0;
            if (x1 > r->x1) r->x1 = x1;
            if (y1 > r->y1) r->y1 = y1;
            s_up_nrects = 1;
            return;
        }
    }
    DirtyRect *r = &s_up_rects[s_up_nrects++];
    r->x0 = x0; r->y0 = y0; r->x1 = x1; r->y1 = y1; r->set = 1;
}
static void up_add_transfer(int x, int y, int w, int h) {
    x &= VRAM_W - 1;
    y &= VRAM_H - 1;
    if (w > VRAM_W) w = VRAM_W;
    if (h > VRAM_H) h = VRAM_H;
    if (w <= 0 || h <= 0) return;
    int w1 = w, w2 = 0, h1 = h, h2 = 0;
    if (x + w > VRAM_W) { w1 = VRAM_W - x; w2 = w - w1; }
    if (y + h > VRAM_H) { h1 = VRAM_H - y; h2 = h - h1; }
    up_add(x, y, x + w1 - 1, y + h1 - 1);
    if (w2) up_add(0, y, w2 - 1, y + h1 - 1);
    if (h2) up_add(x, 0, x + w1 - 1, h2 - 1);
    if (w2 && h2) up_add(0, 0, w2 - 1, h2 - 1);
}

static inline void rgb555_to_rgba8(uint16_t p, uint8_t out[4]) {
    out[0] = (uint8_t)(((p) & 0x1F) << 3);
    out[1] = (uint8_t)(((p >> 5) & 0x1F) << 3);
    out[2] = (uint8_t)(((p >> 10) & 0x1F) << 3);
    out[3] = (uint8_t)((p & 0x8000) ? 0xFF : 0x00);
}

// ---------------------------------------------------------------- upload ring + sync
// One persistently mapped UPLOAD buffer, linearly sub-allocated and recycled at gpu_sync; requests larger than half the
// ring get their own buffer (released at the next sync).
#define RING_BYTES (48u << 20)
static ID3D12Resource *s_ring;
static uint8_t *s_ring_map;
static UINT64 s_ring_off;
#define DEDICATED_MAX 64
static ID3D12Resource *s_dedicated[DEDICATED_MAX];
static int s_dedicated_n;
static UINT64 s_dedicated_bytes;   // big HD uploads: sync before this many staging bytes pile up
#define DEDICATED_BYTES_MAX (256ull << 20)

static ID3D12Resource *make_buffer(UINT64 bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES st) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *r = nullptr;
    HRESULT hr = s_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, nullptr, IID_PPV_ARGS(&r));
    if (FAILED(hr)) { die("buffer allocation failed", hr); return nullptr; }
    return r;
}

// Upload space: returns the CPU pointer, the buffer and the offset inside it (aligned to `align`).
// May call gpu_sync, so callers allocate before they start recording a pass.
static uint8_t *ring_alloc(UINT64 bytes, UINT64 align, ID3D12Resource **buf, UINT64 *off) {
    if (bytes > RING_BYTES / 4) {   // more than half of this frame's half: a buffer of its own
        if (s_dedicated_n >= DEDICATED_MAX || s_dedicated_bytes + bytes > DEDICATED_BYTES_MAX) gpu_sync();
        ID3D12Resource *r = make_buffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!r) return nullptr;
        s_dedicated_bytes += bytes;
        void *p = nullptr;
        r->Map(0, nullptr, &p);
        s_dedicated[s_dedicated_n++] = r;
        *buf = r;
        *off = 0;
        return (uint8_t *)p;
    }
    UINT64 o = (s_ring_off + align - 1) & ~(align - 1);
    if (o + bytes > s_ring_lim) {
        gpu_sync();
        o = (s_ring_off + align - 1) & ~(align - 1);   // the start of this frame's half
    }
    s_ring_off = o + bytes;
    *buf = s_ring;
    *off = o;
    return s_ring_map + o;
}

static void drain_debug_messages(void) {
    if (!s_info) return;
    UINT64 n = s_info->GetNumStoredMessages();
    for (UINT64 i = 0; i < n && i < 32; i++) {
        SIZE_T len = 0;
        s_info->GetMessage(i, nullptr, &len);
        D3D12_MESSAGE *m = (D3D12_MESSAGE *)malloc(len);
        if (m && SUCCEEDED(s_info->GetMessage(i, m, &len))) dlog("debug: %s", m->pDescription);
        free(m);
    }
    s_info->ClearStoredMessages();
}

static void submit(void) {
    if (!s_cl_open) return;
    HRESULT hr = s_cl->Close();
    s_cl_open = false;
    if (FAILED(hr)) { die("command list close failed", hr); drain_debug_messages(); return; }
    ID3D12CommandList *l = s_cl;
    s_queue->ExecuteCommandLists(1, &l);
    s_work_pending = true;
}

// [KONGO] T075: how long the emulation thread waits for the GPU, logged every 5 s with the presents and full drains
// (a slow stretch on the One X: GPU-bound when the wait is large, CPU-bound when it is near zero)
static LONGLONG s_wm_wait, s_wm_start, s_wm_freq;
static int s_wm_presents, s_wm_cpu_presents, s_wm_drains, s_wm_readbacks;
static long long s_wm_geo, s_wm_geo_v, s_wm_tex, s_wm_tex_v, s_wm_packs, s_wm_pack_px, s_wm_ups, s_wm_up_px, s_wm_fills,
    s_wm_fill_px, s_wm_copies, s_wm_copy_px;
static void fence_wait(UINT64 val) {
    if (s_fence->GetCompletedValue() >= val) return;
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    s_fence->SetEventOnCompletion(val, s_fence_ev);
    WaitForSingleObject(s_fence_ev, INFINITE);
    QueryPerformanceCounter(&b);
    s_wm_wait += b.QuadPart - a.QuadPart;
}
static void wait_meter_present(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!s_wm_freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        s_wm_freq = f.QuadPart;
        s_wm_start = now.QuadPart;
    }
    s_wm_presents++;
    if (now.QuadPart - s_wm_start < s_wm_freq * 5) return;
    static int on = -1;
    if (on < 0) { const char *e = getenv("KONGO_D3D12_WAIT_REPORT"); on = !(e && e[0] == '0'); }
    if (on)
        dlog("5 s: %d presents (%d 24-bit/CPU), GPU wait %.0f ms, full drains %d (VRAM readbacks %d)", s_wm_presents,
             s_wm_cpu_presents, 1000.0 * (double)s_wm_wait / (double)s_wm_freq, s_wm_drains, s_wm_readbacks);
    s_wm_start = now.QuadPart;
    s_wm_wait = 0;
    if (on)
        dlog("    geometry %lld batches %lld verts, textured %lld batches %lld verts, packs %lld (%lld px), uploads %lld (%lld px), "
             "fills %lld (%lld px), copies %lld (%lld px)", s_wm_geo, s_wm_geo_v, s_wm_tex, s_wm_tex_v, s_wm_packs,
             s_wm_pack_px, s_wm_ups, s_wm_up_px, s_wm_fills, s_wm_fill_px, s_wm_copies, s_wm_copy_px);
    s_wm_geo = s_wm_geo_v = s_wm_tex = s_wm_tex_v = s_wm_packs = s_wm_pack_px = s_wm_ups = s_wm_up_px = 0;
    s_wm_fills = s_wm_fill_px = s_wm_copies = s_wm_copy_px = 0;
    s_wm_presents = s_wm_cpu_presents = s_wm_drains = s_wm_readbacks = 0;
}

static void wait_idle(void) {
    s_queue->Signal(s_fence, ++s_fence_val);
    fence_wait(s_fence_val);
}

// Drain all submitted work, then recycle the allocator, the upload ring and the vertex cursors. An open (unflushed)
// batch's vertices move to offset 0 so its eventual draw stays contiguous (as in the Vulkan backend).
// The halves of frame slot f; the cursors restart there (nothing of an open batch may be pending).
static void set_half(int f) {
    s_vlo = f ? VBUF_VERTS / 2 : 0;
    s_vlim = s_vlo + VBUF_VERTS / 2;
    s_tlo = f ? TBUF_VERTS / 2 : 0;
    s_tlim = s_tlo + TBUF_VERTS / 2;
    s_ring_lo = f ? RING_BYTES / 2 : 0;
    s_ring_lim = s_ring_lo + RING_BYTES / 2;
    s_vbase = s_vlo;
    s_tbase = s_tlo;
    s_ring_off = s_ring_lo;
}

static void gpu_sync(void) {
    submit();
    if (s_work_pending) {
        s_wm_drains++;
        wait_idle();
        s_alloc->Reset();
        s_work_pending = false;
    }
    for (int i = 0; i < s_dedicated_n; i++) release(s_dedicated[i]);
    s_dedicated_n = 0;
    s_dedicated_bytes = 0;
    s_ring_off = s_ring_lo;
    if (s_vmap) {
        if (s_vcount && s_vbase != s_vlo) memmove(s_vmap + s_vlo, s_vmap + s_vbase, (size_t)s_vcount * sizeof(Vert));
        s_vbase = s_vlo;
    }
    if (s_tmap) {
        if (s_tcount && s_tbase != s_tlo) memmove(s_tmap + s_tlo, s_tmap + s_tbase, (size_t)s_tcount * sizeof(TexVert));
        s_tbase = s_tlo;
    }
    drain_debug_messages();
}

// After a Present: the next frame records into the other half once the frame that last used it (two presents ago) has
// left the GPU. Anything still open (a batch, big dedicated uploads) falls back to the full drain.
static void frame_end(void) {
    static int sync_present = -1;
    if (sync_present < 0) {
        const char *e = getenv("KONGO_D3D12_SYNC_PRESENT");
        sync_present = (e && e[0] == '1') ? 1 : 0;
        dlog("frames in flight: %s", sync_present ? "off (KONGO_D3D12_SYNC_PRESENT)" : "2");
    }
    wait_meter_present();
    if (sync_present || s_cl_open || s_vcount || s_tcount || s_dedicated_n) { gpu_sync(); return; }
    s_queue->Signal(s_fence, ++s_fence_val);
    s_slot_fence[s_frame] = s_fence_val;
    s_frame ^= 1;
    const UINT64 need = s_slot_fence[s_frame];
    if (need) fence_wait(need);
    s_alloc = s_allocs[s_frame];
    s_alloc->Reset();
    set_half(s_frame);
    drain_debug_messages();
}

// ---------------------------------------------------------------- resources
static int make_tex(Tex *t, DXGI_FORMAT fmt, int w, int h, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES st,
                    const D3D12_CLEAR_VALUE *clear) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = (UINT64)w;
    d.Height = (UINT)h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    HRESULT hr = s_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, clear, IID_PPV_ARGS(&t->res));
    if (FAILED(hr)) return die("texture allocation failed", hr);
    t->st = st;
    t->w = w;
    t->h = h;
    return 1;
}
static void free_tex(Tex *t) {
    release(t->res);
    t->w = t->h = 0;
}
static void make_srv(Tex *t, DXGI_FORMAT fmt, int slot) {
    D3D12_SHADER_RESOURCE_VIEW_DESC v = {};
    v.Format = fmt;
    v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    v.Texture2D.MipLevels = 1;
    s_dev->CreateShaderResourceView(t->res, &v, cpu_srv(slot));
}
static int make_color_target(Tex *t, int w, int h, int rtv_slot) {
    D3D12_CLEAR_VALUE cv = {};
    cv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (!make_tex(t, DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                  D3D12_RESOURCE_STATE_RENDER_TARGET, &cv))
        return 0;
    s_dev->CreateRenderTargetView(t->res, nullptr, cpu_rtv(rtv_slot));
    return 1;
}
static int make_depth_target(Tex *t, int w, int h, int dsv_slot) {
    D3D12_CLEAR_VALUE cv = {};
    cv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    if (!make_tex(t, DXGI_FORMAT_D24_UNORM_S8_UINT, w, h,
                  (D3D12_RESOURCE_FLAGS)(D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE),
                  D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv))
        return 0;
    s_dev->CreateDepthStencilView(t->res, nullptr, cpu_dsv(dsv_slot));
    return 1;
}

static ID3D12RootSignature *make_root_signature(const D3D12_ROOT_SIGNATURE_DESC *d) {
    ID3DBlob *blob = nullptr, *err = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    if (FAILED(hr)) {
        dlog("root signature: %s", err ? (const char *)err->GetBufferPointer() : "serialize failed");
        release(err);
        return nullptr;
    }
    ID3D12RootSignature *rs = nullptr;
    hr = s_dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&rs));
    release(blob);
    if (FAILED(hr)) { die("CreateRootSignature failed", hr); return nullptr; }
    return rs;
}

static int create_root_signatures(void) {
    // Graphics: b0 = 12 root constants, t0 = one SRV table, t1 = the HD replacement table (T076), s0 point / s1 linear
    // clamp samplers.
    D3D12_DESCRIPTOR_RANGE srv = {};
    srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv.NumDescriptors = 1;
    D3D12_DESCRIPTOR_RANGE hd = srv;
    hd.BaseShaderRegister = 1;
    D3D12_ROOT_PARAMETER p[3] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[0].Constants.Num32BitValues = 12;
    p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[1].DescriptorTable.NumDescriptorRanges = 1;
    p[1].DescriptorTable.pDescriptorRanges = &srv;
    p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    p[2] = p[1];
    p[2].DescriptorTable.pDescriptorRanges = &hd;
    D3D12_STATIC_SAMPLER_DESC smp[2] = {};
    for (int i = 0; i < 2; i++) {
        smp[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        smp[i].AddressU = smp[i].AddressV = smp[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        smp[i].MaxLOD = D3D12_FLOAT32_MAX;
        smp[i].ShaderRegister = (UINT)i;
        smp[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC d = {};
    d.NumParameters = 3;
    d.pParameters = p;
    d.NumStaticSamplers = 2;
    d.pStaticSamplers = smp;
    d.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    s_rs_gfx = make_root_signature(&d);

    // Compute (pack): b0 = 3 root constants, table = { t0 hr SRV, u0 raw UAV }.
    D3D12_DESCRIPTOR_RANGE r[2] = {};
    r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    r[0].NumDescriptors = 1;
    r[0].OffsetInDescriptorsFromTableStart = 0;
    r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    r[1].NumDescriptors = 1;
    r[1].OffsetInDescriptorsFromTableStart = 1;
    D3D12_ROOT_PARAMETER c[2] = {};
    c[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    c[0].Constants.Num32BitValues = 3;
    c[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    c[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    c[1].DescriptorTable.NumDescriptorRanges = 2;
    c[1].DescriptorTable.pDescriptorRanges = r;
    c[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC dc = {};
    dc.NumParameters = 2;
    dc.pParameters = c;
    s_rs_cs = make_root_signature(&dc);
    return s_rs_gfx && s_rs_cs;
}

// Graphics pipeline for (program GEO/TEX/BLIT, blend 0 off or PS1 mode+1, stencil 0 SET / 1 CHECK-keep /
// 2 CHECK-invert, colour writes masked). Created lazily and cached.
static ID3D12PipelineState *get_pipeline(int prog, int blend, int stencil, int cmask) {
    int key = ((prog * PIPE_BLENDS + blend) * PIPE_STENCILS + stencil) * PIPE_CMASKS + cmask;
    if (s_pipe[key]) return s_pipe[key];
    static const D3D12_INPUT_ELEMENT_DESC geo_in[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    static const D3D12_INPUT_ELEMENT_DESC tex_in[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 5, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 56, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 6, DXGI_FORMAT_R32_FLOAT, 0, 72, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 7, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 76, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 8, DXGI_FORMAT_R32_FLOAT, 0, 92, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
    d.pRootSignature = s_rs_gfx;
    if (prog == 0) {
        d.VS = {k_geo_vs, sizeof k_geo_vs};
        d.PS = {k_geo_ps, sizeof k_geo_ps};
        d.InputLayout = {geo_in, 2};
    } else if (prog == 1) {
        d.VS = {k_tex_vs, sizeof k_tex_vs};
        d.PS = {k_tex_ps, sizeof k_tex_ps};
        d.InputLayout = {tex_in, 11};
    } else {
        d.VS = {k_blit_vs, sizeof k_blit_vs};
        d.PS = {k_blit_ps, sizeof k_blit_ps};
    }
    D3D12_RENDER_TARGET_BLEND_DESC &b = d.BlendState.RenderTarget[0];
    b.RenderTargetWriteMask = cmask ? 0 : D3D12_COLOR_WRITE_ENABLE_ALL;
    b.LogicOp = D3D12_LOGIC_OP_NOOP;
    b.SrcBlendAlpha = D3D12_BLEND_ONE;
    b.DestBlendAlpha = D3D12_BLEND_ZERO;
    b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.SrcBlend = D3D12_BLEND_ONE;
    b.DestBlend = D3D12_BLEND_ZERO;
    b.BlendOp = D3D12_BLEND_OP_ADD;
    if (blend) {
        b.BlendEnable = TRUE;
        switch (blend - 1) {
        case 0:  // B/2 + F/2 (blend factor 0.5)
            b.SrcBlend = D3D12_BLEND_BLEND_FACTOR; b.DestBlend = D3D12_BLEND_BLEND_FACTOR; break;
        case 1:  // B + F
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_ONE; break;
        case 2:  // B - F
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_ONE; b.BlendOp = D3D12_BLEND_OP_REV_SUBTRACT; break;
        case 3:  // B + F/4 (blend factor 0.25)
            b.SrcBlend = D3D12_BLEND_BLEND_FACTOR; b.DestBlend = D3D12_BLEND_ONE; break;
        }
    }
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    D3D12_DEPTH_STENCIL_DESC &ds = d.DepthStencilState;
    ds.DepthEnable = FALSE;
    ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    ds.StencilEnable = TRUE;
    ds.StencilReadMask = 0x01;
    ds.StencilWriteMask = 0x01;
    D3D12_DEPTH_STENCILOP_DESC so = {};
    so.StencilFailOp = D3D12_STENCIL_OP_KEEP;
    so.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
    if (stencil == 0) { so.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS; so.StencilPassOp = D3D12_STENCIL_OP_REPLACE; }
    else if (stencil == 1) { so.StencilFunc = D3D12_COMPARISON_FUNC_EQUAL; so.StencilPassOp = D3D12_STENCIL_OP_KEEP; }
    else { so.StencilFunc = D3D12_COMPARISON_FUNC_EQUAL; so.StencilPassOp = D3D12_STENCIL_OP_INVERT; }
    ds.FrontFace = so;
    ds.BackFace = so;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    d.SampleDesc.Count = 1;
    ID3D12PipelineState *p = nullptr;
    HRESULT hr = s_dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&p));
    if (FAILED(hr)) { die("graphics pipeline creation failed", hr); return nullptr; }
    s_pipe[key] = p;
    return p;
}

static int create_fixed_pipelines(void) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC c = {};
    c.pRootSignature = s_rs_cs;
    c.CS = {k_pack_cs, sizeof k_pack_cs};
    HRESULT hr = s_dev->CreateComputePipelineState(&c, IID_PPV_ARGS(&s_pso_pack));
    if (FAILED(hr)) return die("pack pipeline creation failed", hr);

    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
    d.pRootSignature = s_rs_gfx;
    d.VS = {k_present_vs, sizeof k_present_vs};
    d.PS = {k_present_ps, sizeof k_present_ps};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    d.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
    d.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    d.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    d.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
    d.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    hr = s_dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&s_pso_present));
    if (FAILED(hr)) return die("present pipeline creation failed", hr);
    return 1;
}

// ---------------------------------------------------------------- AMD FSR (T075)
// KONGO_UPSCALER=fsr: FSR 3.1.6 native AA on the presented image (KONGO_FSR_MODE=quality: rendered at 1/1.5 of the
// window and upscaled, the fallback for slower GPUs), and FSR Frame Generation 3.1.6 2x through FFX's proxy swapchain
// (KONGO_FG=off: none; KONGO_DLSS=off: no AA, as for the OpenGL present). kongo_fsr.cpp drives the FFX API.
static bool s_fsr_want, s_fsr_fg;   // FSR in use; frame generation wanted (and its proxy swapchain made)
static bool s_fsr_quality, s_fsr_broken;
static unsigned s_vendor;
static IDXGISwapChain4 *s_fsr_swap;  // the proxy (= s_sc; no reference of its own)
static Tex s_fsr_color, s_fsr_depth, s_fsr_mvec, s_fsr_out;
static int s_fsr_w, s_fsr_h, s_fsr_rw, s_fsr_rh;   // output / render size the contexts were made for (0: none)
static bool env_off(const char *name) {
    const char *e = getenv(name);
    return e && (*e == '0' || !_stricmp(e, "off") || !_stricmp(e, "false"));
}
static void fsr_load(void) {
    const char *u = getenv("KONGO_UPSCALER");
    s_fsr_want = u && !_stricmp(u, "fsr");
    if (!s_fsr_want) return;
    const char *m = getenv("KONGO_FSR_MODE");
    s_fsr_quality = m && !_stricmp(m, "quality");
    // FSR 3.1.6, as on the Xbox One X: never the FSR 4 INT8 models (non-AMD) nor FSR 4 / ML FG (AMD RDNA 3/4)
    if (!getenv("KONGO_FSR_MODEL")) _putenv("KONGO_FSR_MODEL=fsr3");
    kfsr::prefer_fsr3(true);
    if (!kfsr::load(s_dev, s_vendor, !env_off("KONGO_DLSS"), !env_off("KONGO_FG"))) {
        dlog("FSR unavailable: plain present");
        s_fsr_want = false;
        return;
    }
    s_fsr_fg = kfsr::fg_available();
}
static void gpu_sync(void);
static void fsr_free_size(void) {
    if (!s_fsr_w) return;
    gpu_sync();
    kfsr::destroy();
    free_tex(&s_fsr_color);
    free_tex(&s_fsr_depth);
    free_tex(&s_fsr_mvec);
    free_tex(&s_fsr_out);
    s_fsr_w = s_fsr_h = s_fsr_rw = s_fsr_rh = 0;
}

// ---------------------------------------------------------------- swapchain
#define SC_BUFFERS 3   // array size; s_nbuf in use (3 through FSR frame generation's proxy, else 2)
static int s_nbuf = 2;
static IDXGISwapChain3 *s_sc;
static ID3D12Resource *s_back[SC_BUFFERS];
static D3D12_RESOURCE_STATES s_back_st[SC_BUFFERS];
static int s_sc_w, s_sc_h;
static bool s_tearing;

static void client_size(int *w, int *h) {
#ifdef KONGO_UWP
    SDL_GetWindowSizeInPixels(s_win, w, h);
#else
    RECT r = {};
    GetClientRect(s_hwnd, &r);
    *w = r.right - r.left;
    *h = r.bottom - r.top;
#endif
}
static void get_back_buffers(void) {
    for (int i = 0; i < s_nbuf; i++) {
        s_sc->GetBuffer((UINT)i, IID_PPV_ARGS(&s_back[i]));
        s_dev->CreateRenderTargetView(s_back[i], nullptr, cpu_rtv(RTV_BACK0 + i));
        s_back_st[i] = D3D12_RESOURCE_STATE_PRESENT;
    }
}
static int create_swapchain(void) {
    int w, h;
    client_size(&w, &h);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    IDXGIFactory5 *f5 = nullptr;
    BOOL tear = FALSE;
    if (SUCCEEDED(s_factory->QueryInterface(IID_PPV_ARGS(&f5)))) {
        if (FAILED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof tear))) tear = FALSE;
        release(f5);
    }
    s_tearing = tear != FALSE;
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.Flags = s_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr = S_OK;
#ifdef KONGO_UWP
    s_fsr_fg = false;  // the FidelityFX FG proxy swapchain needs an HWND (T075: CoreWindow FG is still to do)
#endif
    if (s_fsr_fg) {
        // [KONGO] T075: FSR frame generation presents through its own proxy swapchain
        s_nbuf = 3;
        d.BufferCount = (UINT)s_nbuf;
        IDXGISwapChain4 *s4 = kfsr::create_swapchain(s_factory, s_queue, s_hwnd, &d);
        if (s4) {
            hr = s4->QueryInterface(IID_PPV_ARGS(&s_sc));
            s4->Release();
            if (FAILED(hr)) return die("IDXGISwapChain3 unavailable (FSR proxy)", hr);
            s_fsr_swap = s4;
        } else s_fsr_fg = false;
    }
    if (!s_sc) {
        s_nbuf = 2;
        d.BufferCount = (UINT)s_nbuf;
        IDXGISwapChain1 *sc1 = nullptr;
#ifdef KONGO_UWP
        hr = s_factory->CreateSwapChainForCoreWindow(s_queue, s_corewin, &d, nullptr, &sc1);
        if (FAILED(hr)) return die("CreateSwapChainForCoreWindow failed", hr);
#else
        hr = s_factory->CreateSwapChainForHwnd(s_queue, s_hwnd, &d, nullptr, nullptr, &sc1);
        if (FAILED(hr)) return die("CreateSwapChainForHwnd failed", hr);
#endif
        hr = sc1->QueryInterface(IID_PPV_ARGS(&s_sc));
        release(sc1);
        if (FAILED(hr)) return die("IDXGISwapChain3 unavailable", hr);
    }
#ifndef KONGO_UWP
    s_factory->MakeWindowAssociation(s_hwnd, DXGI_MWA_NO_ALT_ENTER);
#endif
    s_sc_w = w;
    s_sc_h = h;
    get_back_buffers();
    return 1;
}
// Follow the window's client size (resize, fullscreen toggles).
static void track_window_size(void) {
    int w, h;
    client_size(&w, &h);
    if (w < 1 || h < 1 || (w == s_sc_w && h == s_sc_h)) return;
    gpu_sync();
    fsr_free_size();   // (FSR's contexts first: frame generation waits for the proxy's pending presents)
    for (int i = 0; i < SC_BUFFERS; i++) release(s_back[i]);
    HRESULT hr = s_sc->ResizeBuffers((UINT)s_nbuf, (UINT)w, (UINT)h, DXGI_FORMAT_B8G8R8A8_UNORM,
                                     s_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    if (FAILED(hr)) die("ResizeBuffers failed", hr);
    else { s_sc_w = w; s_sc_h = h; }
    get_back_buffers();
}

// ---------------------------------------------------------------- init / shutdown
static int create_render_targets(void) {
    const int S = s_scale, W = VRAM_W * S, H = VRAM_H * S;
    if (!make_color_target(&s_vram_tex, W, H, RTV_VRAM)) return 0;
    make_srv(&s_vram_tex, DXGI_FORMAT_R8G8B8A8_UNORM, SLOT_VRAM_SRV);
    if (!make_tex(&s_raw, DXGI_FORMAT_R16_UINT, VRAM_W, VRAM_H, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                  D3D12_RESOURCE_STATE_COPY_DEST, nullptr))
        return 0;
    make_srv(&s_raw, DXGI_FORMAT_R16_UINT, SLOT_RAW_SRV);
    D3D12_UNORDERED_ACCESS_VIEW_DESC u = {};
    u.Format = DXGI_FORMAT_R16_UINT;
    u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    s_dev->CreateUnorderedAccessView(s_raw.res, nullptr, &u, cpu_srv(SLOT_RAW_UAV));
    if (!make_depth_target(&s_ds, W, H, DSV_MAIN)) return 0;
    if (!make_tex(&s_scratch, DXGI_FORMAT_R8G8B8A8_UNORM, W, H, D3D12_RESOURCE_FLAG_NONE,
                  D3D12_RESOURCE_STATE_COPY_DEST, nullptr))
        return 0;
    make_srv(&s_scratch, DXGI_FORMAT_R8G8B8A8_UNORM, SLOT_SCRATCH_SRV);
    if (!make_tex(&s_up, DXGI_FORMAT_R8G8B8A8_UNORM, VRAM_W, VRAM_H, D3D12_RESOURCE_FLAG_NONE,
                  D3D12_RESOURCE_STATE_COPY_DEST, nullptr))
        return 0;
    make_srv(&s_up, DXGI_FORMAT_R8G8B8A8_UNORM, SLOT_UP_SRV);
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC nv = {};
        nv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        nv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        nv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nv.Texture2D.MipLevels = 1;
        s_dev->CreateShaderResourceView(nullptr, &nv, cpu_srv(SLOT_HD_NULL));
    }

    // Clear colour (black) and stencil (0); the full upload below then seeds VRAM and the raw mirror.
    ID3D12GraphicsCommandList *cl = cmd();
    const float black[4] = {0, 0, 0, 0};
    cl->ClearRenderTargetView(cpu_rtv(RTV_VRAM), black, 0, nullptr);
    cl->ClearDepthStencilView(cpu_dsv(DSV_MAIN), D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0, 0,
                              nullptr);

    s_vbuf = make_buffer((UINT64)VBUF_VERTS * sizeof(Vert), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    s_tbuf = make_buffer((UINT64)TBUF_VERTS * sizeof(TexVert), D3D12_HEAP_TYPE_UPLOAD,
                         D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!s_vbuf || !s_tbuf) return 0;
    s_vbuf->Map(0, nullptr, (void **)&s_vmap);
    s_tbuf->Map(0, nullptr, (void **)&s_tmap);
    s_vcount = s_tcount = 0;
    set_half(s_frame);
    gpu_sync();
    s_ready = 1;
    // CPU VRAM writes made before the device existed only reached the CPU array: seed one full upload.
    up_add(0, 0, VRAM_W - 1, VRAM_H - 1);
    flush_cpu_upload();
    return 1;
}

static int init_device(void) {
    UINT flags = 0;
    const char *dbg = getenv("KONGO_D3D12_DEBUG");
    if (dbg && *dbg == '1') {
        ID3D12Debug *d = nullptr;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) {
            d->EnableDebugLayer();
            release(d);
            flags |= DXGI_CREATE_FACTORY_DEBUG;
            dlog("debug layer on");
        }
    }
    HRESULT hr = CreateDXGIFactory2(flags, IID_PPV_ARGS(&s_factory));
    if (FAILED(hr)) return die("CreateDXGIFactory2 failed", hr);
    // The high-performance adapter first (laptops with two GPUs), else the default one.
    IDXGIFactory6 *f6 = nullptr;
    IDXGIAdapter1 *ad = nullptr;
    if (SUCCEEDED(s_factory->QueryInterface(IID_PPV_ARGS(&f6)))) {
        f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad));
        release(f6);
    }
    hr = D3D12CreateDevice(ad, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&s_dev));
    if (ad) {
        DXGI_ADAPTER_DESC1 ds = {};
        ad->GetDesc1(&ds);
        char name[128];
        WideCharToMultiByte(CP_UTF8, 0, ds.Description, -1, name, sizeof name, nullptr, nullptr);
        dlog("adapter: %s", name);
        s_vendor = ds.VendorId;
        release(ad);
    }
    if (FAILED(hr)) return die("D3D12CreateDevice failed", hr);
    if (flags && SUCCEEDED(s_dev->QueryInterface(IID_PPV_ARGS(&s_info)))) {
        s_info->SetMuteDebugOutput(FALSE);
        D3D12_MESSAGE_SEVERITY deny[] = {D3D12_MESSAGE_SEVERITY_INFO, D3D12_MESSAGE_SEVERITY_MESSAGE};
        D3D12_INFO_QUEUE_FILTER filt = {};
        filt.DenyList.NumSeverities = 2;
        filt.DenyList.pSeverityList = deny;
        s_info->PushStorageFilter(&filt);
    }
    D3D12_COMMAND_QUEUE_DESC q = {};
    q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = s_dev->CreateCommandQueue(&q, IID_PPV_ARGS(&s_queue));
    if (FAILED(hr)) return die("CreateCommandQueue failed", hr);
    for (int i = 0; i < 2; i++) {
        hr = s_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s_allocs[i]));
        if (FAILED(hr)) return die("CreateCommandAllocator failed", hr);
        s_slot_fence[i] = 0;
    }
    s_frame = 0;
    s_alloc = s_allocs[0];
    hr = s_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s_alloc, nullptr, IID_PPV_ARGS(&s_cl));
    if (FAILED(hr)) return die("CreateCommandList failed", hr);
    s_cl->Close();
    s_cl_open = false;
    hr = s_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s_fence));
    if (FAILED(hr)) return die("CreateFence failed", hr);
    s_fence_ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    D3D12_DESCRIPTOR_HEAP_DESC h = {};
    h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    h.NumDescriptors = SLOT_COUNT;
    h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = s_dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&s_heap_srv));
    if (FAILED(hr)) return die("SRV heap creation failed", hr);
    h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    h.NumDescriptors = RTV_COUNT;
    h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hr = s_dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&s_heap_rtv));
    if (FAILED(hr)) return die("RTV heap creation failed", hr);
    h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    h.NumDescriptors = DSV_COUNT;
    hr = s_dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&s_heap_dsv));
    if (FAILED(hr)) return die("DSV heap creation failed", hr);
    s_inc_srv = s_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    s_inc_rtv = s_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    s_inc_dsv = s_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

    s_ring = make_buffer(RING_BYTES, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!s_ring) return 0;
    s_ring->Map(0, nullptr, (void **)&s_ring_map);
    set_half(s_frame);
    return 1;
}

static void wide_free_all(void);
static void cpres_free(void);
static ID3D12Resource *s_rb;   // VRAM readback buffer (raw mirror, pitch 2048)

static void hd_free_all(void);
static void fu_stop(void);
static void d3d_shutdown(void) {
    if (!s_dev) return;
    if (s_queue && s_fence) { submit(); wait_idle(); }
    s_work_pending = false;
    fu_stop();
    gpu_fmv_hd_shutdown();   // decoders and held pictures; the next lookup reloads the pack
    hd_free_all();
    wide_free_all();
    cpres_free();
    for (auto &p : s_pipe) release(p);
    release(s_pso_pack);
    release(s_pso_present);
    release(s_rs_gfx);
    release(s_rs_cs);
    free_tex(&s_vram_tex);
    free_tex(&s_raw);
    free_tex(&s_ds);
    free_tex(&s_scratch);
    free_tex(&s_up);
    if (s_vbuf) { release(s_vbuf); s_vmap = nullptr; }
    if (s_tbuf) { release(s_tbuf); s_tmap = nullptr; }
    for (int i = 0; i < s_dedicated_n; i++) release(s_dedicated[i]);
    s_dedicated_n = 0;
    release(s_ring);
    s_ring_map = nullptr;
    release(s_rb);
    if (s_fsr_want) {
        fsr_free_size();
        kfsr::shutdown(s_fsr_swap);
        s_fsr_swap = nullptr;
        s_fsr_want = s_fsr_fg = false;
    }
    for (int i = 0; i < SC_BUFFERS; i++) release(s_back[i]);
    release(s_sc);
    release(s_heap_srv);
    release(s_heap_rtv);
    release(s_heap_dsv);
    release(s_cl);
    release(s_allocs[0]);
    release(s_allocs[1]);
    s_alloc = nullptr;
    release(s_fence);
    if (s_fence_ev) { CloseHandle(s_fence_ev); s_fence_ev = nullptr; }
    release(s_queue);
    release(s_info);
    release(s_dev);
    release(s_factory);
    s_ready = s_ctx_ok = 0;
    s_cl_open = false;
}

static int d3d_init_context(SDL_Window *win) {
    s_win = win;
#ifdef KONGO_UWP
    s_corewin = (IUnknown *)SDL_GetPointerProperty(SDL_GetWindowProperties(win), KONGO_PROP_WINDOW_COREWINDOW_POINTER,
                                                   nullptr);
    if (!s_corewin) return die("no CoreWindow for the SDL window", E_FAIL);
#else
    s_hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    if (!s_hwnd) return die("no HWND for the SDL window", E_FAIL);
#endif
    bool ok = init_device() && (fsr_load(), true) && create_root_signatures() && create_fixed_pipelines() && create_swapchain();
    // Scale-sized targets (VRAM colour, depth/stencil, scratch: ~0.5 GiB at 9x, ~1.5 GiB at 16x): a GPU without the
    // memory steps the scale down instead of losing the renderer.
    while (ok && !create_render_targets()) {
        free_tex(&s_vram_tex);
        free_tex(&s_raw);
        free_tex(&s_ds);
        free_tex(&s_scratch);
        free_tex(&s_up);
        if (s_scale <= 1) { ok = false; break; }
        dlog("scale %d: render targets do not fit, trying %d", s_scale, s_scale - 1);
        s_scale--;
    }
    if (!ok) {
        drain_debug_messages();
        d3d_shutdown();
        return 0;
    }
    s_ctx_ok = 1;
    dlog("device/swapchain/VRAM %dx%d (scale %d) + raw mirror/pipelines ready", VRAM_W * s_scale, VRAM_H * s_scale,
         s_scale);
    return 1;
}

// ---------------------------------------------------------------- HD texture replacements (T076)
// Native authority (as the GL renderer's s_hd_native_authority): the SW rasterizer keeps s_vram exact and the raw
// mirror is refreshed from it; the hr image is presentation only (HD pixels never become guest words).
static int s_hd_native;
struct HdEntry {
    ID3D12Resource *res;
    uint64_t key, gen, last_use;
    UINT64 bytes;
    uint32_t w, h;
};
static HdEntry s_hd[HD_CACHE_CAP];
static uint64_t s_hd_clock;
static UINT64 s_hd_bytes;
static int s_tb_hd = -1;   // HD cache entry of the open textured batch (-1 none)

static UINT64 hd_budget(void) {
    static UINT64 b = 0;
    if (!b) {
        const char *e = getenv("KONGO_D3D12_HD_BUDGET_MB");
        long mb = e ? atol(e) : 0;
        if (mb <= 0) mb = 2048;
        b = (UINT64)mb << 20;
    }
    return b;
}
static int hd_find(uint64_t key, uint64_t gen) {
    for (int i = 0; i < HD_CACHE_CAP; i++)
        if (s_hd[i].res && s_hd[i].key == key && s_hd[i].gen == gen) return i;
    return -1;
}
static void hd_free(int i) {
    release(s_hd[i].res);
    s_hd_bytes -= s_hd[i].bytes;
    memset(&s_hd[i], 0, sizeof s_hd[i]);
}
// Caller guarantees the GPU is idle (shutdown).
static void hd_free_all(void) {
    for (int i = 0; i < HD_CACHE_CAP; i++)
        if (s_hd[i].res) hd_free(i);
    s_hd_bytes = 0;
    s_tb_hd = -1;
}
// Pack (re)configuration: drop every replacement once recorded draws using them have run.
static void hd_clear_cache(void) {
    int any = 0;
    for (int i = 0; i < HD_CACHE_CAP && !any; i++) any = s_hd[i].res != nullptr;
    if (!any) return;
    if (s_ready) { flush_tex_batch(); gpu_sync(); }
    hd_free_all();
}
static int hd_cached(uint64_t key, uint64_t gen, uint32_t *w, uint32_t *h) {
    int i = hd_find(key, gen);
    if (i < 0) return 0;
    *w = s_hd[i].w;
    *h = s_hd[i].h;
    return 1;
}
// Make room for `bytes` more and return a free entry; evicting syncs the GPU once (recorded draws may use victims),
// so it frees down to 3/4 of the budget in one go.
static int hd_make_room(UINT64 bytes) {
    int free_slot = -1;
    for (int i = 0; i < HD_CACHE_CAP && free_slot < 0; i++)
        if (!s_hd[i].res) free_slot = i;
    if (free_slot >= 0 && s_hd_bytes + bytes <= hd_budget()) return free_slot;
    flush_tex_batch();
    gpu_sync();
    const UINT64 target = hd_budget() / 4 * 3;
    while (free_slot < 0 || s_hd_bytes + bytes > target) {
        int oldest = -1;
        for (int i = 0; i < HD_CACHE_CAP; i++)
            if (s_hd[i].res && (oldest < 0 || s_hd[i].last_use < s_hd[oldest].last_use)) oldest = i;
        if (oldest < 0) break;
        hd_free(oldest);
        gpu_hd_textures_note_gl_cache(1);
        if (free_slot < 0) free_slot = oldest;
    }
    return free_slot;
}
// The GPU copy of a replacement (cache entry index), uploading it with a full box-filtered mip chain on first use.
static int hd_texture(const GpuHdTextureImage *im) {
    int found = hd_find(im->cache_key, im->generation);
    if (found >= 0) {
        s_hd[found].last_use = ++s_hd_clock;
        return found;
    }
    const uint32_t w = im->width, h = im->height;
    if (!im->rgba || !w || !h || !im->source_width || !im->source_height || im->stride < (uint64_t)w * 4u ||
        w > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || h > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        return -1;
    UINT16 levels = 1;
    for (uint32_t m = w > h ? w : h; m > 1; m >>= 1) levels++;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = levels;
    rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    rd.SampleDesc.Count = 1;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[16];
    UINT rows[16];
    UINT64 row_bytes[16], total = 0;
    s_dev->GetCopyableFootprints(&rd, 0, levels, 0, fp, rows, row_bytes, &total);
    const UINT64 bytes = (UINT64)w * h * 4u * 4u / 3u;
    if (bytes > hd_budget() / 2) return -1;
    int slot = hd_make_room(bytes);
    if (slot < 0) return -1;
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    ID3D12Resource *res = nullptr;
    if (FAILED(s_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&res))))
        return -1;
    ID3D12Resource *buf = nullptr;
    UINT64 off = 0;
    uint8_t *map = ring_alloc(total, 512, &buf, &off);
    if (!map) { release(res); return -1; }
    // Level 0 from the image, each further level a 2x2 box of the previous one (edges clamp on odd sizes). The
    // chain is built in cached host memory: the upload heap is write-combined, and reading it back for the box
    // filter stalled the frame for hundreds of milliseconds on large replacements.
    static std::vector<uint8_t> s_mip_a, s_mip_b;
    const uint8_t *src = im->rgba;
    size_t src_pitch = (size_t)im->stride;
    for (UINT16 l = 0; l < levels; l++) {
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT &dp = fp[l];
        const uint32_t dw = dp.Footprint.Width, dh = dp.Footprint.Height;
        const uint8_t *lvl = src;
        size_t lvl_pitch = src_pitch;
        if (l > 0) {
            const uint32_t sw = fp[l - 1].Footprint.Width, sh = fp[l - 1].Footprint.Height;
            std::vector<uint8_t> &out = (l & 1) ? s_mip_a : s_mip_b;
            out.resize((size_t)dw * dh * 4);
            for (uint32_t y = 0; y < dh; y++) {
                const uint32_t y0 = 2 * y < sh ? 2 * y : sh - 1, y1 = 2 * y + 1 < sh ? 2 * y + 1 : sh - 1;
                const uint8_t *r0 = src + (size_t)y0 * src_pitch, *r1 = src + (size_t)y1 * src_pitch;
                uint8_t *d = out.data() + (size_t)y * dw * 4;
                for (uint32_t x = 0; x < dw; x++) {
                    const uint32_t x0 = 2 * x < sw ? 2 * x : sw - 1, x1 = 2 * x + 1 < sw ? 2 * x + 1 : sw - 1;
                    for (int c = 0; c < 4; c++)
                        d[x * 4 + c] =
                            (uint8_t)((r0[x0 * 4 + c] + r0[x1 * 4 + c] + r1[x0 * 4 + c] + r1[x1 * 4 + c] + 2) >> 2);
                }
            }
            lvl = out.data();
            lvl_pitch = (size_t)dw * 4;
        }
        for (uint32_t y = 0; y < dh; y++)
            memcpy(map + dp.Offset + (UINT64)y * dp.Footprint.RowPitch, lvl + y * lvl_pitch, (size_t)dw * 4);
        src = lvl;
        src_pitch = lvl_pitch;
    }
    ID3D12GraphicsCommandList *cl = cmd();
    for (UINT16 l = 0; l < levels; l++) {
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = res;
        dst.SubresourceIndex = l;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.pResource = buf;
        src.PlacedFootprint = fp[l];
        src.PlacedFootprint.Offset += off;
        cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = ST_SRV;
    cl->ResourceBarrier(1, &b);
    D3D12_SHADER_RESOURCE_VIEW_DESC v = {};
    v.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    v.Texture2D.MipLevels = levels;
    s_dev->CreateShaderResourceView(res, &v, cpu_srv(SLOT_HD0 + slot));
    HdEntry &e = s_hd[slot];
    e.res = res;
    e.key = im->cache_key;
    e.gen = im->generation;
    e.last_use = ++s_hd_clock;
    e.bytes = bytes;
    e.w = w;
    e.h = h;
    s_hd_bytes += bytes;
    gpu_hd_textures_note_gl_cache(0);
    return slot;
}
// Pack session on/off (also before the device exists). On: the CPU VRAM takes over from the GPU image (one readback).
// Off: the native VRAM replaces the HD presentation image before the GPU is authoritative again.
static void hd_set_mode(int on) {
    on = on ? 1 : 0;
    if (on == s_hd_native) return;
    if (s_ready) {
        flush_cpu_upload();
        flush_tex_batch();
        flush_geometry();
        if (on) ensure_cpu();
        s_hd_native = on;
        if (!on) {
            s_up_nrects = 0;
            up_add_transfer(0, 0, VRAM_W, VRAM_H);
            flush_cpu_upload();
        }
        rect_clear(&s_pack_dirty);
    }
    s_hd_native = on;
    s_gpu_dirty = 0;
    dlog("HD textures: native authority %s", on ? "on" : "off");
}
static const GpuHdTextureBackendHooks k_hd_hooks = {hd_set_mode, hd_clear_cache, hd_cached};

// ---------------------------------------------------------------- pass helpers
static void set_viewport(ID3D12GraphicsCommandList *cl, float w, float h) {
    D3D12_VIEWPORT vp = {0.f, 0.f, w, h, 0.f, 1.f};
    cl->RSSetViewports(1, &vp);
}
static void set_scissor(ID3D12GraphicsCommandList *cl, int x, int y, int w, int h) {
    D3D12_RECT r = {x, y, x + w, y + h};
    cl->RSSetScissorRects(1, &r);
}
// Native-px scissor (clamped to VRAM) at the internal scale.
static void set_scissor_px(ID3D12GraphicsCommandList *cl, int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VRAM_W) w = VRAM_W - x;
    if (y + h > VRAM_H) h = VRAM_H - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    set_scissor(cl, x * s_scale, y * s_scale, w * s_scale, h * s_scale);
}
// The draw-area scissor.
static void set_vp_scissor(ID3D12GraphicsCommandList *cl) {
    const int S = s_scale;
    set_viewport(cl, (float)(VRAM_W * S), (float)(VRAM_H * S));
    int x1 = s_da_x1 < 0 ? 0 : s_da_x1, y1 = s_da_y1 < 0 ? 0 : s_da_y1;
    int x2 = s_da_x2 >= VRAM_W ? VRAM_W - 1 : s_da_x2;
    int y2 = s_da_y2 >= VRAM_H ? VRAM_H - 1 : s_da_y2;
    int w = x2 - x1 + 1, h = y2 - y1 + 1;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    set_scissor(cl, x1 * S, y1 * S, w * S, h * S);
}

// Bind the main VRAM render target + stencil (the Vulkan begin_geo_pass).
static ID3D12GraphicsCommandList *begin_geo_pass(void) {
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_vram_tex, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = cpu_rtv(RTV_VRAM), dsv = cpu_dsv(DSV_MAIN);
    cl->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    cl->SetGraphicsRootSignature(s_rs_gfx);
    cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    return cl;
}

// check==0 -> SET (always + replace, ref = write_val); check!=0 -> test stored==0 and write 1 via INVERT
// (write_val!=0) or leave it (write_val==0), ref = 0.
static void bind_masked(ID3D12GraphicsCommandList *cl, int prog, int blend, int check, int write_val, int cmask = 0) {
    int stencil = !check ? 0 : (write_val ? 2 : 1);
    ID3D12PipelineState *p = get_pipeline(prog, blend, stencil, cmask);
    if (p) cl->SetPipelineState(p);
    cl->OMSetStencilRef(check ? 0u : (UINT)write_val);
    if (blend == 1 || blend == 4) {
        const float f = blend == 1 ? 0.5f : 0.25f;
        const float bf[4] = {f, f, f, f};
        cl->OMSetBlendFactor(bf);
    }
}

// hr -> raw mirror: pack the dirty rect.
static void pack_flush(void) {
    if (!s_ready || !s_pack_dirty.set) return;
    int x = s_pack_dirty.x0, y = s_pack_dirty.y0;
    int w = s_pack_dirty.x1 - s_pack_dirty.x0 + 1;
    int h = s_pack_dirty.y1 - s_pack_dirty.y0 + 1;
    s_wm_packs++;
    s_wm_pack_px += (long long)w * h;
    rect_clear(&s_pack_dirty);
    if (s_hd_native && s_vram) {
        // Native authority (T076): the raw mirror takes the SW rasterizer's exact words; the hr image holds HD pixels.
        // Recorded in order, so draws already recorded keep sampling the previous raw version.
        const UINT pitch = (UINT)(((UINT64)w * 2 + 255) & ~255ull);
        ID3D12Resource *buf = nullptr;
        UINT64 off = 0;
        uint8_t *map = ring_alloc((UINT64)pitch * h, 512, &buf, &off);
        if (!map) return;
        for (int row = 0; row < h; row++)
            memcpy(map + (size_t)row * pitch, s_vram + (size_t)(y + row) * VRAM_W + x, (size_t)w * 2);
        ID3D12GraphicsCommandList *cl = cmd();
        to(cl, &s_raw, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        D3D12_BOX box = {0, 0, 0, (UINT)w, (UINT)h, 1};
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = s_raw.res;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.pResource = buf;
        src.PlacedFootprint.Offset = off;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R16_UINT, (UINT)w, (UINT)h, 1, pitch};
        cl->CopyTextureRegion(&dst, (UINT)x, (UINT)y, 0, &src, &box);
        to(cl, &s_raw, ST_SRV);
        return;
    }
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_vram_tex, ST_SRV);
    to(cl, &s_raw, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    cl->SetComputeRootSignature(s_rs_cs);
    cl->SetPipelineState(s_pso_pack);
    PackPush pp = {s_scale, x, y};
    cl->SetComputeRoot32BitConstants(0, 3, &pp, 0);
    cl->SetComputeRootDescriptorTable(1, gpu_srv(SLOT_VRAM_SRV));
    cl->Dispatch((UINT)((w + 7) / 8), (UINT)((h + 7) / 8), 1);
    to(cl, &s_raw, ST_SRV);
}

static void flush_pack_if_sampling(int tpx, int tpy, int depth, int clx, int cly) {
    if (!s_pack_dirty.set) return;
    int page_w = depth == 0 ? 64 : depth == 1 ? 128 : 256;
    if (rect_intersects(&s_pack_dirty, tpx, tpy, tpx + page_w - 1, tpy + 255)) {
        flush_tex_batch();
        pack_flush();
        return;
    }
    if (depth <= 1) {
        int n = depth == 0 ? 16 : 256;
        if (rect_intersects(&s_pack_dirty, clx, cly, clx + n - 1, cly)) {
            flush_tex_batch();
            pack_flush();
        }
    }
}

// Blit a native [x,y,w,h] rect from src into the hr image (two STP passes, bit15 -> stencil mirror). plain=1 (CPU
// upload: SET stencil, src already final) or plain=0 (VRAM copy: honour mask set/check). src_div: 1 hr-res src, S
// native. Marks the dest pack-dirty when mark_pack.
static void blit_draw(ID3D12GraphicsCommandList *cl, int x, int y, int w, int h, int src_div, int sox, int soy,
                      int plain) {
    set_scissor_px(cl, x, y, w, h);
    BlitPush bp = {};
    bp.shift = px_shift();
    bp.maskset = plain ? 0 : s_mask_set;
    bp.src_div = src_div;
    bp.src_off[0] = sox;
    bp.src_off[1] = soy;
    bp.rect[0] = x; bp.rect[1] = y; bp.rect[2] = x + w; bp.rect[3] = y + h;
    int chk = plain ? 0 : s_mask_check;
    bind_masked(cl, 2, 0, chk, plain ? 0 : s_mask_set);
    bp.stp_pass = 1;
    cl->SetGraphicsRoot32BitConstants(0, 12, &bp, 0);
    cl->DrawInstanced(6, 1, 0, 0);
    bind_masked(cl, 2, 0, chk, 1);
    bp.stp_pass = 2;
    cl->SetGraphicsRoot32BitConstants(0, 12, &bp, 0);
    cl->DrawInstanced(6, 1, 0, 0);
}

// CPU -> GPU: flush the accumulated CPU-side VRAM writes as ONE upload (raw mirror gets the exact 1555 words, the
// native RGBA8 upload image feeds scissored blits into the hr image so the stencil mirror stays exact).
static void flush_cpu_upload(void) {
    if (s_up_nrects == 0 || !s_ready || !s_vram) return;
    DirtyRect rects[UP_RECTS_MAX];
    int nrects = s_up_nrects;
    memcpy(rects, s_up_rects, (size_t)nrects * sizeof(DirtyRect));
    s_up_nrects = 0;
    flush_tex_batch();
    flush_geometry();

    UINT64 raw_bytes = 0, rgba_bytes = 0;
    for (int i = 0; i < nrects; i++) {
        UINT64 w = (UINT64)(rects[i].x1 - rects[i].x0 + 1), h = (UINT64)(rects[i].y1 - rects[i].y0 + 1);
        raw_bytes += ((w * 2 + 255) & ~255ull) * h + 512;
        s_wm_ups++;
        s_wm_up_px += (long long)(w * h);
        rgba_bytes += ((w * 4 + 255) & ~255ull) * h + 512;
    }
    ID3D12Resource *rbuf = nullptr, *ubuf = nullptr;
    UINT64 roff = 0, uoff = 0;
    uint8_t *rmap = ring_alloc(raw_bytes, 512, &rbuf, &roff);
    uint8_t *umap = rmap ? ring_alloc(rgba_bytes, 512, &ubuf, &uoff) : nullptr;
    if (!rmap || !umap) return;

    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_raw, D3D12_RESOURCE_STATE_COPY_DEST);
    to(cl, &s_up, D3D12_RESOURCE_STATE_COPY_DEST);
    UINT64 ro = 0, uo = 0;
    for (int i = 0; i < nrects; i++) {
        int x = rects[i].x0, y = rects[i].y0;
        int w = rects[i].x1 - rects[i].x0 + 1, h = rects[i].y1 - rects[i].y0 + 1;
        UINT rpitch = (UINT)(((UINT64)w * 2 + 255) & ~255ull), upitch = (UINT)(((UINT64)w * 4 + 255) & ~255ull);
        for (int row = 0; row < h; row++) {
            const uint16_t *src = s_vram + (size_t)(y + row) * VRAM_W + x;
            memcpy(rmap + ro + (size_t)row * rpitch, src, (size_t)w * 2);
            uint8_t *m = umap + uo + (size_t)row * upitch;
            for (int col = 0; col < w; col++) rgb555_to_rgba8(src[col], m + (size_t)col * 4);
        }
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        D3D12_BOX box = {0, 0, 0, (UINT)w, (UINT)h, 1};
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.pResource = s_raw.res;
        src.pResource = rbuf;
        src.PlacedFootprint.Offset = roff + ro;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R16_UINT, (UINT)w, (UINT)h, 1, rpitch};
        cl->CopyTextureRegion(&dst, (UINT)x, (UINT)y, 0, &src, &box);
        dst.pResource = s_up.res;
        src.pResource = ubuf;
        src.PlacedFootprint.Offset = uoff + uo;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)w, (UINT)h, 1, upitch};
        cl->CopyTextureRegion(&dst, (UINT)x, (UINT)y, 0, &src, &box);
        ro += (((UINT64)rpitch * h) + 511) & ~511ull;
        uo += (((UINT64)upitch * h) + 511) & ~511ull;
    }
    to(cl, &s_raw, ST_SRV);
    to(cl, &s_up, ST_SRV);
    cl = begin_geo_pass();
    set_viewport(cl, (float)(VRAM_W * s_scale), (float)(VRAM_H * s_scale));
    cl->SetGraphicsRootDescriptorTable(1, gpu_srv(SLOT_UP_SRV));
    for (int i = 0; i < nrects; i++) {
        int x = rects[i].x0, y = rects[i].y0;
        blit_draw(cl, x, y, rects[i].x1 - x + 1, rects[i].y1 - y + 1, s_scale, 0, 0, 1);
    }
    s_gpu_dirty = 1;
}

// GPU -> CPU mirror: drain batches, pack all of hr, copy the raw mirror down.
static void ensure_cpu(void) {
    if (!s_ready || !s_gpu_dirty || !s_vram) return;
    if (s_hd_native || s_depth24_skip_up || psx_netplay_active()) {   // CPU VRAM is the authority (T076: HD pack)
        s_gpu_dirty = 0;   // RGB888 uploads are deliberately absent from the 1555 GPU mirror
        return;
    }
    flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    rect_add(&s_pack_dirty, 0, 0, VRAM_W - 1, VRAM_H - 1);
    pack_flush();
    if (!s_rb) s_rb = make_buffer((UINT64)VRAM_W * VRAM_H * 2, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!s_rb) return;
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_raw, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.pResource = s_rb;
    dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R16_UINT, VRAM_W, VRAM_H, 1, VRAM_W * 2};
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = s_raw.res;
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    to(cl, &s_raw, ST_SRV);
    s_wm_readbacks++;
    gpu_sync();
    void *p = nullptr;
    D3D12_RANGE rr = {0, (SIZE_T)VRAM_W * VRAM_H * 2};
    if (SUCCEEDED(s_rb->Map(0, &rr, &p))) {
        memcpy(s_vram, p, (size_t)VRAM_W * VRAM_H * 2);
        D3D12_RANGE none = {0, 0};
        s_rb->Unmap(0, &none);
    }
    s_gpu_dirty = 0;
}

// ---------------------------------------------------------------- native-wide surfaces
static int wide_dx(void) { return s_wide_offset + view_shift - s_wide_cur_base; }

static void wide_free_all(void) {
    int any = 0;
    for (int i = 0; i < WIDE_MAX_SURF; i++) any |= s_wide[i].res != nullptr;
    if (any && s_dev) gpu_sync();
    for (int i = 0; i < WIDE_MAX_SURF; i++) {
        free_tex(&s_wide[i]);
        free_tex(&s_wide_ds[i]);
        s_wide_base[i] = -1;
    }
    s_wide_cur = -1;
}

static int wide_surf_for(int base_x) {
    if (s_wide_w <= 0 || !s_ready) return -1;
    for (int i = 0; i < WIDE_MAX_SURF; i++)
        if (s_wide[i].res && s_wide_base[i] == base_x) return i;
    for (int i = 0; i < WIDE_MAX_SURF; i++) {
        if (s_wide[i].res) continue;
        const int S = s_scale, w = s_wide_w * S, h = VRAM_H * S;
        if (!make_color_target(&s_wide[i], w, h, RTV_WIDE0 + i) || !make_depth_target(&s_wide_ds[i], w, h, DSV_WIDE0 + i))
            return -1;
        make_srv(&s_wide[i], DXGI_FORMAT_R8G8B8A8_UNORM, SLOT_WIDE_SRV0 + i);
        ID3D12GraphicsCommandList *cl = cmd();
        const float black[4] = {0, 0, 0, 0};
        cl->ClearRenderTargetView(cpu_rtv(RTV_WIDE0 + i), black, 0, nullptr);
        cl->ClearDepthStencilView(cpu_dsv(DSV_WIDE0 + i), D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0,
                                  0, nullptr);
        s_wide_base[i] = base_x;
        return i;
    }
    return -1;
}

// Mirror pass on the active wide surface: full wide width X (minus view padding), the draw-area Y band.
static void wide_pass_begin(ID3D12GraphicsCommandList *cl) {
    const int i = s_wide_cur, S = s_scale;
    to(cl, &s_wide[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = cpu_rtv(RTV_WIDE0 + i), dsv = cpu_dsv(DSV_WIDE0 + i);
    cl->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    set_viewport(cl, (float)(s_wide_w * S), (float)(VRAM_H * S));
    int y1 = s_da_y1 < 0 ? 0 : s_da_y1;
    int y2 = s_da_y2 >= VRAM_H ? VRAM_H - 1 : s_da_y2;
    int hh = y2 - y1 + 1;
    if (hh < 0) hh = 0;
    set_scissor(cl, view_pad_left * S, y1 * S, (s_wide_w - view_pad_left - view_pad_right) * S, hh * S);
}

// ---------------------------------------------------------------- geometry batches
static void flush_geometry(void) {
    if (s_vcount == 0 || !s_ready) return;
    uint32_t base = s_vbase, n = s_vcount;
    s_wm_geo++;
    s_wm_geo_v += n;
    s_vbase += n;
    s_vcount = 0;
    int semi = s_geo_semi, blend = (semi < 0) ? 0 : (semi + 1);
    ID3D12GraphicsCommandList *cl = begin_geo_pass();
    set_vp_scissor(cl);
    bind_masked(cl, 0, blend, s_geo_check, s_geo_mask);
    GeoPush gp = {px_shift(), 0.0f, 512.0f};
    cl->SetGraphicsRoot32BitConstants(0, 3, &gp, 0);
    D3D12_VERTEX_BUFFER_VIEW vb = {s_vbuf->GetGPUVirtualAddress(), (UINT)(VBUF_VERTS * sizeof(Vert)), sizeof(Vert)};
    cl->IASetVertexBuffers(0, 1, &vb);
    cl->DrawInstanced(n, 1, base, 0);
    if (s_wide_cur >= 0 && !s_geo_mirror_suppress) {
        wide_pass_begin(cl);
        bind_masked(cl, 0, blend, s_geo_check, s_geo_mask);
        GeoPush wgp = {px_shift(), (float)wide_dx(), (float)s_wide_w / 2.0f};
        cl->SetGraphicsRoot32BitConstants(0, 3, &wgp, 0);
        cl->DrawInstanced(n, 1, base, 0);
    }
    s_geo_mirror_suppress = 0;
    if (s_geo_bbox.set) {
        int x0 = s_geo_bbox.x0 < s_da_x1 ? s_da_x1 : s_geo_bbox.x0;
        int y0 = s_geo_bbox.y0 < s_da_y1 ? s_da_y1 : s_geo_bbox.y0;
        int x1 = s_geo_bbox.x1 > s_da_x2 ? s_da_x2 : s_geo_bbox.x1;
        int y1 = s_geo_bbox.y1 > s_da_y2 ? s_da_y2 : s_geo_bbox.y1;
        rect_add(&s_pack_dirty, x0, y0, x1, y1);
        rect_clear(&s_geo_bbox);
    }
    s_gpu_dirty = 1;
}

static inline void col555(uint16_t c, float out[3]) {
    out[0] = ((c) & 0x1F) / 31.0f;
    out[1] = ((c >> 5) & 0x1F) / 31.0f;
    out[2] = ((c >> 10) & 0x1F) / 31.0f;
}
static inline void col888(uint32_t c, float out[3]) {
    out[0] = (c & 0xFF) / 255.0f;
    out[1] = ((c >> 8) & 0xFF) / 255.0f;
    out[2] = ((c >> 16) & 0xFF) / 255.0f;
}
// PS1 dithering (as the GL renderer, [video] dithering 1): while GP0(E1h) bit 9 is set the 4x4 matrix is added on the
// native VRAM grid to Gouraud polygons/lines and to texture-modulated polygons, never to flat or raw-textured prims or
// rectangles. Eligibility rides in each vertex (geometry: +2 on the mask alpha, textured: +2 on the raw flag).
static int s_dither_bit = 0;    // last GP0(E1h) bit 9
static int s_prim_dither = 0;   // the geometry prim being queued is eligible
static int s_prim_rect = 0;     // the textured prim being queued is a rectangle
// [video] dithering 0 (off) is honoured through the setting the GL renderer stores even when it is not active; 2 (per
// internal pixel) draws the native-grid pattern here.
static void b_set_dither(int on) { s_dither_bit = (on && gl_renderer_dithering() != 0) ? 1 : 0; }
static inline void push_vert(float x, float y, const float rgb[3]) {
    Vert *v = &s_vmap[s_vbase + s_vcount++];
    v->x = x; v->y = y; v->r = rgb[0]; v->g = rgb[1]; v->b = rgb[2];
    v->a = (float)s_geo_mask + (s_prim_dither ? 2.0f : 0.0f);
    rect_add(&s_geo_bbox, (int)floorf(x), (int)floorf(y), (int)ceilf(x), (int)ceilf(y));
}
static void ensure_room(uint32_t need) {
    if (s_vbase + s_vcount + need > s_vlim) {
        flush_geometry();
        if (s_vbase + need > s_vlim) gpu_sync();
    }
}
static void geo_prim_begin(void) {
    flush_cpu_upload();
    flush_tex_batch();
    int semi = s_semi_en ? s_semi_mode : -1;
    if (s_vcount > 0 && (semi != s_geo_semi || s_mask_set != s_geo_mask || s_mask_check != s_geo_check))
        flush_geometry();
    if (s_vcount == 0) { s_geo_semi = semi; s_geo_mask = s_mask_set; s_geo_check = s_mask_check; }
}
static void tri3(float ax, float ay, const float ca[3], float bx, float by, const float cb[3], float cx, float cy,
                 const float cc[3]) {
    if (!s_ready) return;
    ensure_room(3);
    push_vert(ax, ay, ca);
    push_vert(bx, by, cb);
    push_vert(cx, cy, cc);
}
static void quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, const float c[3]) {
    tri3(x0, y0, c, x1, y1, c, x2, y2, c);
    tri3(x0, y0, c, x2, y2, c, x3, y3, c);
}

// ---------------------------------------------------------------- backend vtable: state
static void b_init(uint16_t *vram) { s_vram = vram; sw_renderer_init(vram); }
static void b_set_scale(int scale) {
    if (s_ready) return;   // the render targets are sized once, at context creation
    if (scale >= 1 && scale <= MAX_SCALE) s_scale = scale;
}
static int b_scale(void) { return s_scale; }
static void b_set_texture_filter(int b) { s_texfilter = b ? 1 : 0; }
static int b_texture_filter(void) { return s_texfilter; }
static void b_set_draw_area(int x1, int y1, int x2, int y2) {
    if (x1 != s_da_x1 || y1 != s_da_y1 || x2 != s_da_x2 || y2 != s_da_y2) {
        flush_tex_batch();
        flush_geometry();
    }
    s_da_x1 = x1; s_da_y1 = y1; s_da_x2 = x2; s_da_y2 = y2;
    sw_set_draw_area(x1, y1, x2, y2);
}
static void b_get_draw_area(int *x1, int *y1, int *x2, int *y2) {
    if (x1) *x1 = s_da_x1;
    if (y1) *y1 = s_da_y1;
    if (x2) *x2 = s_da_x2;
    if (y2) *y2 = s_da_y2;
}
static void b_set_draw_offset(int x, int y) { s_off_x = x; s_off_y = y; sw_set_draw_offset(x, y); }
static void b_set_semi_transparency(int e, int m) {
    s_semi_en = e ? 1 : 0;
    s_semi_mode = m & 3;
    sw_set_semi_transparency(e, m);
}
static void b_set_mask_bits(int s, int c) { s_mask_set = s ? 1 : 0; s_mask_check = c ? 1 : 0; sw_set_mask_bits(s, c); }
static void b_set_texture_window(uint32_t raw) {
    sw_set_texture_window(raw);
    s_tw_mask_x = (int)(raw & 0x1F);
    s_tw_mask_y = (int)((raw >> 5) & 0x1F);
    s_tw_off_x = (int)((raw >> 10) & 0x1F);
    s_tw_off_y = (int)((raw >> 15) & 0x1F);
}
static void b_set_color_modulation(int r, int g, int b, int raw) {
    sw_set_color_modulation(r, g, b, raw);
    s_mod_r = r; s_mod_g = g; s_mod_b = b; s_mod_raw = raw ? 1 : 0;
}
static void b_set_precise_triangle(int enabled, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2,
                                   int32_t y2) {
    s_pc_valid = enabled ? 1 : 0;
    if (s_pc_valid) {
        s_pc_x[0] = (float)x0 / 65536.0f; s_pc_y[0] = (float)y0 / 65536.0f;
        s_pc_x[1] = (float)x1 / 65536.0f; s_pc_y[1] = (float)y1 / 65536.0f;
        s_pc_x[2] = (float)x2 / 65536.0f; s_pc_y[2] = (float)y2 / 65536.0f;
    }
}
static void b_set_perspective_triangle(int enabled, float q0, float q1, float q2) {
    s_pq_valid = (enabled && q0 > 0.0f && q1 > 0.0f && q2 > 0.0f) ? 1 : 0;
    s_pq[0] = q0; s_pq[1] = q1; s_pq[2] = q2;
    sw_set_perspective_triangle(enabled, q0, q1, q2);
}
static inline void precise_consumed(void) { s_pc_valid = 0; s_pq_valid = 0; }
#define PCX(i, v) (s_pc_valid ? s_pc_x[i] : (float)(v))
#define PCY(i, v) (s_pc_valid ? s_pc_y[i] : (float)(v))

// ---------------------------------------------------------------- depth24 (24-bit FMV) policy, as in Vulkan
static int depth24_is_fb_transfer(int x, int y, int w, int h) {
    if (!gpu_display_is_depth24() || w <= 0 || h <= 0) return 0;
    GpuDisplayInfo di;
    gpu_get_display_info(&di);
    int fb_w = (int)((di.width * 3u + 1u) / 2u);
    int fb_h = (int)di.height;
    if (fb_w < 8) fb_w = 8;
    if (fb_h < 1) fb_h = 1;
    if (w <= 256 && h <= 256) return 0;
    {
        int dx = (int)(di.display_x & 1023u);
        int dy = (int)(di.display_y & 511u);
        int x0 = x & (VRAM_W - 1), y0 = y & (VRAM_H - 1);
        if (x0 + w <= dx || x0 >= dx + fb_w || y0 + h <= dy || y0 >= dy + fb_h) return 0;
    }
    if (h >= fb_h - 8 && h <= fb_h + 16 && w >= (fb_w * 3) / 4) return 1;
    if ((int64_t)w * (int64_t)h >= ((int64_t)fb_w * fb_h) / 2) return 1;
    return 0;
}
static void depth24_mark_scanout_band(void) {
    GpuDisplayInfo di;
    if (!gpu_display_is_depth24()) return;
    gpu_get_display_info(&di);
    int fb_w = (int)((di.width * 3u + 1u) / 2u);
    int fb_h = (int)di.height;
    if (fb_w < 8) fb_w = 8;
    if (fb_h < 1) fb_h = 1;
    int x0 = (int)(di.display_x & 1023u), y0 = (int)(di.display_y & 511u);
    int x1 = x0 + fb_w - 1, y1 = y0 + fb_h - 1;
    if (x1 > VRAM_W - 1) x1 = VRAM_W - 1;
    if (y1 > VRAM_H - 1) y1 = VRAM_H - 1;
    rect_add(&s_d24_skip_fb, x0, y0, x1, y1);
}
static void depth24_upload_policy(void) {
    if (!s_ctx_ok) return;
    int d24 = gpu_display_is_depth24();
    if (d24 && !s_depth24_skip_up) {
        flush_cpu_upload();
        flush_tex_batch();
        flush_geometry();
        ensure_cpu();
        s_up_nrects = 0;
        rect_clear(&s_d24_skip_fb);
    } else if (!d24 && s_depth24_skip_up) {
        s_depth24_skip_up = 0;
        rect_clear(&s_d24_skip_fb);
        flush_cpu_upload();
        gpu_depth24_upload_span_reset();
    }
    s_depth24_skip_up = d24;
}
static int depth24_cpu_draw_begin(void) {
    depth24_upload_policy();
    if (!s_depth24_skip_up && !s_hd_native) return -1;
    flush_cpu_upload();
    int previous = sw_faithful_authority();
    sw_set_faithful_authority(1);
    return previous;
}
static void depth24_cpu_draw_end(int previous) { sw_set_faithful_authority(previous); }
// Textured prims under native authority (T076) rasterize on the CPU AFTER the GPU path recorded them: that path may
// refresh the raw mirror from s_vram first, which must not already hold this prim's own pixels (GL does the same).
static int tex_cpu_draw_before(void) {
    if (s_hd_native) { depth24_upload_policy(); return -1; }
    return depth24_cpu_draw_begin();
}
static int tex_cpu_draw_after(void) {
    if (!s_hd_native) return -1;
    int previous = sw_faithful_authority();
    sw_set_faithful_authority(1);
    return previous;
}

// ---------------------------------------------------------------- backend vtable: VRAM transfers
static void b_fill_rect(int x, int y, int w, int h, uint16_t color) {
    s_wm_fills++;
    s_wm_fill_px += (long long)w * h;
    depth24_upload_policy();
    sw_fill_rect(x, y, w, h, color);
    if (!s_ctx_ok) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > VRAM_W) w = VRAM_W - x;
    if (y + h > VRAM_H) h = VRAM_H - y;
    if (w <= 0 || h <= 0) return;
    up_add(x, y, x + w - 1, y + h - 1);
}
static void b_vram_transfer_in(int x, int y, int w, int h, const uint16_t *data) {
    depth24_upload_policy();
    sw_vram_transfer_in(x, y, w, h, data);
    if (!s_ctx_ok) return;
    if (s_depth24_skip_up && depth24_is_fb_transfer(x, y, w, h)) {
        if (w >= VRAM_W && h >= VRAM_H) {
            up_add_transfer(x, y, w, h);
            rect_clear(&s_d24_skip_fb);
            depth24_mark_scanout_band();
            return;
        }
        depth24_mark_scanout_band();
        return;
    }
    up_add_transfer(x, y, w, h);
}
static void d3d_restage_vram_after_savestate(void) {
    if (!s_ctx_ok || !s_vram) return;
    s_up_nrects = 0;
    rect_clear(&s_d24_skip_fb);
    s_depth24_skip_up = 0;
    up_add_transfer(0, 0, VRAM_W, VRAM_H);
    flush_cpu_upload();
    if (s_hd_native) { s_gpu_dirty = 0; rect_clear(&s_pack_dirty); }
    if (gpu_display_is_depth24()) {
        s_depth24_skip_up = 1;
        depth24_mark_scanout_band();
    }
}
static void b_vram_transfer_out(int x, int y, int w, int h, uint16_t *data) {
    depth24_upload_policy();
    ensure_cpu();
    for (int row = 0; row < h; row++)
        for (int col = 0; col < w; col++)
            data[row * w + col] = s_vram ? s_vram[(y + row) * VRAM_W + (x + col)] : 0;
}
static void b_vram_write(int x, int y, uint16_t pixel) {
    depth24_upload_policy();
    sw_vram_write(x, y, pixel);
    if (!s_ctx_ok) return;
    up_add(x & (VRAM_W - 1), y & (VRAM_H - 1), x & (VRAM_W - 1), y & (VRAM_H - 1));
}
static uint16_t b_vram_read(int x, int y) {
    depth24_upload_policy();
    ensure_cpu();
    return s_vram ? s_vram[y * VRAM_W + x] : 0;
}
static int b_render_display(uint32_t *o, int p, int dx, int dy, int dw, int dh) {
    depth24_upload_policy();
    ensure_cpu();
    return sw_render_display(o, p, dx, dy, dw, dh);
}
static int b_render_display_hires(uint32_t *o, int p, int dx, int dy, int dw, int dh) {
    depth24_upload_policy();
    ensure_cpu();
    return sw_render_display_hires(o, p, dx, dy, dw, dh);
}

// ---------------------------------------------------------------- backend vtable: untextured primitives
static void b_draw_flat_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    int np = depth24_cpu_draw_begin();
    if (np >= 0) { sw_draw_flat_triangle(x0, y0, x1, y1, x2, y2, c); depth24_cpu_draw_end(np); }
    geo_prim_begin();
    float col[3];
    col555(c, col);
    tri3(PCX(0, x0), PCY(0, y0), col, PCX(1, x1), PCY(1, y1), col, PCX(2, x2), PCY(2, y2), col);
    precise_consumed();
}
static void b_draw_gouraud_triangle(int x0, int y0, uint16_t c0, int x1, int y1, uint16_t c1, int x2, int y2,
                                    uint16_t c2) {
    int np = depth24_cpu_draw_begin();
    if (np >= 0) { sw_draw_gouraud_triangle(x0, y0, c0, x1, y1, c1, x2, y2, c2); depth24_cpu_draw_end(np); }
    geo_prim_begin();
    float a[3], b[3], cc[3];
    col555(c0, a);
    col555(c1, b);
    col555(c2, cc);
    s_prim_dither = s_dither_bit;
    tri3(PCX(0, x0), PCY(0, y0), a, PCX(1, x1), PCY(1, y1), b, PCX(2, x2), PCY(2, y2), cc);
    s_prim_dither = 0;
    precise_consumed();
}
// Full-wide-width overlay rect (pause dim / fades) drawn straight into the active wide surface.
static void wide_overlay_rect(int y, int h, uint16_t c, int semi) {
    if (s_wide_cur < 0 || !s_ready) return;
    ensure_room(6);
    float col[3];
    col555(c, col);
    uint32_t base = s_vbase + s_vcount;
    float x0 = 0.0f, x1 = (float)s_wide_w, fy0 = (float)y, fy1 = (float)(y + h);
    push_vert(x0, fy0, col); push_vert(x1, fy0, col); push_vert(x1, fy1, col);
    push_vert(x0, fy0, col); push_vert(x1, fy1, col); push_vert(x0, fy1, col);
    s_vbase += s_vcount;
    s_vcount = 0;
    rect_clear(&s_geo_bbox);
    int blend = (semi < 0) ? 0 : (semi + 1);
    ID3D12GraphicsCommandList *cl = cmd();
    cl->SetGraphicsRootSignature(s_rs_gfx);
    cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    wide_pass_begin(cl);
    bind_masked(cl, 0, blend, s_mask_check, s_mask_set);
    GeoPush gp = {px_shift(), 0.0f, (float)s_wide_w / 2.0f};
    cl->SetGraphicsRoot32BitConstants(0, 3, &gp, 0);
    D3D12_VERTEX_BUFFER_VIEW vb = {s_vbuf->GetGPUVirtualAddress(), (UINT)(VBUF_VERTS * sizeof(Vert)), sizeof(Vert)};
    cl->IASetVertexBuffers(0, 1, &vb);
    cl->DrawInstanced(6, 1, base, 0);
}
static void b_draw_flat_rect(int x, int y, int w, int h, uint16_t c) {
    int np = depth24_cpu_draw_begin();
    if (np >= 0) { sw_draw_flat_rect(x, y, w, h, c); depth24_cpu_draw_end(np); }
    int overlay = 0;
    if (s_wide_cur >= 0) {
        int native_w = s_wide_w - 2 * s_wide_offset;
        int lx = x - s_wide_cur_base, rx = x + w - s_wide_cur_base;
        overlay = (native_w > 0 && lx <= 0 && rx >= native_w);
    }
    if (overlay) { flush_tex_batch(); flush_geometry(); }
    geo_prim_begin();
    float col[3];
    col555(c, col);
    if (overlay) s_geo_mirror_suppress = 1;
    quad((float)x, (float)y, (float)(x + w), (float)y, (float)(x + w), (float)(y + h), (float)x, (float)(y + h), col);
    if (overlay) {
        int semi = s_semi_en ? s_semi_mode : -1;
        flush_geometry();
        wide_overlay_rect(y, h, c, semi);
    }
}
static void line_quad(int x0, int y0, int x1, int y1, const float ca[3], const float cb[3]) {
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len = dx * dx + dy * dy;
    float nx = 0.5f, ny = 0.5f;
    if (len > 0.0001f) { float il = 0.5f / (float)sqrt(len); nx = -dy * il; ny = dx * il; }
    ensure_room(6);
    float ax0 = x0 + nx, ay0 = y0 + ny, bx0 = x0 - nx, by0 = y0 - ny;
    float ax1 = x1 + nx, ay1 = y1 + ny, bx1 = x1 - nx, by1 = y1 - ny;
    tri3(ax0, ay0, ca, ax1, ay1, cb, bx1, by1, cb);
    tri3(ax0, ay0, ca, bx1, by1, cb, bx0, by0, ca);
}
static void b_draw_line(int x0, int y0, int x1, int y1, uint16_t c) {
    int np = depth24_cpu_draw_begin();
    if (np >= 0) { sw_draw_line(x0, y0, x1, y1, c); depth24_cpu_draw_end(np); }
    geo_prim_begin();
    float col[3];
    col555(c, col);
    line_quad(x0, y0, x1, y1, col, col);
}
static void b_draw_shaded_line(int x0, int y0, uint16_t c0, int x1, int y1, uint16_t c1) {
    int np = depth24_cpu_draw_begin();
    if (np >= 0) { sw_draw_shaded_line(x0, y0, c0, x1, y1, c1); depth24_cpu_draw_end(np); }
    geo_prim_begin();
    float a[3], b[3];
    col555(c0, a);
    col555(c1, b);
    s_prim_dither = s_dither_bit;
    line_quad(x0, y0, x1, y1, a, b);
    s_prim_dither = 0;
}

// ---------------------------------------------------------------- textured primitives
static void tex_draw_passes(ID3D12GraphicsCommandList *cl, TexPush *tp, int semi, int blend, uint32_t base,
                            uint32_t n) {
    if (semi < 0) {
        // Opaque batch: colour in one ordered pass, then a colour-masked pass fixing the stencil for STP=1 texels.
        bind_masked(cl, 1, 0, s_tb_check, s_tb_mask);
        tp->semipass = 0;
        cl->SetGraphicsRoot32BitConstants(0, 12, tp, 0);
        cl->DrawInstanced(n, 1, base, 0);
        bind_masked(cl, 1, 0, s_tb_check, 1, 1);
        tp->semipass = 2;
        cl->SetGraphicsRoot32BitConstants(0, 12, tp, 0);
        cl->DrawInstanced(n, 1, base, 0);
    } else {
        // Semi batch (one prim): STP=0 texels opaque, STP=1 texels blended per the PSX mode.
        bind_masked(cl, 1, 0, s_tb_check, s_tb_mask);
        tp->semipass = 1;
        cl->SetGraphicsRoot32BitConstants(0, 12, tp, 0);
        cl->DrawInstanced(n, 1, base, 0);
        bind_masked(cl, 1, blend, s_tb_check, 1);
        tp->semipass = 2;
        cl->SetGraphicsRoot32BitConstants(0, 12, tp, 0);
        cl->DrawInstanced(n, 1, base, 0);
    }
}
static void flush_tex_batch(void) {
    if (s_tcount == 0 || !s_ready) return;
    uint32_t base = s_tbase, n = s_tcount;
    s_wm_tex++;
    s_wm_tex_v += n;
    s_tbase += n;
    s_tcount = 0;
    int semi = s_tb_semi, blend = (semi < 0) ? 0 : (semi + 1);
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_raw, ST_SRV);
    cl = begin_geo_pass();
    set_vp_scissor(cl);
    cl->SetGraphicsRootDescriptorTable(1, gpu_srv(SLOT_RAW_SRV));
    cl->SetGraphicsRootDescriptorTable(2, gpu_srv(s_tb_hd >= 0 ? SLOT_HD0 + s_tb_hd : SLOT_HD_NULL));
    D3D12_VERTEX_BUFFER_VIEW vb = {s_tbuf->GetGPUVirtualAddress(), (UINT)(TBUF_VERTS * sizeof(TexVert)),
                                   sizeof(TexVert)};
    cl->IASetVertexBuffers(0, 1, &vb);
    TexPush tp = {};
    tp.shift = px_shift();
    tp.xoff = 0.0f;
    tp.xhalf = 512.0f;
    tp.maskset = s_tb_mask;
    tp.filter = s_tb_filter;
    for (int i = 0; i < 4; i++) tp.twin[i] = s_tb_twin[i];
    tex_draw_passes(cl, &tp, semi, blend, base, n);
    if (s_wide_cur >= 0) {
        wide_pass_begin(cl);
        tp.xoff = (float)wide_dx();
        tp.xhalf = (float)s_wide_w / 2.0f;
        tex_draw_passes(cl, &tp, semi, blend, base, n);
    }
    s_gpu_dirty = 1;
}

static void gpu_textured_triangle(const int *xs, const int *ys, const int *us, const int *vs, const float *col,
                                  uint16_t texpage, uint16_t clut_x, uint16_t clut_y, int rawtex, int semi,
                                  const int *lim) {
    if (!s_ready) return;
    int lim_buf[4], uv_buf[6];
    if (!lim) {
        int *mu = uv_buf, *mv = uv_buf + 3;
        for (int i = 0; i < 3; i++) { mu[i] = us[i]; mv[i] = vs[i]; }
        psx_uv_tri_center_sample(xs, ys, mu, mv, s_pq_valid, lim_buf);
        us = mu;
        vs = mv;
        lim = lim_buf;
    }
    int base_x = (texpage & 0xF) * 64;
    int base_y = ((texpage >> 4) & 1) * 256;
    int depth = (texpage >> 7) & 3;
    if (depth > 2) depth = 2;

    flush_geometry();
    flush_cpu_upload();
    flush_pack_if_sampling(base_x, base_y, depth, clut_x, clut_y);

    int twx = s_tw_mask_x, twy = s_tw_mask_y, tox = s_tw_off_x, toy = s_tw_off_y;
    // HD replacement (T076): asked before this prim reaches native VRAM (SW raster runs after this function).
    GpuHdTextureImage hd = {};
    int hd_slot = -1;
    if (s_hd_native) {
        uint32_t window = (uint32_t)(twx | (twy << 5) | (tox << 10) | (toy << 15));
        if (gpu_hd_textures_acquire_gl_draw(texpage, clut_x, clut_y, lim, window, semi >= 0, &hd)) {
            hd_slot = hd_texture(&hd);
            if (hd_slot < 0) hd.alpha_mode = 0;
            else gpu_hd_textures_note_applied();
        }
    }
    int isolate = (semi >= 0);
    if (s_tcount > 0 &&
        (isolate || hd_slot != s_tb_hd || semi != s_tb_semi || s_mask_set != s_tb_mask || s_mask_check != s_tb_check ||
         s_texfilter != s_tb_filter || twx != s_tb_twin[0] || twy != s_tb_twin[1] || tox != s_tb_twin[2] ||
         toy != s_tb_twin[3]))
        flush_tex_batch();
    if (s_tbase + s_tcount + 3 > s_tlim) {
        flush_tex_batch();
        if (s_tbase + 3 > s_tlim) gpu_sync();
    }
    if (s_tcount == 0) {
        s_tb_semi = semi; s_tb_mask = s_mask_set; s_tb_check = s_mask_check; s_tb_filter = s_texfilter;
        s_tb_twin[0] = twx; s_tb_twin[1] = twy; s_tb_twin[2] = tox; s_tb_twin[3] = toy;
        s_tb_hd = hd_slot;
    }
    const int dither = s_dither_bit && !rawtex && !s_prim_rect;
    int bx0 = xs[0], bx1 = xs[0], by0 = ys[0], by1 = ys[0];
    for (int i = 0; i < 3; i++) {
        float *vp = s_tmap[s_tbase + s_tcount + i].v;
        vp[0] = s_pc_valid ? s_pc_x[i] : (float)xs[i];
        vp[1] = s_pc_valid ? s_pc_y[i] : (float)ys[i];
        vp[2] = (float)us[i];
        vp[3] = (float)vs[i];
        vp[4] = col[i * 3 + 0]; vp[5] = col[i * 3 + 1]; vp[6] = col[i * 3 + 2]; vp[7] = 1.0f;
        vp[8] = (float)base_x;  vp[9] = (float)base_y;
        vp[10] = (float)clut_x; vp[11] = (float)clut_y;
        vp[12] = (float)depth;  vp[13] = (float)(rawtex + (dither ? 2 : 0));
        vp[14] = (float)lim[0]; vp[15] = (float)lim[1];
        vp[16] = (float)lim[2]; vp[17] = (float)lim[3];
        vp[18] = s_pq_valid ? s_pq[i] : 0.0f;
        vp[19] = (float)hd.origin_u; vp[20] = (float)hd.origin_v;
        vp[21] = (float)hd.source_width; vp[22] = (float)hd.source_height;
        vp[23] = hd_slot >= 0 ? (float)hd.alpha_mode : 0.0f;
        if (xs[i] < bx0) bx0 = xs[i];
        if (xs[i] > bx1) bx1 = xs[i];
        if (ys[i] < by0) by0 = ys[i];
        if (ys[i] > by1) by1 = ys[i];
    }
    s_tcount += 3;
    gpu_hd_textures_release_image(&hd);
    if (s_pc_valid) { bx1 += 1; by1 += 1; }
    if (bx0 < s_da_x1) bx0 = s_da_x1;
    if (by0 < s_da_y1) by0 = s_da_y1;
    if (bx1 > s_da_x2) bx1 = s_da_x2;
    if (by1 > s_da_y2) by1 = s_da_y2;
    rect_add(&s_pack_dirty, bx0, by0, bx1, by1);
    s_gpu_dirty = 1;
}
static void gpu_textured_rect(int x, int y, int w, int h, int u0, int v0, int u1, int v1, uint16_t clut_x,
                              uint16_t clut_y, uint16_t tp, int semi) {
    if (w <= 0 || h <= 0) return;
    float mr = s_mod_r / 255.0f, mg = s_mod_g / 255.0f, mb = s_mod_b / 255.0f;
    float col[9] = {mr, mg, mb, mr, mg, mb, mr, mg, mb};
    int lim[4];
    psx_uv_rect_limits(u0, v0, u1, v1, lim);
    psx_uv_rect_mirror_offset(&u0, &v0, &u1, &v1);
    s_prim_rect = 1;
    int xs1[3] = {x, x + w, x}, ys1[3] = {y, y, y + h};
    int us1[3] = {u0, u1, u0}, vs1[3] = {v0, v0, v1};
    gpu_textured_triangle(xs1, ys1, us1, vs1, col, tp, clut_x, clut_y, s_mod_raw, semi, lim);
    int xs2[3] = {x + w, x, x + w}, ys2[3] = {y, y + h, y + h};
    int us2[3] = {u1, u0, u1}, vs2[3] = {v0, v1, v1};
    gpu_textured_triangle(xs2, ys2, us2, vs2, col, tp, clut_x, clut_y, s_mod_raw, semi, lim);
    s_prim_rect = 0;
}
static void b_draw_textured_triangle(int x0, int y0, int u0, int v0, int x1, int y1, int u1, int v1, int x2, int y2,
                                     int u2, int v2, uint16_t cx, uint16_t cy, uint16_t tp) {
    int np = tex_cpu_draw_before();
    if (np >= 0) {
        sw_draw_textured_triangle(x0, y0, u0, v0, x1, y1, u1, v1, x2, y2, u2, v2, cx, cy, tp);
        depth24_cpu_draw_end(np);
    }
    int xs[3] = {x0, x1, x2}, ys[3] = {y0, y1, y2}, us[3] = {u0, u1, u2}, vs[3] = {v0, v1, v2};
    float mr = s_mod_r / 255.0f, mg = s_mod_g / 255.0f, mb = s_mod_b / 255.0f;
    float col[9] = {mr, mg, mb, mr, mg, mb, mr, mg, mb};
    gpu_textured_triangle(xs, ys, us, vs, col, tp, cx, cy, s_mod_raw, s_semi_en ? s_semi_mode : -1, nullptr);
    np = tex_cpu_draw_after();
    if (np >= 0) {
        sw_draw_textured_triangle(x0, y0, u0, v0, x1, y1, u1, v1, x2, y2, u2, v2, cx, cy, tp);
        depth24_cpu_draw_end(np);
    }
    precise_consumed();
}
static void b_draw_shaded_textured_triangle(int x0, int y0, int u0, int v0, uint32_t c0, int x1, int y1, int u1,
                                            int v1, uint32_t c1, int x2, int y2, int u2, int v2, uint32_t c2,
                                            uint16_t cx, uint16_t cy, uint16_t tp, int raw) {
    int np = tex_cpu_draw_before();
    if (np >= 0) {
        sw_draw_shaded_textured_triangle(x0, y0, u0, v0, c0, x1, y1, u1, v1, c1, x2, y2, u2, v2, c2, cx, cy, tp, raw);
        depth24_cpu_draw_end(np);
    }
    int xs[3] = {x0, x1, x2}, ys[3] = {y0, y1, y2}, us[3] = {u0, u1, u2}, vs[3] = {v0, v1, v2};
    float col[9];
    col888(c0, &col[0]);
    col888(c1, &col[3]);
    col888(c2, &col[6]);
    gpu_textured_triangle(xs, ys, us, vs, col, tp, cx, cy, raw, s_semi_en ? s_semi_mode : -1, nullptr);
    np = tex_cpu_draw_after();
    if (np >= 0) {
        sw_draw_shaded_textured_triangle(x0, y0, u0, v0, c0, x1, y1, u1, v1, c1, x2, y2, u2, v2, c2, cx, cy, tp, raw);
        depth24_cpu_draw_end(np);
    }
    precise_consumed();
}
static void b_draw_textured_rect(int x, int y, int w, int h, int u, int v, uint16_t cx, uint16_t cy, uint16_t tp) {
    int np = tex_cpu_draw_before();
    if (np >= 0) { sw_draw_textured_rect(x, y, w, h, u, v, cx, cy, tp); depth24_cpu_draw_end(np); }
    gpu_textured_rect(x, y, w, h, u, v, u + w, v + h, cx, cy, tp, s_semi_en ? s_semi_mode : -1);
    np = tex_cpu_draw_after();
    if (np >= 0) { sw_draw_textured_rect(x, y, w, h, u, v, cx, cy, tp); depth24_cpu_draw_end(np); }
}
static void b_draw_textured_rect_scaled(int x, int y, int w, int h, int u0, int v0, int u1, int v1, uint16_t cx,
                                        uint16_t cy, uint16_t tp) {
    int np = tex_cpu_draw_before();
    if (np >= 0) { sw_draw_textured_rect_scaled(x, y, w, h, u0, v0, u1, v1, cx, cy, tp); depth24_cpu_draw_end(np); }
    gpu_textured_rect(x, y, w, h, u0, v0, u1, v1, cx, cy, tp, s_semi_en ? s_semi_mode : -1);
    np = tex_cpu_draw_after();
    if (np >= 0) { sw_draw_textured_rect_scaled(x, y, w, h, u0, v0, u1, v1, cx, cy, tp); depth24_cpu_draw_end(np); }
}

// VRAM->VRAM copy: copy the source hr region to scratch (resolves overlap), then blit scratch -> dest with the
// STP/mask split.
static void b_copy_rect(int sx, int sy, int dx, int dy, int w, int h) {
    s_wm_copies++;
    s_wm_copy_px += (long long)w * h;
    if (!s_ctx_ok || w <= 0 || h <= 0) return;
    depth24_upload_policy();
    flush_cpu_upload();
    if (s_hd_native) {   // native authority (T076): the exact copy, mask rules included
        int faithful = sw_faithful_authority();
        sw_set_faithful_authority(1);
        sw_copy_rect(sx, sy, dx, dy, w, h);
        sw_set_faithful_authority(faithful);
    } else if (s_depth24_skip_up)
        sw_copy_rect(sx, sy, dx, dy, w, h);
    flush_tex_batch();
    flush_geometry();
    if (sx + w > VRAM_W) w = VRAM_W - sx;
    if (dx + w > VRAM_W) w = VRAM_W - dx;
    if (sy + h > VRAM_H) h = VRAM_H - sy;
    if (dy + h > VRAM_H) h = VRAM_H - dy;
    if (w <= 0 || h <= 0) return;
    const int S = s_scale;
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_vram_tex, D3D12_RESOURCE_STATE_COPY_SOURCE);
    to(cl, &s_scratch, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.Type = src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = s_scratch.res;
    src.pResource = s_vram_tex.res;
    D3D12_BOX box = {(UINT)(sx * S), (UINT)(sy * S), 0, (UINT)((sx + w) * S), (UINT)((sy + h) * S), 1};
    cl->CopyTextureRegion(&dst, (UINT)(sx * S), (UINT)(sy * S), 0, &src, &box);
    to(cl, &s_scratch, ST_SRV);
    cl = begin_geo_pass();
    set_viewport(cl, (float)(VRAM_W * S), (float)(VRAM_H * S));
    cl->SetGraphicsRootDescriptorTable(1, gpu_srv(SLOT_SCRATCH_SRV));
    blit_draw(cl, dx, dy, w, h, 1, (sx - dx) * S, (sy - dy) * S, 0);
    rect_add(&s_pack_dirty, dx, dy, dx + w - 1, dy + h - 1);
    s_gpu_dirty = 1;
    if (s_vram && !s_depth24_skip_up && !s_hd_native) {
        for (int row = 0; row < h; row++)
            for (int col = 0; col < w; col++)
                s_vram[(dy + row) * VRAM_W + (dx + col)] = s_vram[(sy + row) * VRAM_W + (sx + col)];
    }
}

// ---------------------------------------------------------------- native-wide vtable entries
static void b_wide_set_view(int enabled, int shift, int pad_left, int pad_right) {
    if (!enabled) shift = pad_left = pad_right = 0;
    if (view_enabled == enabled && view_shift == shift && view_pad_left == pad_left && view_pad_right == pad_right)
        return;
    flush_tex_batch();
    flush_geometry();
    view_enabled = enabled;
    view_shift = shift;
    view_pad_left = pad_left;
    view_pad_right = pad_right;
}
static void b_wide_configure(int wide_w, int offset) {
    if (!s_ready) return;
    if (wide_w == s_wide_w && offset == s_wide_offset) return;
    flush_tex_batch();
    flush_geometry();
    if (wide_w <= 0) { wide_free_all(); s_wide_w = 0; s_wide_offset = 0; return; }
    if (wide_w != s_wide_w) wide_free_all();
    s_wide_w = wide_w;
    s_wide_offset = offset;
}
static void b_wide_set_target(int base_x) {
    if (!s_ready) { s_wide_cur = -1; return; }
    if (s_wide_cur >= 0 && s_wide_base[s_wide_cur] == base_x) { s_wide_cur_base = base_x; return; }
    flush_tex_batch();
    flush_geometry();
    s_wide_cur = wide_surf_for(base_x);
    s_wide_cur_base = base_x;
}
static void b_wide_disable_target(void) {
    if (s_wide_cur < 0) return;
    flush_tex_batch();
    flush_geometry();
    s_wide_cur = -1;
}
// Clear rects of a wide surface: colour + stencil (bit15 of the colour).
static void wide_clear_rects(int i, const D3D12_RECT *r, int n, uint16_t color) {
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_wide[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
    float c[4] = {(float)((color) & 0x1F) / 31.0f, (float)((color >> 5) & 0x1F) / 31.0f,
                  (float)((color >> 10) & 0x1F) / 31.0f, (color >> 15) & 1 ? 1.0f : 0.0f};
    cl->ClearRenderTargetView(cpu_rtv(RTV_WIDE0 + i), c, (UINT)n, r);
    cl->ClearDepthStencilView(cpu_dsv(DSV_WIDE0 + i), D3D12_CLEAR_FLAG_STENCIL, 0.0f, (UINT8)((color >> 15) & 1),
                              (UINT)n, r);
}
static void b_wide_clear(int base_x, int y, int h, uint16_t color) {
    if (!s_ready || s_wide_w <= 0) return;
    flush_tex_batch();
    flush_geometry();
    int i = wide_surf_for(base_x);
    if (i < 0) return;
    const int S = s_scale, H = VRAM_H * S;
    int y0 = y * S, y1 = (y + h) * S;
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    if (y1 <= y0) return;
    D3D12_RECT r = {0, y0, s_wide_w * S, y1};
    wide_clear_rects(i, &r, 1, color);
}
static void b_wide_clear_margins(int base_x, int y, int h, uint16_t color, int sides) {
    if (!s_ready || s_wide_w <= 0 || s_wide_offset <= 0) return;
    flush_tex_batch();
    flush_geometry();
    int i = wide_surf_for(base_x);
    if (i < 0) return;
    const int S = s_scale, H = VRAM_H * S, W = s_wide_w * S, margin = s_wide_offset * S;
    int y0 = y * S, y1 = (y + h) * S;
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    if (y1 <= y0 || margin * 2 >= W) return;
    D3D12_RECT r[2];
    int n = 0;
    if (sides & 1) r[n++] = {0, y0, margin, y1};
    if (sides & 2) r[n++] = {W - margin, y0, W, y1};
    if (n) wide_clear_rects(i, r, n, color);
}
// CPU readback of the wide surface band (screenshots / debug dump; the per-frame path is present_wide).
static int b_render_wide_display(uint32_t *out, int pitch, int base_x, int disp_y, int disp_h) {
    if (!s_ready || s_wide_w <= 0) return 0;
    int i = -1;
    for (int k = 0; k < WIDE_MAX_SURF; k++)
        if (s_wide[k].res && s_wide_base[k] == base_x) { i = k; break; }
    if (i < 0) return 0;
    flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    const int S = s_scale, W = s_wide_w * S, H = VRAM_H * S;
    int out_h = disp_h * S, ry0 = disp_y * S;
    if (ry0 < 0) ry0 = 0;
    if (ry0 + out_h > H) out_h = H - ry0;
    if (out_h <= 0) return 0;
    UINT rpitch = (UINT)(((UINT64)W * 4 + 255) & ~255ull);
    ID3D12Resource *rb = make_buffer((UINT64)rpitch * out_h, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!rb) return 0;
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_wide[i], D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.pResource = rb;
    dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)W, (UINT)out_h, 1, rpitch};
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = s_wide[i].res;
    D3D12_BOX box = {0, (UINT)ry0, 0, (UINT)W, (UINT)(ry0 + out_h), 1};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    to(cl, &s_wide[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
    gpu_sync();
    int count = 0;
    uint8_t *map = nullptr;
    if (SUCCEEDED(rb->Map(0, nullptr, (void **)&map))) {
        for (int row = 0; row < out_h; row++) {
            uint32_t *dstp = (uint32_t *)((uint8_t *)out + (size_t)row * pitch);
            const uint8_t *s8 = map + (size_t)row * rpitch;
            for (int col = 0; col < W; col++) {
                dstp[col] = 0xFF000000u | ((uint32_t)s8[col * 4 + 0] << 16) | ((uint32_t)s8[col * 4 + 1] << 8) |
                            s8[col * 4 + 2];
                count++;
            }
        }
        D3D12_RANGE none = {0, 0};
        rb->Unmap(0, &none);
    }
    release(rb);
    return count;
}

// ---------------------------------------------------------------- present
static void letterbox(int sw, int sh, int aw, int ah, int out[4]) {
    int tw = sw, th = (int)((int64_t)sw * ah / aw);
    if (th > sh) { th = sh; tw = (int)((int64_t)sh * aw / ah); }
    out[0] = (sw - tw) / 2;
    out[1] = (sh - th) / 2;
    out[2] = out[0] + tw;
    out[3] = out[1] + th;
}

// Host OSD overlays (toasts, volume, rewind strip, host menu), ARGB8888 = BGRA bytes, copied opaque into the back
// buffer. Collected and staged before the present pass is recorded (the upload may sync).
struct OsdItem { const uint32_t *px; int w, h, x, y; ID3D12Resource *buf; UINT64 off; UINT pitch; };
static int osd_collect(OsdItem items[4]) {
    const uint32_t *text_px = nullptr, *vol_px = nullptr, *rw_px = nullptr, *ssm_px = nullptr;
    int tw = 0, th = 0, vw = 0, vh = 0, rw = 0, rh = 0, sw = 0, sh = 0, n = 0;
    const int W = s_sc_w, H = s_sc_h, margin = 8;
    if (host_osd_image(&text_px, &tw, &th) && text_px) items[n++] = {text_px, tw, th, margin, margin, nullptr, 0, 0};
    if (host_osd_volume_image(&vol_px, &vw, &vh) && vol_px)
        items[n++] = {vol_px, vw, vh, W > vw + margin ? W - vw - margin : margin, H > vh ? (H - vh) / 2 : margin,
                      nullptr, 0, 0};
    if (psx_rewind_overlay_image(&rw_px, &rw, &rh) && rw_px) {
        float slide = psx_rewind_slide();
        items[n++] = {rw_px, rw, rh, W > rw ? (W - rw) / 2 : 0, H - (int)((float)rh * slide + 0.5f), nullptr, 0, 0};
    }
    if (psx_host_menu_overlay_image(&ssm_px, &sw, &sh) && ssm_px)
        items[n++] = {ssm_px, sw, sh, W > sw ? (W - sw) / 2 : 0, H > sh ? (H - sh) / 2 : 0, nullptr, 0, 0};
    for (int i = 0; i < n; i++) {
        OsdItem &it = items[i];
        it.pitch = (UINT)(((UINT64)it.w * 4 + 255) & ~255ull);
        uint8_t *p = ring_alloc((UINT64)it.pitch * it.h, 512, &it.buf, &it.off);
        if (!p) { it.px = nullptr; continue; }
        for (int row = 0; row < it.h; row++) memcpy(p + (size_t)row * it.pitch, it.px + (size_t)row * it.w, (size_t)it.w * 4);
    }
    return n;
}
static void osd_copy(ID3D12GraphicsCommandList *cl, ID3D12Resource *back, const OsdItem *items, int n) {
    for (int i = 0; i < n; i++) {
        const OsdItem &it = items[i];
        if (!it.px) continue;
        int x = it.x, y = it.y, sx = 0, sy = 0, w = it.w, h = it.h;
        if (x < 0) { sx = -x; w += x; x = 0; }
        if (y < 0) { sy = -y; h += y; y = 0; }
        if (x + w > s_sc_w) w = s_sc_w - x;
        if (y + h > s_sc_h) h = s_sc_h - y;
        if (w < 1 || h < 1) continue;
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = back;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.pResource = it.buf;
        src.PlacedFootprint.Offset = it.off;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, (UINT)it.w, (UINT)it.h, 1, it.pitch};
        D3D12_BOX box = {(UINT)sx, (UINT)sy, 0, (UINT)(sx + w), (UINT)(sy + h), 1};
        cl->CopyTextureRegion(&dst, (UINT)x, (UINT)y, 0, &src, &box);
    }
}

// [KONGO] T075: FSR's textures and contexts for the swapchain's size (render size: the window's, or 1/1.5 of it with
// KONGO_FSR_MODE=quality). The PS1 has no depth buffer and the renderer no motion vectors: constant far depth and
// zero motion, cleared once (as the OpenGL present's FSR/DLSS path does).
static bool fsr_ensure(void) {
    if (!s_fsr_want || s_fsr_broken) return false;
    if (s_fsr_w == s_sc_w && s_fsr_h == s_sc_h) return true;
    fsr_free_size();
    const int w = s_sc_w, h = s_sc_h;
    const int rw = s_fsr_quality ? (int)(w / 1.5f + 0.5f) : w, rh = s_fsr_quality ? (int)(h / 1.5f + 0.5f) : h;
    D3D12_CLEAR_VALUE cc = {}, cd = {}, cm = {};
    cc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    cc.Color[3] = 1.f;
    cd.Format = DXGI_FORMAT_R32_FLOAT;
    cd.Color[0] = 1.f;
    cm.Format = DXGI_FORMAT_R16G16_FLOAT;
    const D3D12_RESOURCE_STATES NPSR = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    bool ok = make_tex(&s_fsr_color, DXGI_FORMAT_B8G8R8A8_UNORM, rw, rh, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, NPSR, &cc) &&
              make_tex(&s_fsr_depth, DXGI_FORMAT_R32_FLOAT, rw, rh, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_RENDER_TARGET, &cd) &&
              make_tex(&s_fsr_mvec, DXGI_FORMAT_R16G16_FLOAT, rw, rh, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_RENDER_TARGET, &cm) &&
              make_tex(&s_fsr_out, DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr);
    if (!ok) {
        free_tex(&s_fsr_color); free_tex(&s_fsr_depth); free_tex(&s_fsr_mvec); free_tex(&s_fsr_out);
        s_fsr_broken = true;
        dlog("FSR textures failed: plain present");
        return false;
    }
    s_dev->CreateRenderTargetView(s_fsr_color.res, nullptr, cpu_rtv(RTV_FSR_COLOR));
    s_dev->CreateRenderTargetView(s_fsr_depth.res, nullptr, cpu_rtv(RTV_FSR_DEPTH));
    s_dev->CreateRenderTargetView(s_fsr_mvec.res, nullptr, cpu_rtv(RTV_FSR_MVEC));
    make_srv(&s_fsr_out, DXGI_FORMAT_R8G8B8A8_UNORM, SLOT_FSR_OUT);
    ID3D12GraphicsCommandList *cl = cmd();
    const float one[4] = {1, 1, 1, 1}, zero[4] = {0, 0, 0, 0};
    cl->ClearRenderTargetView(cpu_rtv(RTV_FSR_DEPTH), one, 0, nullptr);
    cl->ClearRenderTargetView(cpu_rtv(RTV_FSR_MVEC), zero, 0, nullptr);
    to(cl, &s_fsr_depth, NPSR);
    to(cl, &s_fsr_mvec, NPSR);
    gpu_sync();
    kfsr::create((UINT)rw, (UINT)rh, (UINT)w, (UINT)h, DXGI_FORMAT_B8G8R8A8_UNORM);
    s_fsr_w = w;
    s_fsr_h = h;
    s_fsr_rw = rw;
    s_fsr_rh = rh;
    static int logged;
    if (logged++ < 4)
        dlog("FSR: %dx%d -> %dx%d, AA %s, frame generation %s", rw, rh, w, h, kfsr::aa_available() ? kfsr::aa_name() : "off",
             kfsr::fg_active() ? kfsr::fg_name() : "off");
    if (!kfsr::aa_available() && !kfsr::fg_active()) { fsr_free_size(); s_fsr_broken = true; return false; }
    return true;
}

// [KONGO] T075: frame generation's cadence (as kongo_d3d12.cpp's fg_policy). A frame whose image did not change (the
// game did not flip its display, no new HD movie picture) is not presented: FG's generated frame takes its place, so a
// 30 FPS game shows 60. FG turns itself off while the game draws ~60 new images a second (KONGO_FG_AUTO=off: always on);
// at most one switch per 5 s, over a 64-VBlank window: turning FG off waits ~25 ms in FFX's configure, and the intros'
// mixed 30/60 FPS made a 16-VBlank window switch every ~2 s.
extern "C" volatile uint32_t g_kongo_display_flips, g_kongo_fmv_hd_changes;
static bool s_fg_on = true;
static bool fsr_fg_skip(void) {
    static uint32_t last_flips, last_fmv;
    static bool hist[64], skipped_last;
    static int hn;
    const uint32_t flips = g_kongo_display_flips, fmv = g_kongo_fmv_hd_changes;
    const bool fresh = flips != last_flips || fmv != last_fmv;
    last_flips = flips;
    last_fmv = fmv;
    hist[hn++ % 64] = fresh;
    const bool autofg = !env_off("KONGO_FG_AUTO");
    static int hold;   // VBlanks left before FG may switch again (each switch costs ~25 ms in FFX's configure)
    if (hold > 0) hold--;
    if (autofg && hn >= 64 && !hold) {
        int n = 0;
        for (bool v : hist) n += v;
        // 64 VBlanks: ~32 new images at 30 FPS, 64 at 60. 2x only fits while the game is at <= ~30 FPS: above it the
        // real + generated frames outrun the display and the proxy's Present blocks the emulation thread (~27 ms)
        const bool want = s_fg_on ? n < 38 : n <= 34;
        if (want != s_fg_on) {
            s_fg_on = want;
            hold = 300;   // 5 s
            dlog("FSR frame generation %s (%d new images in 64 VBlanks)", s_fg_on ? "on" : "off", n);
        }
    }
    const bool skip = autofg && s_fg_on && !fresh && !skipped_last;
    skipped_last = skip;
    return skip;
}
static float present_dt_ms(void) {
    static LARGE_INTEGER freq, last;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = 16.7f;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    else dt = (float)((now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart);
    last = now;
    return dt > 100.f ? 100.f : dt;
}

// One present: clear the back buffer, optionally draw `slot` (normalized src rect) into the letterbox `dst`, add the
// OSD, flip.
static void present_frame(int slot, const int dst[4], const float uv[4], int linear) {
    track_window_size();
    const bool fsr = fsr_ensure();
    const bool fg = fsr && kfsr::fg_active();
    if (fg && slot >= 0 && fsr_fg_skip()) return;   // FG generates this frame
    const float dt_ms = present_dt_ms();
    OsdItem osd[4];
    const int nosd = osd_collect(osd);
    const UINT idx = s_sc->GetCurrentBackBufferIndex();
    ID3D12GraphicsCommandList *cl = cmd();
    // [KONGO] T075: FSR native AA / Quality: the letterboxed image at render size -> FSR -> drawn 1:1 below
    static const float k_full_uv[4] = {0.f, 0.f, 1.f, 1.f};
    const int full[4] = {0, 0, s_sc_w, s_sc_h};
    bool fsr_done = false;
    if (fsr && kfsr::aa_available() && slot >= 0 && dst[2] > dst[0] && dst[3] > dst[1]) {
        to(cl, &s_fsr_color, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE crtv = cpu_rtv(RTV_FSR_COLOR);
        const float black0[4] = {0, 0, 0, 1};
        cl->ClearRenderTargetView(crtv, black0, 0, nullptr);
        const float sx = s_fsr_rw / (float)s_sc_w, sy = s_fsr_rh / (float)s_sc_h;
        const int rd[4] = {(int)(dst[0] * sx + 0.5f), (int)(dst[1] * sy + 0.5f), (int)(dst[2] * sx + 0.5f), (int)(dst[3] * sy + 0.5f)};
        cl->OMSetRenderTargets(1, &crtv, FALSE, nullptr);
        cl->SetGraphicsRootSignature(s_rs_gfx);
        cl->SetPipelineState(s_pso_present);
        cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_VIEWPORT vp = {(float)rd[0], (float)rd[1], (float)(rd[2] - rd[0]), (float)(rd[3] - rd[1]), 0.f, 1.f};
        cl->RSSetViewports(1, &vp);
        set_scissor(cl, rd[0], rd[1], rd[2] - rd[0], rd[3] - rd[1]);
        PresentPush pp = {{uv[0], uv[1], uv[2], uv[3]}, linear ? 1 : 0};
        cl->SetGraphicsRoot32BitConstants(0, 5, &pp, 0);
        cl->SetGraphicsRootDescriptorTable(1, gpu_srv(slot));
        cl->DrawInstanced(3, 1, 0, 0);
        to(cl, &s_fsr_color, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        fsr_done = kfsr::upscale(cl, s_fsr_color.res, s_fsr_depth.res, s_fsr_mvec.res, s_fsr_out.res, (UINT)s_fsr_rw,
                                 (UINT)s_fsr_rh, (UINT)s_fsr_w, (UINT)s_fsr_h, dt_ms);
        cl->SetDescriptorHeaps(1, &s_heap_srv);   // (FFX binds its own heaps)
        if (fsr_done) {
            to(cl, &s_fsr_out, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            slot = SLOT_FSR_OUT;
            dst = full;
            uv = k_full_uv;
            linear = 0;
        }
    }
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = s_back[idx];
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = s_back_st[idx];
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cl->ResourceBarrier(1, &b);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = cpu_rtv(RTV_BACK0 + (int)idx);
    const float black[4] = {0, 0, 0, 1};
    cl->ClearRenderTargetView(rtv, black, 0, nullptr);
    if (slot >= 0 && dst[2] > dst[0] && dst[3] > dst[1]) {
        cl->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        cl->SetGraphicsRootSignature(s_rs_gfx);
        cl->SetPipelineState(s_pso_present);
        cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_VIEWPORT vp = {(float)dst[0], (float)dst[1], (float)(dst[2] - dst[0]), (float)(dst[3] - dst[1]), 0.f,
                             1.f};
        cl->RSSetViewports(1, &vp);
        set_scissor(cl, dst[0], dst[1], dst[2] - dst[0], dst[3] - dst[1]);
        PresentPush pp = {{uv[0], uv[1], uv[2], uv[3]}, linear ? 1 : 0};
        cl->SetGraphicsRoot32BitConstants(0, 5, &pp, 0);
        cl->SetGraphicsRootDescriptorTable(1, gpu_srv(slot));
        cl->DrawInstanced(3, 1, 0, 0);
    }
    if (fsr_done) to(cl, &s_fsr_out, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    if (nosd) {
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cl->ResourceBarrier(1, &b);
        osd_copy(cl, s_back[idx], osd, nosd);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cl->ResourceBarrier(1, &b);
    s_back_st[idx] = D3D12_RESOURCE_STATE_PRESENT;
    // frame generation configure (+ prepare while on), every presented frame, before Present
    if (fg) kfsr::frame(cl, s_fsr_swap, s_fsr_depth.res, s_fsr_mvec.res, (UINT)s_fsr_rw, (UINT)s_fsr_rh, s_fg_on && slot >= 0, dt_ms);
    host_osd_present_done();
    submit();
    UINT interval = s_present_mode_req == 1 ? 1 : 0;
    UINT flags = (s_present_mode_req == 0 && s_tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    // [KONGO] T075: through FSR frame generation's proxy, interval 0: the proxy paces the real and generated frames on
    // its own present thread; interval 1 blocked the emulation thread ~26 ms a frame (the audio ran dry in the intros)
    if (fg && !getenv("KONGO_FSR_SYNC1")) { interval = 0; flags = 0; }
    HRESULT hr = s_sc->Present(interval, flags);
    psx_video_telemetry_present(SUCCEEDED(hr));
    if (FAILED(hr)) {
        static bool logged;
        if (!logged) {
            logged = true;
            die("Present failed", hr);
            if (hr == DXGI_ERROR_DEVICE_REMOVED) die("device removed", s_dev->GetDeviceRemovedReason());
            drain_debug_messages();
        }
    }
    frame_end();   // [KONGO] T075: the next frame records while the GPU draws this one
}

static int d3d_present_vram(int disp_x, int disp_y, int w, int h, int linear, int force_4_3) {
    if (!s_ctx_ok) return 0;
    flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_vram_tex, ST_SRV);
    int dst[4];
    letterbox(s_sc_w, s_sc_h, force_4_3 ? 4 : s_aspect_num, force_4_3 ? 3 : s_aspect_den, dst);
    const float uv[4] = {disp_x / (float)VRAM_W, disp_y / (float)VRAM_H, (disp_x + w) / (float)VRAM_W,
                         (disp_y + h) / (float)VRAM_H};
    present_frame(SLOT_VRAM_SRV, dst, uv, linear);
    return 1;
}

static void d3d_present_blank(void) {
    if (!s_ctx_ok) return;
    flush_tex_batch();
    flush_geometry();
    const int dst[4] = {0, 0, 0, 0};
    const float uv[4] = {0, 0, 0, 0};
    present_frame(-1, dst, uv, 0);
}

// CPU pixels (24-bit FMV / display-disabled clear): a cached BGRA texture keyed by size.
static Tex s_cpres;
static void cpres_free(void) { free_tex(&s_cpres); }

static void d3d_present_cpu(const uint32_t *pixels, int src_w, int src_h, int linear, int force_4_3) {
    if (!s_ctx_ok || !pixels || src_w <= 0 || src_h <= 0) { d3d_present_blank(); return; }
    s_wm_cpu_presents++;
    flush_tex_batch();
    flush_geometry();
    if (s_cpres.w != src_w || s_cpres.h != src_h) {
        gpu_sync();   // the old texture (and its descriptor) may still be read by a frame in flight
        cpres_free();
        if (!make_tex(&s_cpres, DXGI_FORMAT_B8G8R8A8_UNORM, src_w, src_h, D3D12_RESOURCE_FLAG_NONE,
                      D3D12_RESOURCE_STATE_COPY_DEST, nullptr)) {
            d3d_present_blank();
            return;
        }
        make_srv(&s_cpres, DXGI_FORMAT_B8G8R8A8_UNORM, SLOT_CPRES_SRV);
    }
    UINT pitch = (UINT)(((UINT64)src_w * 4 + 255) & ~255ull);
    ID3D12Resource *buf = nullptr;
    UINT64 off = 0;
    uint8_t *p = ring_alloc((UINT64)pitch * src_h, 512, &buf, &off);
    if (!p) { d3d_present_blank(); return; }
    for (int row = 0; row < src_h; row++) memcpy(p + (size_t)row * pitch, pixels + (size_t)row * src_w, (size_t)src_w * 4);
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_cpres, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = s_cpres.res;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.pResource = buf;
    src.PlacedFootprint.Offset = off;
    src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, (UINT)src_w, (UINT)src_h, 1, pitch};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    to(cl, &s_cpres, ST_SRV);
    int rect[4];
    letterbox(s_sc_w, s_sc_h, force_4_3 ? 4 : s_aspect_num, force_4_3 ? 3 : s_aspect_den, rect);
    if (src_h < 240) {   // short GP1(07h) bands: letterbox inside the 4:3 rect
        int box_h = rect[3] - rect[1];
        int content_h = (box_h * src_h) / 240;
        if (content_h < 1) content_h = 1;
        rect[1] += (box_h - content_h) / 2;
        rect[3] = rect[1] + content_h;
    }
    const float uv[4] = {0, 0, 1, 1};
    present_frame(SLOT_CPRES_SRV, rect, uv, linear);
}

// ---------------------------------------------------------------- HD movies (fmv_hd pack, T042)
// A 24-bit frame the pack recognises (gpu_fmv_hd_lookup, same guest timeline as the GL present) is replaced by its HD
// picture at the picture's own aspect. 4K pictures are 32 MiB, 30 per second. A plain thread takes each wanted
// picture (pinned by gpu_fmv_hd_peek), copies it into a persistently mapped UPLOAD buffer, sends the transfer into a
// texture through a COPY queue of its own and waits for that queue's fence; only then is the texture usable. The
// guest thread never waits for any of it: on the direct queue the transfer cost ~11 ms inside every second present
// (p95 frame time 24 ms instead of 17), on the copy queue it takes ~10 ms beside the guest frame (measured 2026-12-08,
// RTX 4060 Ti). Three textures rotate: the thread writes the oldest one the presents do not sample (s_fu_drawn is
// changed only right after a gpu_sync, so no in-flight present reads the others), and it counts as empty until its
// copy has completed. With two, only one picture could be ahead and ~1 present in 5 showed the previous picture late.
// Textures stay in COMMON (promoted to a shader resource by the present, decayed back). The two pictures after the one
// shown are requested ahead; one not on the GPU yet (first of a movie, a jump) shows the original frame for a refresh
// or two instead of stalling, as in the GL renderer.
static SDL_Thread *s_fu_thread;
static SDL_Mutex *s_fu_mx;
static SDL_Condition *s_fu_cv;
static bool s_fu_quit, s_fu_failed;
static bool s_fu_job;                  // s_fu_img handed to the thread and not on the GPU yet
static FmvHdImage s_fu_img;            // pinned until the thread has copied it
static int s_fu_drawn = -1;            // texture the presents sample (never the copy target)
#define FMV_TEX 3
static Tex s_fu_tex[FMV_TEX];
static int s_fu_tmovie[FMV_TEX] = {-1, -1, -1}, s_fu_tframe[FMV_TEX] = {-1, -1, -1};
static ID3D12Resource *s_fu_buf;       // the thread's only
static uint8_t *s_fu_map;
static UINT64 s_fu_cap;
static ID3D12CommandQueue *s_cq;       // COPY queue, its allocator/list/fence: the thread's only
static ID3D12CommandAllocator *s_calloc;
static ID3D12GraphicsCommandList *s_ccl;
static ID3D12Fence *s_cfence;
static UINT64 s_cfence_val;
static HANDLE s_cfence_ev;

// Thread: picture img into texture t (not sampled by any present). Returns false if it could not.
static bool fu_upload(int t, const FmvHdImage &img) {
    Tex *tx = &s_fu_tex[t];
    if (tx->w != img.w || tx->h != img.h || !tx->res) {
        free_tex(tx);
        if (!make_tex(tx, DXGI_FORMAT_B8G8R8A8_UNORM, img.w, img.h, D3D12_RESOURCE_FLAG_NONE,
                      D3D12_RESOURCE_STATE_COMMON, nullptr))
            return false;
        make_srv(tx, DXGI_FORMAT_B8G8R8A8_UNORM, SLOT_FMV_SRV0 + t);
    }
    const UINT pitch = (UINT)(((UINT64)img.w * 4 + 255) & ~255ull);
    const UINT64 need = (UINT64)pitch * (UINT64)img.h;
    if (need > s_fu_cap) {
        release(s_fu_buf);
        s_fu_map = nullptr;
        s_fu_cap = 0;
        s_fu_buf = make_buffer(need, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void *p = nullptr;
        if (!s_fu_buf || FAILED(s_fu_buf->Map(0, nullptr, &p)) || !p) { release(s_fu_buf); return false; }
        s_fu_map = (uint8_t *)p;
        s_fu_cap = need;
    }
    for (int y = 0; y < img.h; y++)
        memcpy(s_fu_map + (size_t)y * pitch, img.rgba + (size_t)y * img.w * 4, (size_t)img.w * 4);
    if (FAILED(s_calloc->Reset()) || FAILED(s_ccl->Reset(s_calloc, nullptr))) return false;
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource = tx->res;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.pResource = s_fu_buf;
    src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, (UINT)img.w, (UINT)img.h, 1, pitch};
    s_ccl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    if (FAILED(s_ccl->Close())) return false;
    ID3D12CommandList *l = s_ccl;
    s_cq->ExecuteCommandLists(1, &l);
    s_cq->Signal(s_cfence, ++s_cfence_val);
    if (s_cfence->GetCompletedValue() < s_cfence_val) {
        s_cfence->SetEventOnCompletion(s_cfence_val, s_cfence_ev);
        WaitForSingleObject(s_cfence_ev, INFINITE);
    }
    return true;
}

static int SDLCALL fu_thread_main(void *) {
    SDL_LockMutex(s_fu_mx);
    for (;;) {
        while (!s_fu_quit && !s_fu_job) SDL_WaitCondition(s_fu_cv, s_fu_mx);
        if (s_fu_quit) break;
        const FmvHdImage img = s_fu_img;
        int t = -1;   // the oldest texture not sampled: empty first, then another movie's, then the lowest picture
        for (int k = 0; k < FMV_TEX; k++) {
            if (k == s_fu_drawn) continue;
            if (t < 0) { t = k; continue; }
            const bool ke = s_fu_tmovie[k] != img.movie, te = s_fu_tmovie[t] != img.movie;
            if (ke != te ? ke : s_fu_tframe[k] < s_fu_tframe[t]) t = k;
        }
        s_fu_tmovie[t] = s_fu_tframe[t] = -1;   // empty until its copy completes
        SDL_UnlockMutex(s_fu_mx);
        const bool ok = fu_upload(t, img);
        gpu_fmv_hd_unpin(img.slot);
        SDL_LockMutex(s_fu_mx);
        if (ok) {
            s_fu_tmovie[t] = img.movie;
            s_fu_tframe[t] = img.frame;
        }
        s_fu_job = false;
    }
    if (s_fu_job) { gpu_fmv_hd_unpin(s_fu_img.slot); s_fu_job = false; }   // handed but never taken
    SDL_UnlockMutex(s_fu_mx);
    return 0;
}

static bool fu_start(void) {
    if (s_fu_thread) return true;
    if (s_fu_failed) return false;
    s_fu_failed = true;
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    if (FAILED(s_dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&s_cq))) ||
        FAILED(s_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&s_calloc))) ||
        FAILED(s_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, s_calloc, nullptr, IID_PPV_ARGS(&s_ccl))) ||
        FAILED(s_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s_cfence))) ||
        !(s_cfence_ev = CreateEventW(nullptr, FALSE, FALSE, nullptr))) {
        dlog("HD movies: copy queue unavailable");
        return false;
    }
    s_ccl->Close();
    s_fu_mx = SDL_CreateMutex();
    s_fu_cv = SDL_CreateCondition();
    if (s_fu_mx && s_fu_cv) s_fu_thread = SDL_CreateThread(fu_thread_main, "fmv-hd-upload-d3d12", nullptr);
    if (!s_fu_thread) {
        if (s_fu_mx) SDL_DestroyMutex(s_fu_mx);
        if (s_fu_cv) SDL_DestroyCondition(s_fu_cv);
        s_fu_mx = nullptr;
        s_fu_cv = nullptr;
        return false;
    }
    s_fu_failed = false;
    return true;
}

// Direct queue idle (shutdown). Joining the thread also waits for its last copy.
static void fu_stop(void) {
    if (s_fu_thread) {
        SDL_LockMutex(s_fu_mx);
        s_fu_quit = true;
        SDL_SignalCondition(s_fu_cv);
        SDL_UnlockMutex(s_fu_mx);
        SDL_WaitThread(s_fu_thread, nullptr);
        SDL_DestroyMutex(s_fu_mx);
        SDL_DestroyCondition(s_fu_cv);
    }
    s_fu_thread = nullptr;
    s_fu_mx = nullptr;
    s_fu_cv = nullptr;
    s_fu_quit = s_fu_failed = s_fu_job = false;
    for (int k = 0; k < FMV_TEX; k++) {
        free_tex(&s_fu_tex[k]);
        s_fu_tmovie[k] = s_fu_tframe[k] = -1;
    }
    s_fu_drawn = -1;
    release(s_fu_buf);
    s_fu_map = nullptr;
    s_fu_cap = 0;
    release(s_ccl);
    release(s_calloc);
    release(s_cq);
    release(s_cfence);
    s_cfence_val = 0;
    if (s_cfence_ev) { CloseHandle(s_cfence_ev); s_cfence_ev = nullptr; }
}

// Mutex held. The texture holding this picture; else the one holding the latest picture up to 2 before it (the next
// one was not ready in time: shown a refresh late); else -1.
static int fu_texture(const FmvHdImage *hd) {
    int prev = -1;
    for (int t = 0; t < FMV_TEX; t++) {
        if (!s_fu_tex[t].res || s_fu_tmovie[t] != hd->movie || s_fu_tex[t].w != hd->w || s_fu_tex[t].h != hd->h)
            continue;
        if (s_fu_tframe[t] == hd->frame) return t;
        if (s_fu_tframe[t] < hd->frame && hd->frame - s_fu_tframe[t] <= 2 &&
            (prev < 0 || s_fu_tframe[t] > s_fu_tframe[prev]))
            prev = t;
    }
    return prev;
}

// Mutex held. Hand the first of pictures want..want+ahead that is not on the GPU to the thread, unless it is busy.
static void fu_request(int movie, int want, int ahead) {
    if (s_fu_job) return;
    for (int f = want; f <= want + ahead; f++) {
        bool have = false;
        for (int t = 0; t < FMV_TEX; t++)
            if (s_fu_tmovie[t] == movie && s_fu_tframe[t] == f) have = true;
        if (have) continue;
        FmvHdImage next;
        if (!gpu_fmv_hd_peek(movie, f, &next)) return;   // pinned
        s_fu_img = next;
        s_fu_job = true;
        SDL_SignalCondition(s_fu_cv);
        return;
    }
}

static int d3d_present_fmv_hd(const uint32_t *pixels, int src_w, int src_h, int force_4_3,
                              const FmvHdTimeline *timeline) {
    (void)force_4_3;   // the HD picture keeps its own aspect (the pack's), as in the GL renderer
    if (!s_ctx_ok || !pixels || !timeline || src_w <= 0 || src_h <= 0) return 0;
    FmvHdImage hd;
    if (!gpu_fmv_hd_lookup(pixels, src_w, src_h, 0, *timeline, &hd)) return 0;
    if (!fu_start()) return 0;
    flush_tex_batch();
    flush_geometry();
    gpu_sync();   // no present samples an FMV texture any more: s_fu_drawn may change
    SDL_LockMutex(s_fu_mx);
    fu_request(hd.movie, hd.frame, 0);
    const int t = fu_texture(&hd);
    if (t >= 0) s_fu_drawn = t;
    SDL_UnlockMutex(s_fu_mx);
    if (t < 0) return 0;   // not on the GPU yet: the original frame meanwhile
    int rect[4];
    letterbox(s_sc_w, s_sc_h, hd.w, hd.h, rect);
    const float uv[4] = {0.5f / hd.w, 0.5f / hd.h, 1.0f - 0.5f / hd.w, 1.0f - 0.5f / hd.h};
    present_frame(SLOT_FMV_SRV0 + t, rect, uv, 1);
    SDL_LockMutex(s_fu_mx);
    fu_request(hd.movie, hd.frame + 1, 1);   // the next two pictures, ahead
    SDL_UnlockMutex(s_fu_mx);
    return 1;
}

static int d3d_present_wide(int disp_x, int disp_y, int disp_h, int linear) {
    if (!s_ctx_ok || !s_ready || s_wide_w <= 0) return 0;
    int i = -1;
    for (int k = 0; k < WIDE_MAX_SURF; k++)
        if (s_wide[k].res && s_wide_base[k] == disp_x) { i = k; break; }
    if (i < 0) return 0;
    flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    ID3D12GraphicsCommandList *cl = cmd();
    to(cl, &s_wide[i], ST_SRV);
    gpu_sync();
    int native_w = s_wide_w - 2 * s_wide_offset;
    if (native_w <= 0) native_w = s_wide_w;
    int dst[4];
    letterbox(s_sc_w, s_sc_h, 4 * s_wide_w, 3 * native_w, dst);
    const float uv[4] = {0.0f, disp_y / (float)VRAM_H, 1.0f, (disp_y + disp_h) / (float)VRAM_H};
    present_frame(SLOT_WIDE_SRV0 + i, dst, uv, linear);
    return 1;
}

static void d3d_sync_cpu(void) {
    depth24_upload_policy();
    if (!s_ctx_ok) return;
    ensure_cpu();
}
static void d3d_set_present_mode(int mode) { s_present_mode_req = mode; }
static void d3d_set_display_aspect(int num, int den) {
    if (num <= 0 || den <= 0) { num = 4; den = 3; }
    s_aspect_num = num;
    s_aspect_den = den;
}

// ---------------------------------------------------------------- registration
static GpuRenderBackend s_backend;
static const GpuRenderBackend *d3d_backend(void) { return &s_backend; }

static const GrD3D12Api k_api = {
    d3d_backend,
    d3d_init_context,
    d3d_shutdown,
    d3d_present_vram,
    d3d_present_wide,
    d3d_present_cpu,
    d3d_present_blank,
    d3d_sync_cpu,
    d3d_restage_vram_after_savestate,
    d3d_set_present_mode,
    d3d_set_display_aspect,
    d3d_present_fmv_hd,
};

// The table is filled and published before main() runs (this file is linked straight into the executable).
static struct Register {
    Register() {
        GpuRenderBackend &b = s_backend;
        b.name = "d3d12";
        b.init = b_init;
        b.set_scale = b_set_scale;
        b.scale = b_scale;
        b.set_texture_filter = b_set_texture_filter;
        b.texture_filter = b_texture_filter;
        b.set_semi_transparency = b_set_semi_transparency;
        b.set_mask_bits = b_set_mask_bits;
        b.set_texture_window = b_set_texture_window;
        b.set_color_modulation = b_set_color_modulation;
        b.set_precise_triangle = b_set_precise_triangle;
        b.set_perspective_triangle = b_set_perspective_triangle;
        b.set_dither = b_set_dither;
        b.fill_rect = b_fill_rect;
        b.copy_rect = b_copy_rect;
        b.draw_flat_triangle = b_draw_flat_triangle;
        b.draw_gouraud_triangle = b_draw_gouraud_triangle;
        b.draw_textured_triangle = b_draw_textured_triangle;
        b.draw_shaded_textured_triangle = b_draw_shaded_textured_triangle;
        b.draw_flat_rect = b_draw_flat_rect;
        b.draw_textured_rect = b_draw_textured_rect;
        b.draw_textured_rect_scaled = b_draw_textured_rect_scaled;
        b.draw_line = b_draw_line;
        b.draw_shaded_line = b_draw_shaded_line;
        b.render_display = b_render_display;
        b.render_display_hires = b_render_display_hires;
        b.vram_write = b_vram_write;
        b.vram_read = b_vram_read;
        b.vram_transfer_in = b_vram_transfer_in;
        b.vram_transfer_out = b_vram_transfer_out;
        b.set_draw_area = b_set_draw_area;
        b.get_draw_area = b_get_draw_area;
        b.set_draw_offset = b_set_draw_offset;
        b.wide_configure = b_wide_configure;
        b.wide_set_view = b_wide_set_view;
        b.wide_set_target = b_wide_set_target;
        b.wide_disable_target = b_wide_disable_target;
        b.wide_clear = b_wide_clear;
        b.wide_clear_margins = b_wide_clear_margins;
        b.render_wide_display = b_render_wide_display;
        b.display_mode_changed = depth24_upload_policy;
        gr_d3d12_api = &k_api;
        gpu_hd_textures_set_backend_hooks(&k_hd_hooks);   // T076
    }
} s_register;
