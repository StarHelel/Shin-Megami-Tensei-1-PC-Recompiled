// [KONGO] T072: AMD FSR 4 Upscaling 4.1.2 (native AA, no upscaling: the GL image is already at window size) and AMD FSR
// Frame Generation 2x, through the FidelityFX SDK 2.4.0 API (amd_fidelityfx_loader_dx12.dll and the signed effect DLLs,
// next to the exe, loaded at run time). Picked by KONGO_UPSCALER=fsr (kongo_d3d12.cpp); Streamline is not loaded then.
//
// Officially FSR 4 needs an AMD Radeon RX 7000/9000 and the ML frame generation (4.0.2) an RX 9000: on other GPUs the
// loader offers FSR 3.1.6 and FSR FG 3.1.6 only. The upscaler DLL also carries FSR 4's INT8 models, which run on any
// GPU with DP4a; as OptiScaler does (OptiScaler/fsr4/FSR4Models.cpp), the support check of each provider (virtual
// function 2 of its class, found by its MSVC RTTI name) is replaced, so FFX picks the INT8 model. Measured on an RTX
// 4060 Ti, native AA at 3840x2160: INT8 8.6 ms, INT8 Lite 4.8 ms, FSR 3.1.6 2.9 ms (2026-12-08). The ML frame
// generation can be unlocked the same way, but it does not work there (KONGO_FSR_FG=ml, test only): other GPUs get
// FSR FG 3.1.6. On an AMD GPU nothing is patched (FFX itself picks FSR 4 / ML frame generation where supported).
//
// The full INT8 model is not the default: on an RTX 4060 Ti with driver 610.88 its output is all black whenever the
// driver compiles its shaders anew (a renamed copy of Kongo.exe, and the SMT2 port, 2026-12-24; Kongo.exe itself still
// worked, presumably from shaders cached earlier). INT8 Lite, compiled just as fresh, is correct.
//
// KONGO_FSR_MODEL = lite (default) | int8 (test only) | fsr3 (non-AMD GPUs); KONGO_FSR_FG = fsr3 (default) | ml (non-AMD GPUs).
// The PS1 has no depth buffer and the renderer no motion vectors: constant far depth and zero motion, as for DLSS.
#include "kongo_fsr.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ffx_api.h"
#include "ffx_api_types.h"
#include "dx12/ffx_api_dx12.h"
#include "ffx_upscale.h"
#include "ffx_framegeneration.h"
#include "dx12/ffx_api_framegeneration_dx12.h"

void kongo_d3d12_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // kongo_d3d12.cpp
#define LOG kongo_d3d12_log

namespace kfsr {
namespace {
PfnFfxCreateContext p_create;
PfnFfxDestroyContext p_destroy;
PfnFfxConfigure p_configure;
PfnFfxQuery p_query;
PfnFfxDispatch p_dispatch;
ID3D12Device *g_dev;
bool g_aa, g_fg;
ffxContext up_ctx, fg_ctx, sc_ctx;
uint64_t frame_id;
bool reset_next = true;
UINT ctx_w, ctx_h;          // output (display) size
UINT ctx_rw, ctx_rh;        // render size (upscaler input, depth/motion)
char aa_label[64] = "off", fg_label[64] = "off";
bool g_prefer3;                          // T075: FSR 3.1.x providers only
uint64_t ov_up, ov_fg, ov_sc;            // their version ids (0: FFX decides)
// Chains an ffxOverrideVersion after `h` when `id` is set.
void chain_override(ffxApiHeader *h, ffxOverrideVersion *o, uint64_t id) {
    if (!id) return;
    o->header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    o->header.pNext = h->pNext;
    o->versionId = id;
    h->pNext = &o->header;
}

// ---- unlocking the support checks ----
struct Section { uint8_t *p; size_t n; };
int sections(HMODULE m, const char *name, Section *out, int max) {
    uint8_t *base = (uint8_t *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    int k = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections && k < max; i++)
        if (!strncmp((const char *)s[i].Name, name, 8)) out[k++] = {base + s[i].VirtualAddress, s[i].Misc.VirtualSize};
    return k;
}
// The vtable of class `cls`: type descriptor (name ".?AV<cls>@@", 16 bytes after its start) -> complete object
// locator (signature 1, offset 0, its own RVA last) -> the vtable entry right before the first virtual function.
void **find_vtable(HMODULE m, const char *cls) {
    char mangled[128];
    snprintf(mangled, sizeof mangled, ".?AV%s@@", cls);
    const size_t len = strlen(mangled) + 1;
    Section d[4], r[4];
    const int nd = sections(m, ".data", d, 4), nr = sections(m, ".rdata", r, 4);
    uint8_t *name = nullptr;
    for (int i = 0; i < nd && !name; i++)
        for (uint8_t *p = d[i].p, *end = d[i].p + d[i].n - len; p <= end && !name; p++) {
            p = (uint8_t *)memchr(p, '.', (size_t)(end - p) + 1);
            if (!p) break;
            if (!memcmp(p, mangled, len)) name = p;
        }
    if (!name) return nullptr;
    const uint32_t td_rva = (uint32_t)(name - 16 - (uint8_t *)m);
    for (int i = 0; i < nr; i++)
        for (size_t o = 0; o + 24 <= r[i].n; o += 4) {
            uint32_t *col = (uint32_t *)(r[i].p + o);
            if (col[0] != 1 || col[1] != 0 || col[3] != td_rva || col[5] != (uint32_t)((uint8_t *)col - (uint8_t *)m)) continue;
            for (int j = 0; j < nr; j++) {
                uintptr_t *e = (uintptr_t *)r[j].p;
                const size_t c = r[j].n / sizeof(uintptr_t);
                for (size_t q = 0; q + 1 < c; q++)
                    if (e[q] == (uintptr_t)col) return (void **)&e[q + 1];
            }
        }
    return nullptr;
}
typedef bool (*PFN_IsSupported)(void *provider, void *device);
struct Provider {
    const char *cls;
    void **vtable;
    PFN_IsSupported original;
    int verdict;  // -1: FFX decides, 0: not supported, 1: supported
    bool logged;
};
Provider providers[] = {
    {"ffxProvider_FSR4", nullptr, nullptr, -1, false},              // FP8 (RDNA 4)
    {"ffxProvider_FSR4_Int8", nullptr, nullptr, -1, false},         // INT8 (RDNA 3, DP4a)
    {"ffxProvider_FSR4_Int8_Navi2", nullptr, nullptr, -1, false},
    {"ffxProvider_FSR4Lite_Int8", nullptr, nullptr, -1, false},
    {"ffxProvider_MLFrameGeneration", nullptr, nullptr, -1, false},
    {"ffxProvider_MLFrameGenerationSwapChain", nullptr, nullptr, -1, false},
};
enum { P_FP8, P_INT8, P_INT8_NAVI2, P_INT8_LITE, P_MLFG, P_MLFG_SC, P_COUNT };
bool hk_is_supported(void *provider, void *device) {
    void **vt = *(void ***)provider;
    for (Provider &p : providers) {
        if (p.vtable != vt) continue;
        const bool orig = p.original(provider, device);
        const bool r = p.verdict < 0 ? orig : p.verdict != 0;
        if (!p.logged && device) { p.logged = true; LOG("FSR: %s supported %d -> %d\n", p.cls, orig, r); }
        return r;
    }
    return false;
}
void patch(HMODULE m, int first, int last) {
    for (int i = first; i <= last; i++) {
        Provider &p = providers[i];
        if (p.verdict < 0) continue;
        p.vtable = find_vtable(m, p.cls);
        if (!p.vtable) { LOG("FSR: %s not found\n", p.cls); continue; }
        DWORD old = 0;
        if (!VirtualProtect(&p.vtable[2], sizeof(void *), PAGE_READWRITE, &old)) { p.vtable = nullptr; continue; }
        p.original = (PFN_IsSupported)p.vtable[2];
        p.vtable[2] = (void *)&hk_is_supported;
        VirtualProtect(&p.vtable[2], sizeof(void *), old, &old);
    }
}

void ffx_message(uint32_t type, const wchar_t *msg) {
    static int n;
    if (n++ < 50) LOG("FFX %s: %ls\n", type == 0 ? "error" : "warning", msg);
}

bool env_is(const char *name, const char *value) {
    const char *e = getenv(name);
    return e && !_stricmp(e, value);
}

const char *provider_name(ffxContext *ctx) {
    static char buf[2][32];
    static int k;
    ffxQueryGetProviderVersion q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    char *b = buf[k++ & 1];
    snprintf(b, 32, "?");
    if (p_query(ctx, &q.header) == FFX_API_RETURN_OK && q.versionName) snprintf(b, 32, "%s", q.versionName);
    return b;
}

ffxReturnCode_t fg_dispatch_cb(ffxDispatchDescFrameGeneration *params, void *user) {
    return p_dispatch((ffxContext *)user, &params->header);
}

void configure_fg(IDXGISwapChain4 *swap, bool enabled) {
    ffxConfigureDescFrameGeneration c{};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = swap;
    c.frameGenerationCallback = enabled ? fg_dispatch_cb : nullptr;
    c.frameGenerationCallbackUserContext = enabled ? &fg_ctx : nullptr;
    c.frameGenerationEnabled = enabled;
    c.allowAsyncWorkloads = false;
    c.generationRect = {0, 0, (int32_t)ctx_w, (int32_t)ctx_h};
    c.frameID = frame_id;
    const ffxReturnCode_t rc = p_configure(&fg_ctx, &c.header);
    if (rc != FFX_API_RETURN_OK) { static int n; if (n++ < 5) LOG("FSR FG configure failed: %u\n", rc); }
}
IDXGISwapChain4 *g_swap;  // the proxy, for destroy()
}  // namespace

void prefer_fsr3(bool on) { g_prefer3 = on; }

// [KONGO] T075: a UWP app loads its own DLLs with LoadPackagedLibrary (a name in the package), the documented way on
// Xbox; elsewhere the absolute path beside the exe.
static HMODULE load_dll(const wchar_t *path) {
#ifdef KONGO_UWP
    const wchar_t *name = wcsrchr(path, L'\\');
    return LoadPackagedLibrary(name ? name + 1 : path, 0);
#else
    return LoadLibraryW(path);
#endif
}

bool load(ID3D12Device *dev, unsigned vendor_id, bool want_aa, bool want_fg) {
    g_dev = dev;
    wchar_t dir[MAX_PATH], path[MAX_PATH + 64];
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
    while (n && dir[n - 1] != L'\\' && dir[n - 1] != L'/') n--;
    dir[n] = 0;
    const bool amd = vendor_id == 0x1002;
    if (!amd) {
        // FSR 4: one INT8 model (KONGO_FSR_MODEL), never FP8 (RDNA 4 only); "fsr3" keeps every FSR 4 model off
        const int model = env_is("KONGO_FSR_MODEL", "fsr3") ? -1 : env_is("KONGO_FSR_MODEL", "int8") ? P_INT8 : P_INT8_LITE;
        for (int i = P_FP8; i <= P_INT8_LITE; i++) providers[i].verdict = i == model;
        // ML frame generation only on request: forced on an RTX 4060 Ti its generated frames came out with dark blocks
        // all over them, the game dropped to ~53 VBlanks/s and the first context took 38 s (user video, 2026-12-08)
        const bool ml = env_is("KONGO_FSR_FG", "ml");
        providers[P_MLFG].verdict = providers[P_MLFG_SC].verdict = ml;
    }
    if (want_aa) {
        swprintf(path, MAX_PATH + 64, L"%lsamd_fidelityfx_upscaler_dx12.dll", dir);
        HMODULE m = load_dll(path);
        if (!m) LOG("amd_fidelityfx_upscaler_dx12.dll not found: no FSR\n");
        else if (!amd) patch(m, P_FP8, P_INT8_LITE);
        want_aa = m != nullptr;
    }
    if (want_fg) {
        swprintf(path, MAX_PATH + 64, L"%lsamd_fidelityfx_framegeneration_dx12.dll", dir);
        HMODULE m = load_dll(path);
        if (!m) LOG("amd_fidelityfx_framegeneration_dx12.dll not found: no FSR frame generation\n");
        else if (!amd) patch(m, P_MLFG, P_MLFG_SC);
        want_fg = m != nullptr;
    }
    swprintf(path, MAX_PATH + 64, L"%lsamd_fidelityfx_loader_dx12.dll", dir);
    HMODULE ld = load_dll(path);
    if (!ld) { LOG("amd_fidelityfx_loader_dx12.dll not found: no FSR\n"); return false; }
    p_create = (PfnFfxCreateContext)(void *)GetProcAddress(ld, "ffxCreateContext");
    p_destroy = (PfnFfxDestroyContext)(void *)GetProcAddress(ld, "ffxDestroyContext");
    p_configure = (PfnFfxConfigure)(void *)GetProcAddress(ld, "ffxConfigure");
    p_query = (PfnFfxQuery)(void *)GetProcAddress(ld, "ffxQuery");
    p_dispatch = (PfnFfxDispatch)(void *)GetProcAddress(ld, "ffxDispatch");
    if (!p_create || !p_destroy || !p_configure || !p_query || !p_dispatch) { LOG("FFX loader: entry points missing\n"); return false; }
    ffxConfigureDescGlobalDebug gd{};
    gd.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG;
    gd.fpMessage = ffx_message;
    gd.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
    p_configure(nullptr, &gd.header);
    // versions FFX offers on this GPU (after the unlocking)
    for (int k = 0; k < 3; k++) {
        if (!(k ? want_fg : want_aa)) continue;
        uint64_t cnt = 8, ids[8];
        const char *names[8];
        ffxQueryDescGetVersions q{};
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q.createDescType = k == 2 ? FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12
                         : k ? FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION : FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = dev;
        q.outputCount = &cnt;
        q.versionIds = ids;
        q.versionNames = names;
        if (p_query(nullptr, &q.header) != FFX_API_RETURN_OK) cnt = 0;
        char list[256] = "";
        for (uint64_t i = 0; i < cnt && i < 8; i++) {
            strncat(list, names[i], sizeof list - strlen(list) - 3);
            if (i + 1 < cnt) strcat(list, ", ");
        }
        LOG("FSR %s versions here: %s\n", k == 2 ? "frame generation swapchain" : k ? "frame generation" : "upscaler",
            cnt ? list : "none");
        if (g_prefer3) {
            uint64_t &ov = k == 2 ? ov_sc : k ? ov_fg : ov_up;
            for (uint64_t i = 0; i < cnt && i < 8; i++)
                if (names[i] && names[i][0] == '3' && names[i][1] == '.') { ov = ids[i]; break; }
            if (!ov && cnt) LOG("FSR 3.1 not offered for the %s: FFX picks\n", k == 2 ? "FG swapchain" : k ? "frame generation" : "upscaler");
        }
        if (!cnt && k < 2) { if (k) want_fg = false; else want_aa = false; }
    }
    g_aa = want_aa;
    g_fg = want_fg;
    return g_aa || g_fg;
}

bool aa_available() { return g_aa; }
bool fg_available() { return g_fg; }
bool fg_active() { return fg_ctx != nullptr; }

IDXGISwapChain4 *create_swapchain(IDXGIFactory *factory, ID3D12CommandQueue *queue, HWND hwnd, DXGI_SWAP_CHAIN_DESC1 *desc) {
    if (!g_fg) return nullptr;
    IDXGISwapChain4 *swap = nullptr;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 d{};
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    d.swapchain = &swap;
    d.hwnd = hwnd;
    d.desc = desc;
    d.fullscreenDesc = nullptr;
    d.dxgiFactory = factory;
    d.gameQueue = queue;
    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 v{};
    v.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
    v.version = FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
    d.header.pNext = &v.header;
    ffxOverrideVersion ov{};
    chain_override(&d.header, &ov, ov_sc);
    const ffxReturnCode_t rc = p_create(&sc_ctx, &d.header, nullptr);
    if (rc != FFX_API_RETURN_OK || !swap) {
        LOG("FSR frame generation swapchain failed: %u\n", rc);
        sc_ctx = nullptr;
        g_fg = false;
        return nullptr;
    }
    LOG("FSR frame generation swapchain %s\n", provider_name(&sc_ctx));
    g_swap = swap;
    return swap;
}

namespace {
ffxReturnCode_t create_upscaler(ffxContext *ctx, UINT w, UINT h, UINT rw = 0, UINT rh = 0) {
    ffxCreateBackendDX12Desc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    be.device = g_dev;
    ffxCreateContextDescUpscaleVersion v{};
    v.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    v.version = FFX_UPSCALER_VERSION;
    be.header.pNext = &v.header;
    ffxCreateContextDescUpscale d{};
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    d.header.pNext = &be.header;
    d.flags = FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
    d.maxRenderSize = {rw ? rw : w, rh ? rh : h};
    d.maxUpscaleSize = {w, h};
    d.fpMessage = ffx_message;
    ffxOverrideVersion ov{};
    chain_override(&d.header, &ov, ov_up);
    return p_create(ctx, &d.header, nullptr);
}
ffxReturnCode_t create_framegen(ffxContext *ctx, UINT w, UINT h, UINT rw = 0, UINT rh = 0,
                                DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM) {
    ffxCreateBackendDX12Desc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    be.device = g_dev;
    ffxCreateContextDescFrameGenerationVersion v{};
    v.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    v.version = FFX_FRAMEGENERATION_VERSION;
    be.header.pNext = &v.header;
    ffxCreateContextDescFrameGeneration d{};
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    d.header.pNext = &be.header;
    d.flags = 0;
    d.displaySize = {w, h};
    d.maxRenderSize = {rw ? rw : w, rh ? rh : h};
    d.backBufferFormat = fmt == DXGI_FORMAT_B8G8R8A8_UNORM ? FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM
                                                           : FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    ffxOverrideVersion ov{};
    chain_override(&d.header, &ov, ov_fg);
    return p_create(ctx, &d.header, nullptr);
}
}  // namespace

// The first ML frame generation context on an NVIDIA GPU took 38 s (the driver compiles its shaders; 0.7 s once they
// are in its cache): made and dropped here, on the device thread, while OpenGL still presents, so the game never waits
// for it in create().
void warm_up() {
    const DWORD t0 = GetTickCount();
    ffxContext c = nullptr;
    if (g_aa && create_upscaler(&c, 1920, 1080) == FFX_API_RETURN_OK) p_destroy(&c, nullptr);
    c = nullptr;
    if (g_fg && create_framegen(&c, 1920, 1080) == FFX_API_RETURN_OK) p_destroy(&c, nullptr);
    LOG("FSR: contexts warmed up in %lu ms\n", GetTickCount() - t0);
}

bool create(UINT w, UINT h) { return create(w, h, w, h, DXGI_FORMAT_R8G8B8A8_UNORM); }

bool create(UINT rw, UINT rh, UINT w, UINT h, DXGI_FORMAT fmt) {
    ctx_w = w;
    ctx_h = h;
    ctx_rw = rw;
    ctx_rh = rh;
    reset_next = true;
    const DWORD t0 = GetTickCount();
    if (g_aa && !up_ctx) {
        const ffxReturnCode_t rc = create_upscaler(&up_ctx, w, h, rw, rh);
        if (rc != FFX_API_RETURN_OK) { LOG("FSR upscaler context failed: %u\n", rc); up_ctx = nullptr; g_aa = false; }
        else {
            const char *v_name = provider_name(&up_ctx);
            const char *model = providers[P_INT8].verdict == 1 ? " (INT8)" : providers[P_INT8_LITE].verdict == 1 ? " (INT8 Lite)" : "";
            snprintf(aa_label, sizeof aa_label, "FSR %s%s", v_name, v_name[0] == '4' ? model : "");
        }
    }
    if (g_fg && sc_ctx && !fg_ctx) {
        const ffxReturnCode_t rc = create_framegen(&fg_ctx, w, h, rw, rh, fmt);
        if (rc != FFX_API_RETURN_OK) { LOG("FSR frame generation context failed: %u\n", rc); fg_ctx = nullptr; }
        else snprintf(fg_label, sizeof fg_label, "FSR FG %s", provider_name(&fg_ctx));
    }
    LOG("FSR: contexts for %ux%u -> %ux%u in %lu ms\n", rw, rh, w, h, GetTickCount() - t0);
    return true;
}

void destroy() {
    if (fg_ctx) {
        if (g_swap) configure_fg(g_swap, false);  // waits for the proxy's presents that use the context
        p_destroy(&fg_ctx, nullptr);
        fg_ctx = nullptr;
    }
    if (up_ctx) { p_destroy(&up_ctx, nullptr); up_ctx = nullptr; }
}

bool upscale(ID3D12GraphicsCommandList *cl, ID3D12Resource *color, ID3D12Resource *depth, ID3D12Resource *mvec,
             ID3D12Resource *out, UINT w, UINT h, float dt_ms) {
    return upscale(cl, color, depth, mvec, out, w, h, w, h, dt_ms);
}

bool upscale(ID3D12GraphicsCommandList *cl, ID3D12Resource *color, ID3D12Resource *depth, ID3D12Resource *mvec,
             ID3D12Resource *out, UINT rw, UINT rh, UINT w, UINT h, float dt_ms) {
    if (!up_ctx) return false;
    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = cl;
    d.color = ffxApiGetResourceDX12(color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.depth = ffxApiGetResourceDX12(depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.motionVectors = ffxApiGetResourceDX12(mvec, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.output = ffxApiGetResourceDX12(out, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    d.jitterOffset = {0, 0};
    d.motionVectorScale = {1, 1};
    d.renderSize = {rw, rh};
    d.upscaleSize = {w, h};
    d.enableSharpening = false;
    d.frameTimeDelta = dt_ms;
    d.preExposure = 1.0f;
    d.reset = reset_next;
    d.cameraNear = 0.1f;
    d.cameraFar = 1000.0f;
    d.cameraFovAngleVertical = 1.0f;
    d.viewSpaceToMetersFactor = 1.0f;
    d.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
    const ffxReturnCode_t rc = p_dispatch(&up_ctx, &d.header);
    if (rc != FFX_API_RETURN_OK) { static int n; if (n++ < 5) LOG("FSR upscale dispatch failed: %u\n", rc); return false; }
    reset_next = false;
    return true;
}

void frame(ID3D12GraphicsCommandList *cl, IDXGISwapChain4 *swap, ID3D12Resource *depth, ID3D12Resource *mvec, UINT w, UINT h,
           bool fg_enabled, float dt_ms) {
    if (!fg_ctx) return;
    frame_id++;
    configure_fg(swap, fg_enabled);
    if (!fg_enabled) return;
    // ML frame generation needs this order every frame: configure, prepare, frame generation (the proxy, at Present)
    ffxDispatchDescFrameGenerationPrepareV2 p{};
    p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    p.frameID = frame_id;
    p.flags = 0;
    p.commandList = cl;
    p.renderSize = {w, h};
    p.jitterOffset = {0, 0};
    p.motionVectorScale = {1, 1};
    p.frameTimeDelta = dt_ms;
    p.reset = false;
    p.cameraNear = 0.1f;
    p.cameraFar = 1000.0f;
    p.cameraFovAngleVertical = 1.0f;
    p.viewSpaceToMetersFactor = 1.0f;
    p.depth = ffxApiGetResourceDX12(depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    p.motionVectors = ffxApiGetResourceDX12(mvec, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    const float up[3] = {0, 1, 0}, right[3] = {1, 0, 0}, fwd[3] = {0, 0, 1};
    memcpy(p.cameraUp, up, sizeof up);
    memcpy(p.cameraRight, right, sizeof right);
    memcpy(p.cameraForward, fwd, sizeof fwd);
    const ffxReturnCode_t rc = p_dispatch(&fg_ctx, &p.header);
    if (rc != FFX_API_RETURN_OK) { static int n; if (n++ < 5) LOG("FSR FG prepare failed: %u\n", rc); }
}

void shutdown(IDXGISwapChain4 *swap) {
    destroy();
    if (sc_ctx) { p_destroy(&sc_ctx, nullptr); sc_ctx = nullptr; }
    (void)swap;
    g_swap = nullptr;
}

const char *aa_name() { return aa_label; }
const char *fg_name() { return fg_label; }
}  // namespace kfsr
