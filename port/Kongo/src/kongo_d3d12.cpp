// [KONGO] T050: DirectX 12 presentation with NVIDIA DLAA (preset K) and DLSS Frame Generation 2x, through Streamline 2.x
// (C:\DLSS; sl.interposer.dll, sl.common.dll, sl.dlss.dll, sl.dlss_g.dll, sl.reflex.dll, sl.pcl.dll, nvngx_dlss.dll and
// nvngx_dlssg.dll next to the exe, loaded at run time).
//
// PSXRecomp keeps drawing with OpenGL (the HD texture pack lives there). At the one swap of the GL renderer
// (gl_window_swap, patched by tools/upstream/patch_d3d12_present.py) the finished window image is copied, flipped, into a
// texture that D3D12 owns and GL imports (GL_EXT_memory_object_win32); D3D12 then runs DLAA on it and presents it through
// a DXGI flip swapchain on the same window. Streamline's swapchain proxy adds the generated frame (DLSS-G), paced by Reflex.
// The PS1 has no depth buffer and the renderer no motion vectors: both are tagged as constant (far depth, zero motion);
// DLSS-G then works from its optical flow.
//
// The D3D12 work and the (V-Sync) Present run on their own thread. The emulation thread only copies the finished GL
// image into the shared texture and hands it over, never waiting for the screen: presenting on it, V-Sync with frame
// generation (each real frame held for two refreshes of a 60 Hz screen) and the runtime's own 59.94 Hz pacer fought,
// the game ran at ~57.7 VBlanks per second instead of 59.94 and the audio stuttered (user report and measurement,
// 2026-12-07; 60.0 with V-Sync off). If the thread is still busy when a newer image comes, the older one is dropped.
//
// Turned on by KONGO_PRESENT=d3d12 (the launcher sets it, with KONGO_VSYNC). KONGO_DLSS=off and KONGO_FG=off turn the two features
// off one at a time. KONGO_REFLEX = off | on (default) | boost picks NVIDIA Reflex Low Latency (+ Boost: the GPU keeps its
// clocks up); frame generation always needs Reflex, so with FG "off" becomes "on". Anything missing (no DLLs, no RTX GPU, no GL interop) -> logged once, GL keeps presenting as before.
// T072: KONGO_UPSCALER=fsr uses AMD FSR 4 (native AA) and FSR Frame Generation instead (kongo_fsr.cpp; Streamline is not
// loaded, so no Reflex); KONGO_DLSS=off / KONGO_FG=off then turn FSR's AA / frame generation off.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <GL/gl.h>
#include <SDL3/SDL.h>

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h>
#include <sl_reflex.h>
#include <sl_pcl.h>

#include "kongo_fsr.h"

extern "C" int (*psx_present_override)(void *sdl_window);  // gpu_gl_renderer.c (patched)
extern "C" uint64_t psx_get_cycle_count(void);              // guest CPU cycles (psx_cycles.h)
extern "C" uint32_t g_psx_vblank_cycles;                    // guest cycles per VBlank (psx_video_timing.h)
extern "C" volatile uint32_t g_kongo_display_flips;         // the game's display flips (gpu.c, patched)
extern "C" volatile uint32_t g_kongo_fmv_hd_changes;        // new HD movie pictures (gpu_fmv_hd.c, patched)

// stderr, and KONGO_D3D12_LOG=<file> (the test scripts don't capture stderr); kongo_fsr.cpp logs through it too
void kongo_d3d12_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG kongo_d3d12_log
void kongo_d3d12_log(const char *fmt, ...) {
    static FILE *f = nullptr;
    static bool opened;
    if (!opened) {
        opened = true;
        const char *p = getenv("KONGO_D3D12_LOG");
        if (p && *p) f = fopen(p, "w");
    }
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[d3d12] %s", buf);
    if (f) { fprintf(f, "%s", buf); fflush(f); }
}

// ---- GL entry points (GL_EXT_memory_object, framebuffer objects) ----
typedef unsigned long long GLuint64;
typedef void (APIENTRY *PFN_CreateMemoryObjects)(GLsizei, GLuint *);
typedef void (APIENTRY *PFN_DeleteMemoryObjects)(GLsizei, const GLuint *);
typedef void (APIENTRY *PFN_MemoryObjectParameteriv)(GLuint, GLenum, const GLint *);
typedef void (APIENTRY *PFN_ImportMemoryWin32Handle)(GLuint, GLuint64, GLenum, void *);
typedef void (APIENTRY *PFN_TexStorageMem2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint, GLuint64);
typedef void (APIENTRY *PFN_GenFramebuffers)(GLsizei, GLuint *);
typedef void (APIENTRY *PFN_DeleteFramebuffers)(GLsizei, const GLuint *);
typedef void (APIENTRY *PFN_BindFramebuffer)(GLenum, GLuint);
typedef void (APIENTRY *PFN_FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef GLenum (APIENTRY *PFN_CheckFramebufferStatus)(GLenum);
typedef void (APIENTRY *PFN_BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static PFN_CreateMemoryObjects glCreateMemoryObjectsEXT_;
static PFN_DeleteMemoryObjects glDeleteMemoryObjectsEXT_;
static PFN_MemoryObjectParameteriv glMemoryObjectParameterivEXT_;
static PFN_ImportMemoryWin32Handle glImportMemoryWin32HandleEXT_;
static PFN_TexStorageMem2D glTexStorageMem2DEXT_;
static PFN_GenFramebuffers glGenFramebuffers_;
static PFN_DeleteFramebuffers glDeleteFramebuffers_;
static PFN_BindFramebuffer glBindFramebuffer_;
static PFN_FramebufferTexture2D glFramebufferTexture2D_;
static PFN_CheckFramebufferStatus glCheckFramebufferStatus_;
static PFN_BlitFramebuffer glBlitFramebuffer_;
#define K_GL_READ_FRAMEBUFFER 0x8CA8
#define K_GL_DRAW_FRAMEBUFFER 0x8CA9
#define K_GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define K_GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define K_GL_COLOR_ATTACHMENT0 0x8CE0
#define K_GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define K_GL_RGBA8 0x8058
#define K_GL_HANDLE_TYPE_D3D12_RESOURCE_EXT 0x958A
#define K_GL_DEDICATED_MEMORY_OBJECT_EXT 0x9581

// ---- Streamline ----
static HMODULE sl_mod;
static PFun_slInit *p_slInit;
static PFun_slShutdown *p_slShutdown;
static PFun_slSetD3DDevice *p_slSetD3DDevice;
static PFun_slUpgradeInterface *p_slUpgradeInterface;
static PFun_slIsFeatureSupported *p_slIsFeatureSupported;
static PFun_slIsFeatureLoaded *p_slIsFeatureLoaded;
static PFun_slGetFeatureFunction *p_slGetFeatureFunction;
static PFun_slGetNewFrameToken *p_slGetNewFrameToken;
static PFun_slSetConstants *p_slSetConstants;
static PFun_slSetTagForFrame *p_slSetTagForFrame;
static PFun_slEvaluateFeature *p_slEvaluateFeature;
static PFun_slDLSSSetOptions *p_slDLSSSetOptions;
static PFun_slDLSSGSetOptions *p_slDLSSGSetOptions;
static PFun_slDLSSGGetState *p_slDLSSGGetState;
static PFun_slReflexSetOptions *p_slReflexSetOptions;
static PFun_slReflexSleep *p_slReflexSleep;
static bool reflex_ok;  // Reflex Low Latency on: slReflexSleep every presented frame
static PFun_slPCLSetMarker *p_slPCLSetMarker;
static bool sl_ok, dlss_ok, fg_ok, want_dlss, want_fg;
static bool fg_on = true;  // FG mode last set (turned off while the game itself runs at 60: see fg_policy)
static bool use_fsr;       // KONGO_UPSCALER=fsr: AMD FSR instead of DLSS (fg_ok then means FSR frame generation)
static bool fsr_aa;        // FSR native AA on
static IDXGISwapChain4 *fsr_swap;  // FSR frame generation's proxy swapchain (= swap; no reference of its own)

// ---- D3D12 ----
static const UINT kBuffers = 3;
static ID3D12Device *dev;                // native
static ID3D12Device *dev_proxy;          // Streamline's (command queue creation goes through it)
static ID3D12CommandQueue *queue;
static ID3D12CommandAllocator *alloc[kBuffers];
static ID3D12GraphicsCommandList *cl;
static ID3D12Fence *fence;
static UINT64 fence_value, frame_fence[kBuffers];
static HANDLE fence_event;
static IDXGIFactory4 *factory;           // Streamline's proxy
static IDXGIFactory4 *native_factory;    // (window association)
static IDXGISwapChain3 *swap;
static bool tearing, vsync;
static HWND hwnd;
static UINT sw_w, sw_h;                  // swapchain (= window client) size
static ID3D12Resource *shared_tex;       // GL writes the frame here
static HANDLE shared_handle;
static ID3D12Resource *color_tex, *out_tex, *depth_tex, *mvec_tex;
static ID3D12DescriptorHeap *rtv_heap;
static GLuint gl_mem, gl_tex, gl_fbo;
static uint32_t frame_index;
static bool failed;                      // a setup step failed: GL presents from now on

template <class T> static void release(T *&p) { if (p) { p->Release(); p = nullptr; } }

static void sl_log(sl::LogType type, const char *msg) {
    if (type != sl::LogType::eInfo) LOG("SL: %s", msg);
}

static bool env_off(const char *name) {
    const char *e = getenv(name);
    return e && (!strcmp(e, "0") || !_stricmp(e, "off"));
}

static bool load_gl(void) {
#define G(v, name) v = (decltype(v))SDL_GL_GetProcAddress(name)
    G(glCreateMemoryObjectsEXT_, "glCreateMemoryObjectsEXT");
    G(glDeleteMemoryObjectsEXT_, "glDeleteMemoryObjectsEXT");
    G(glMemoryObjectParameterivEXT_, "glMemoryObjectParameterivEXT");
    G(glImportMemoryWin32HandleEXT_, "glImportMemoryWin32HandleEXT");
    G(glTexStorageMem2DEXT_, "glTexStorageMem2DEXT");
    G(glGenFramebuffers_, "glGenFramebuffers");
    G(glDeleteFramebuffers_, "glDeleteFramebuffers");
    G(glBindFramebuffer_, "glBindFramebuffer");
    G(glFramebufferTexture2D_, "glFramebufferTexture2D");
    G(glCheckFramebufferStatus_, "glCheckFramebufferStatus");
    G(glBlitFramebuffer_, "glBlitFramebuffer");
#undef G
    if (!glCreateMemoryObjectsEXT_ || !glImportMemoryWin32HandleEXT_ || !glTexStorageMem2DEXT_ || !glMemoryObjectParameterivEXT_) {
        LOG("GL_EXT_memory_object_win32 missing: D3D12 presentation unavailable\n");
        return false;
    }
    return glGenFramebuffers_ && glBindFramebuffer_ && glFramebufferTexture2D_ && glBlitFramebuffer_ && glCheckFramebufferStatus_;
}

// Streamline before any D3D12 / DXGI call. Without it D3D12 still presents (no DLAA / FG).
static void load_streamline(void) {
    if (env_off("KONGO_DLSS") && env_off("KONGO_FG") && env_off("KONGO_REFLEX")) return;
    wchar_t dir[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
    while (n && dir[n - 1] != L'\\' && dir[n - 1] != L'/') n--;
    dir[n] = 0;
    wchar_t path[MAX_PATH + 32];
    swprintf(path, MAX_PATH + 32, L"%lssl.interposer.dll", dir);
    sl_mod = LoadLibraryW(path);
    if (!sl_mod) { LOG("sl.interposer.dll not found: no DLAA / frame generation\n"); return; }
#define GET(f) p_##f = (PFun_##f *)(void *)GetProcAddress(sl_mod, #f)
    GET(slInit); GET(slShutdown); GET(slSetD3DDevice); GET(slUpgradeInterface); GET(slIsFeatureSupported); GET(slIsFeatureLoaded);
    GET(slGetFeatureFunction); GET(slGetNewFrameToken); GET(slSetConstants); GET(slSetTagForFrame); GET(slEvaluateFeature);
#undef GET
    if (!p_slInit || !p_slSetD3DDevice || !p_slUpgradeInterface || !p_slGetFeatureFunction || !p_slEvaluateFeature) {
        LOG("sl.interposer.dll: entry points missing\n");
        return;
    }
    static const wchar_t *paths[1];
    paths[0] = dir;
    static sl::Feature features[] = {sl::kFeatureDLSS, sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = getenv("KONGO_SL_LOG") ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
    pref.logMessageCallback = sl_log;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = 4;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "kongo";
    pref.projectId = "c3e1a7d2-4b6f-4f0a-9e85-1d2c3b4a5f60";
    pref.renderAPI = sl::RenderAPI::eD3D12;
    sl::Result r = p_slInit(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk) { LOG("slInit failed: %d\n", (int)r); return; }
    sl_ok = true;
}

static bool sl_feature(sl::Feature f, const LUID &luid, const char *name) {
    bool loaded = false;
    if (p_slIsFeatureLoaded && (p_slIsFeatureLoaded(f, loaded) != sl::Result::eOk || !loaded)) {
        LOG("%s plugin not loaded\n", name);
        return false;
    }
    sl::AdapterInfo ai{};
    ai.deviceLUID = (uint8_t *)&luid;
    ai.deviceLUIDSizeInBytes = sizeof luid;
    sl::Result r = p_slIsFeatureSupported(f, ai);
    if (r != sl::Result::eOk) { LOG("%s not supported on this GPU / driver: %d\n", name, (int)r); return false; }
    return true;
}

template <class F> static bool sl_fn(sl::Feature f, const char *name, F *&out) {
    void *p = nullptr;
    if (p_slGetFeatureFunction(f, name, p) != sl::Result::eOk || !p) { LOG("%s missing\n", name); return false; }
    out = (F *)p;
    return true;
}

static ID3D12Resource *make_tex(DXGI_FORMAT fmt, UINT w, UINT h, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
                                D3D12_HEAP_FLAGS heap_flags = D3D12_HEAP_FLAG_NONE) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    d.Flags = flags;
    ID3D12Resource *r = nullptr;
    if (FAILED(dev->CreateCommittedResource(&hp, heap_flags, &d, state, nullptr, IID_PPV_ARGS(&r)))) return nullptr;
    return r;
}

static void wait_gpu(void) {
    if (!queue || !fence) return;
    const UINT64 v = ++fence_value;
    queue->Signal(fence, v);
    if (fence->GetCompletedValue() < v) {
        fence->SetEventOnCompletion(v, fence_event);
        WaitForSingleObject(fence_event, INFINITE);
    }
}

static void free_size_dependent(void) {
    if (gl_fbo) { glDeleteFramebuffers_(1, &gl_fbo); gl_fbo = 0; }
    if (gl_tex) { glDeleteTextures(1, &gl_tex); gl_tex = 0; }
    if (gl_mem) { glDeleteMemoryObjectsEXT_(1, &gl_mem); gl_mem = 0; }
    if (shared_handle) { CloseHandle(shared_handle); shared_handle = nullptr; }
    release(shared_tex); release(color_tex); release(out_tex); release(depth_tex); release(mvec_tex);
}

// Textures that follow the window size: the shared one (GL -> D3D12), DLAA's input / output, constant depth and motion.
static bool make_size_dependent(UINT w, UINT h) {
    shared_tex = make_tex(DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON,
                          D3D12_HEAP_FLAG_SHARED);
    color_tex = make_tex(DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    out_tex = make_tex(DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    depth_tex = make_tex(DXGI_FORMAT_R32_FLOAT, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    mvec_tex = make_tex(DXGI_FORMAT_R16G16_FLOAT, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!shared_tex || !color_tex || !out_tex || !depth_tex || !mvec_tex) { LOG("texture creation failed (%ux%u)\n", w, h); return false; }
    if (FAILED(dev->CreateSharedHandle(shared_tex, nullptr, GENERIC_ALL, nullptr, &shared_handle))) { LOG("CreateSharedHandle failed\n"); return false; }
    // depth = 1 (far), motion = 0, once (nothing writes them afterwards)
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    const UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv2 = rtv;
    rtv2.ptr += inc;
    dev->CreateRenderTargetView(depth_tex, nullptr, rtv);
    dev->CreateRenderTargetView(mvec_tex, nullptr, rtv2);
    alloc[0]->Reset();
    cl->Reset(alloc[0], nullptr);
    const float one[4] = {1, 1, 1, 1}, zero[4] = {0, 0, 0, 0};
    cl->ClearRenderTargetView(rtv, one, 0, nullptr);
    cl->ClearRenderTargetView(rtv2, zero, 0, nullptr);
    D3D12_RESOURCE_BARRIER b[2]{};
    for (int i = 0; i < 2; i++) {
        b[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[i].Transition.pResource = i ? mvec_tex : depth_tex;
        b[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b[i].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b[i].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }
    cl->ResourceBarrier(2, b);
    cl->Close();
    ID3D12CommandList *lists[] = {cl};
    queue->ExecuteCommandLists(1, lists);
    wait_gpu();
    // GL side: import the shared texture and attach it to a framebuffer
    const D3D12_RESOURCE_DESC desc = shared_tex->GetDesc();
    const D3D12_RESOURCE_ALLOCATION_INFO ai = dev->GetResourceAllocationInfo(0, 1, &desc);
    glCreateMemoryObjectsEXT_(1, &gl_mem);
    const GLint dedicated = GL_TRUE;
    glMemoryObjectParameterivEXT_(gl_mem, K_GL_DEDICATED_MEMORY_OBJECT_EXT, &dedicated);
    glImportMemoryWin32HandleEXT_(gl_mem, ai.SizeInBytes, K_GL_HANDLE_TYPE_D3D12_RESOURCE_EXT, shared_handle);
    GLint old_tex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_tex);
    glGenTextures(1, &gl_tex);
    glBindTexture(GL_TEXTURE_2D, gl_tex);
    glTexStorageMem2DEXT_(GL_TEXTURE_2D, 1, K_GL_RGBA8, (GLsizei)w, (GLsizei)h, gl_mem, 0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
    GLint old_draw = 0;
    glGetIntegerv(K_GL_DRAW_FRAMEBUFFER_BINDING, &old_draw);
    glGenFramebuffers_(1, &gl_fbo);
    glBindFramebuffer_(K_GL_DRAW_FRAMEBUFFER, gl_fbo);
    glFramebufferTexture2D_(K_GL_DRAW_FRAMEBUFFER, K_GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl_tex, 0);
    const GLenum st = glCheckFramebufferStatus_(K_GL_DRAW_FRAMEBUFFER);
    glBindFramebuffer_(K_GL_DRAW_FRAMEBUFFER, (GLuint)old_draw);
    const GLenum err = glGetError();
    if (st != K_GL_FRAMEBUFFER_COMPLETE || err != GL_NO_ERROR) { LOG("GL import failed (status 0x%x, error 0x%x)\n", st, err); return false; }
    return true;
}

static void set_fg_options(bool on) {
    if (!fg_ok || use_fsr) return;  // (FSR: given every frame, kfsr::frame)
    sl::DLSSGOptions o{};
    o.mode = on ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    o.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;  // (switched off/on by fg_policy without reallocating)
    o.numFramesToGenerate = 1;  // 2x
    o.numBackBuffers = kBuffers;
    o.mvecDepthWidth = o.colorWidth = sw_w;
    o.mvecDepthHeight = o.colorHeight = sw_h;
    o.colorBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    o.mvecBufferFormat = DXGI_FORMAT_R16G16_FLOAT;
    o.depthBufferFormat = DXGI_FORMAT_R32_FLOAT;
    sl::ViewportHandle vp(0);
    sl::Result r = p_slDLSSGSetOptions(vp, o);
    if (r != sl::Result::eOk) LOG("slDLSSGSetOptions failed: %d\n", (int)r);
}

// Streamline, the device and the queue: slow (Streamline loads its plugins and the DLSS models, ~3 s), so it runs on
// its own thread from program start; OpenGL presents until it is done (in the first present it stalled the game long
// enough for the runtime's freeze detector to write a 15 MB dump on every start).
static volatile LONG dev_state;  // 0 = loading, 1 = ready, -1 = failed
static bool init_device(void) {
    want_dlss = !env_off("KONGO_DLSS");
    want_fg = !env_off("KONGO_FG");
    {
        const char *u = getenv("KONGO_UPSCALER");
        use_fsr = u && !_stricmp(u, "fsr");
    }
    if (!use_fsr) load_streamline();
    native_factory = nullptr;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&native_factory)))) { LOG("CreateDXGIFactory2 failed\n"); return false; }
    IDXGIAdapter1 *adapter = nullptr;
    IDXGIFactory6 *f6 = nullptr;
    if (SUCCEEDED(native_factory->QueryInterface(IID_PPV_ARGS(&f6)))) {
        f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
        f6->Release();
    }
    if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev)))) {
        LOG("D3D12CreateDevice failed\n");
        release(adapter); release(native_factory);
        return false;
    }
    UINT vendor = 0;
    {
        DXGI_ADAPTER_DESC1 ad{};
        if (adapter) { adapter->GetDesc1(&ad); LOG("adapter: %ls\n", ad.Description); vendor = ad.VendorId; }
    }
    release(adapter);
    if (use_fsr && (want_dlss || want_fg) && kfsr::load(dev, vendor, want_dlss, want_fg)) {
        fsr_aa = kfsr::aa_available();
        fg_ok = kfsr::fg_available();
        kfsr::warm_up();
    }
    BOOL allow_tearing = FALSE;
    IDXGIFactory5 *f5 = nullptr;
    if (SUCCEEDED(native_factory->QueryInterface(IID_PPV_ARGS(&f5)))) {
        f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow_tearing, sizeof allow_tearing);
        f5->Release();
    }
    tearing = allow_tearing != FALSE;
    factory = native_factory;
    dev_proxy = dev;
    dev->AddRef();
    if (sl_ok) {
        if (p_slSetD3DDevice(dev) != sl::Result::eOk) { LOG("slSetD3DDevice failed\n"); sl_ok = false; }
    }
    if (sl_ok) {
        // the device (command queue creation) and the factory (swapchain) through Streamline's proxies
        void *p = dev_proxy;
        if (p_slUpgradeInterface(&p) == sl::Result::eOk) dev_proxy = (ID3D12Device *)p;
        p = factory;
        if (p_slUpgradeInterface(&p) == sl::Result::eOk) factory = (IDXGIFactory4 *)p;
        const LUID luid = dev->GetAdapterLuid();
        dlss_ok = want_dlss && sl_feature(sl::kFeatureDLSS, luid, "DLSS") && sl_fn(sl::kFeatureDLSS, "slDLSSSetOptions", p_slDLSSSetOptions);
        fg_ok = want_fg && sl_feature(sl::kFeatureDLSS_G, luid, "DLSS Frame Generation") &&
                sl_fn(sl::kFeatureDLSS_G, "slDLSSGSetOptions", p_slDLSSGSetOptions) &&
                sl_fn(sl::kFeatureDLSS_G, "slDLSSGGetState", p_slDLSSGGetState);
        const bool reflex = sl_feature(sl::kFeatureReflex, luid, "Reflex") &&
                            sl_fn(sl::kFeatureReflex, "slReflexSetOptions", p_slReflexSetOptions) &&
                            sl_fn(sl::kFeatureReflex, "slReflexSleep", p_slReflexSleep) &&
                            sl_fn(sl::kFeaturePCL, "slPCLSetMarker", p_slPCLSetMarker);
        if (fg_ok && !reflex) { LOG("frame generation needs Reflex: off\n"); fg_ok = false; }
        if (reflex) {
            const char *e = getenv("KONGO_REFLEX");
            sl::ReflexOptions ro{};
            ro.mode = e && !_stricmp(e, "boost") ? sl::ReflexMode::eLowLatencyWithBoost
                    : env_off("KONGO_REFLEX") && !fg_ok ? sl::ReflexMode::eOff : sl::ReflexMode::eLowLatency;
            if (env_off("KONGO_REFLEX") && fg_ok) LOG("Reflex off requested, but frame generation needs it: on\n");
            if (p_slReflexSetOptions(ro) != sl::Result::eOk) LOG("slReflexSetOptions failed\n");
            else {
                reflex_ok = ro.mode != sl::ReflexMode::eOff;
                LOG("Reflex: %s\n", !reflex_ok ? "off" : ro.mode == sl::ReflexMode::eLowLatency ? "on" : "on + boost");
            }
        }
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(dev_proxy->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) { LOG("CreateCommandQueue failed\n"); return false; }
    for (UINT i = 0; i < kBuffers; i++)
        if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc[i])))) return false;
    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0], nullptr, IID_PPV_ARGS(&cl)))) return false;
    cl->Close();
    if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
    fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2;
    if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv_heap)))) return false;
    return true;
}
static DWORD WINAPI device_thread(void *) {
    InterlockedExchange(&dev_state, init_device() ? 1 : -1);
    return 0;
}

// The swapchain and the textures, on the GL thread at the first present after the device is ready.
static bool init(SDL_Window *win) {
    hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    if (!hwnd || !load_gl()) return false;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win, &w, &h);
    sw_w = (UINT)(w > 0 ? w : 1);
    sw_h = (UINT)(h > 0 ? h : 1);
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = sw_w;
    sd.Height = sw_h;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kBuffers;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr = S_OK;
    if (use_fsr && fg_ok) {
        // FSR frame generation presents through its own proxy swapchain
        IDXGISwapChain4 *s4 = kfsr::create_swapchain(native_factory, queue, hwnd, &sd);
        if (s4) {
            hr = s4->QueryInterface(IID_PPV_ARGS(&swap));
            s4->Release();
            if (FAILED(hr)) return false;
            fsr_swap = s4;
        } else fg_ok = false;
    }
    if (!swap) {
        IDXGISwapChain1 *s1 = nullptr;
        hr = factory->CreateSwapChainForHwnd(queue, hwnd, &sd, nullptr, nullptr, &s1);
        if (FAILED(hr)) { LOG("CreateSwapChainForHwnd failed: 0x%08lx\n", (unsigned long)hr); return false; }
        hr = s1->QueryInterface(IID_PPV_ARGS(&swap));
        s1->Release();
        if (FAILED(hr)) return false;
    }
    native_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);  // SDL handles Alt+Enter
    if (!make_size_dependent(sw_w, sw_h)) return false;
    if (use_fsr) {
        kfsr::create(sw_w, sw_h);
        fsr_aa = kfsr::aa_available();
        fg_ok = fg_ok && kfsr::fg_active();
    }
    set_fg_options(fg_on);
    // V-Sync (KONGO_VSYNC, from the launcher; on by default). With FG only if this DLSS-G build supports it.
    vsync = !env_off("KONGO_VSYNC");
    if (vsync && fg_ok && !use_fsr) {
        sl::DLSSGState s{};
        sl::ViewportHandle vp(0);
        if (p_slDLSSGGetState(vp, s, nullptr) != sl::Result::eOk || s.bIsVsyncSupportAvailable != sl::Boolean::eTrue) {
            LOG("V-Sync not supported with frame generation here: off\n");
            vsync = false;
        }
    }
    if (use_fsr)
        LOG("presenting %ux%u through D3D12; AA %s, frame generation %s, V-Sync %s\n", sw_w, sw_h,
            fsr_aa ? kfsr::aa_name() : "off", fg_ok ? kfsr::fg_name() : "off", vsync ? "on" : "off");
    else
        LOG("presenting %ux%u through D3D12; DLAA %s, frame generation %s, V-Sync %s\n", sw_w, sw_h,
            dlss_ok ? "on (preset K)" : "off", fg_ok ? "2x" : "off", vsync ? "on" : "off");
    return true;
}

static bool fg_applied = true;  // FG mode last given to Streamline (present thread, or here with it idle)
static void resize(UINT w, UINT h) {
    set_fg_options(false);
    if (use_fsr) kfsr::destroy();  // (the FG proxy's pending presents first)
    wait_gpu();
    free_size_dependent();
    for (UINT i = 0; i < kBuffers; i++) frame_fence[i] = fence_value;
    HRESULT hr = swap->ResizeBuffers(kBuffers, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    if (FAILED(hr)) { LOG("ResizeBuffers failed: 0x%08lx\n", (unsigned long)hr); failed = true; return; }
    sw_w = w;
    sw_h = h;
    if (!make_size_dependent(w, h)) { failed = true; return; }
    if (use_fsr) {
        kfsr::create(w, h);
        fsr_aa = kfsr::aa_available();
        fg_ok = fg_ok && kfsr::fg_active();
    }
    set_fg_options(fg_applied);
    LOG("resized to %ux%u\n", w, h);
}

static void barrier(ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition.pResource = r;
    x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    x.Transition.StateBefore = a;
    x.Transition.StateAfter = b;
    cl->ResourceBarrier(1, &x);
}

static sl::Resource sl_res(ID3D12Resource *r, D3D12_RESOURCE_STATES state) {
    sl::Resource s(sl::ResourceType::eTex2d, r, (uint32_t)state);
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    s.width = (uint32_t)d.Width;
    s.height = d.Height;
    s.nativeFormat = (uint32_t)d.Format;
    s.mipLevels = 1;
    s.arrayLayers = 1;
    return s;
}

static void set_constants(const sl::FrameToken &token) {
    sl::Constants c{};
    const sl::float4x4 id = {sl::float4(1, 0, 0, 0), sl::float4(0, 1, 0, 0), sl::float4(0, 0, 1, 0), sl::float4(0, 0, 0, 1)};
    c.cameraViewToClip = c.clipToCameraView = c.clipToLensClip = c.clipToPrevClip = c.prevClipToClip = id;
    c.jitterOffset = sl::float2(0, 0);
    c.mvecScale = sl::float2(1, 1);
    c.cameraPinholeOffset = sl::float2(0, 0);
    c.cameraPos = sl::float3(0, 0, 0);
    c.cameraUp = sl::float3(0, 1, 0);
    c.cameraRight = sl::float3(1, 0, 0);
    c.cameraFwd = sl::float3(0, 0, 1);
    c.cameraNear = 0.1f;
    c.cameraFar = 1000.0f;
    c.cameraFOV = 1.0f;
    c.cameraAspectRatio = (float)sw_w / (float)sw_h;
    c.motionVectorsInvalidValue = 0;
    c.depthInverted = sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = sl::Boolean::eFalse;
    sl::ViewportHandle vp(0);
    p_slSetConstants(c, token, vp);
}

// Frame generation follows the game's own frame rate. The runtime presents every VBlank (60 per second) and repeats
// the image when the game draws at 30, so the rate comes from the game's display flips (GP1(05h) with a new address,
// counted by the patched gpu.c). SMT1 draws most scenes every 2nd VBlank (30 FPS) but some menus every VBlank (60).
//  - game at 30 (about half the VBlanks bring a new image): FG on, and the repeated VBlanks are not presented, so the
//    swapchain gets 30 real frames and FG puts one in between of each pair (60 on screen);
//  - game at 60: FG off (FG 2x would ask for 120 images per second, and with V-Sync on a 60 Hz screen that halved the
//    game: slow menus, user report 2026-12-07).
// Never two VBlanks skipped in a row, so a scene that draws without flipping keeps 30 updates per second.
// KONGO_FG_AUTO=off keeps FG always on (old behaviour); KONGO_D3D12_STATS=1 logs the rates every 2 s.
// Returns true when this VBlank's image is a repeat that FG replaces (not presented).
static bool fg_policy(void) {
    static uint32_t last_flips, last_fmv;
    static bool hist[16], skipped_last;
    static int hn;
    static uint64_t stat_t0, stat_cyc0;
    static uint32_t stat_vbl, stat_new, stat_pres;
    // A new image: the game flipped its display, or an HD movie (30 FPS over the game's 15) changed picture.
    const uint32_t flips = g_kongo_display_flips, fmv = g_kongo_fmv_hd_changes;
    const bool fresh = flips != last_flips || fmv != last_fmv;
    last_flips = flips;
    last_fmv = fmv;
    hist[hn++ % 16] = fresh;
    if (fg_ok && hn >= 16 && !env_off("KONGO_FG_AUTO")) {
        int n = 0;
        for (bool v : hist) n += v;
        const bool want = fg_on ? n <= 11 : n <= 9;  // 16 VBlanks: ~8 new at 30 FPS, 16 at 60
        if (want != fg_on) {
            fg_on = want;  // applied by the present thread (set_fg_options)
            LOG("frame generation %s (%d new images in 16 VBlanks)\n", fg_on ? "on" : "off", n);
        }
    }
    const bool skip = fg_ok && fg_on && !fresh && !skipped_last && !env_off("KONGO_FG_AUTO");
    skipped_last = skip;
    static int stats = -1;
    if (stats < 0) { const char *e = getenv("KONGO_D3D12_STATS"); stats = e && *e == '1'; }
    if (stats) {
        const uint64_t now = SDL_GetTicksNS(), cyc = psx_get_cycle_count();
        if (!stat_t0) { stat_t0 = now; stat_cyc0 = cyc; }
        stat_vbl++; stat_new += fresh; stat_pres += !skip;
        if (now - stat_t0 >= 2000000000ull) {
            const double sec = (now - stat_t0) / 1e9;
            LOG("stats: %.1f VBlanks/s presented by the runtime, %.1f new game images/s, %.1f sent to the swapchain/s, "
                "guest speed %.1f VBlanks/s (59.94 = full), FG %s\n", stat_vbl / sec, stat_new / sec, stat_pres / sec,
                g_psx_vblank_cycles ? (double)(cyc - stat_cyc0) / g_psx_vblank_cycles / sec : 0.0, fg_ok && fg_on ? "on" : "off");
            stat_t0 = now; stat_cyc0 = cyc; stat_vbl = stat_new = stat_pres = 0;
        }
    }
    return skip;
}

// Hand-over between the emulation thread (writes the shared texture) and the present thread.
enum { PT_IDLE, PT_WRITING, PT_POSTED, PT_TAKEN };  // TAKEN: the copy out of the shared texture is not done yet
static CRITICAL_SECTION pt_cs;
static CONDITION_VARIABLE pt_cv;
static HANDLE pt_thread;
static int pt_state = PT_IDLE;
static bool pt_busy, pt_quit, pt_fg;  // busy: a frame between take and Present; pt_fg: FG mode wanted for it

// Present thread: one frame. The shared texture is copied first and handed back at once.
static void present_frame(bool want_fg) {
    const UINT bi = swap->GetCurrentBackBufferIndex();
    if (fence->GetCompletedValue() < frame_fence[bi]) {
        fence->SetEventOnCompletion(frame_fence[bi], fence_event);
        WaitForSingleObject(fence_event, INFINITE);
    }
    alloc[bi]->Reset();
    cl->Reset(alloc[bi], nullptr);
    cl->CopyResource(color_tex, shared_tex);
    cl->Close();
    {
        ID3D12CommandList *lists[] = {cl};
        queue->ExecuteCommandLists(1, lists);
    }
    wait_gpu();  // copied: the emulation thread may write the shared texture again
    EnterCriticalSection(&pt_cs);
    pt_state = PT_IDLE;
    WakeAllConditionVariable(&pt_cv);
    LeaveCriticalSection(&pt_cs);
    // Switching FG costs tens of ms in Streamline: after the hand-back, so the game never waits for it.
    if (want_fg != fg_applied) { set_fg_options(want_fg); fg_applied = want_fg; }
    sl::FrameToken *token = nullptr;
    const bool sl_frame = sl_ok && p_slGetNewFrameToken && p_slGetNewFrameToken(token, &frame_index) == sl::Result::eOk && token;
    // Reflex: wait here, before the frame's work, so the GPU queue stays short (no-op when Reflex is off)
    if (sl_frame && reflex_ok && p_slReflexSleep) p_slReflexSleep(*token);
    if (sl_frame && p_slPCLSetMarker) {
        p_slPCLSetMarker(sl::PCLMarker::eSimulationStart, *token);
        p_slPCLSetMarker(sl::PCLMarker::eSimulationEnd, *token);
        p_slPCLSetMarker(sl::PCLMarker::eRenderSubmitStart, *token);
    }
    // D3D12: shared -> colour, DLAA colour -> out, out -> back buffer
    ID3D12Resource *back = nullptr;
    if (FAILED(swap->GetBuffer(bi, IID_PPV_ARGS(&back)))) { failed = true; return; }
    alloc[bi]->Reset();
    cl->Reset(alloc[bi], nullptr);
    barrier(color_tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    bool dlaa_done = false;
    float dt_ms = 16.7f;  // since the last presented frame (FSR)
    {
        static LARGE_INTEGER freq, last;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
        else dt_ms = (float)((now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart);
        last = now;
        if (dt_ms > 100.0f) dt_ms = 100.0f;
    }
    if (use_fsr && fsr_aa) dlaa_done = kfsr::upscale(cl, color_tex, depth_tex, mvec_tex, out_tex, sw_w, sw_h, dt_ms);
    if (sl_frame) {
        set_constants(*token);
        sl::ViewportHandle vp(0);
        sl::Resource rc = sl_res(color_tex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        sl::Resource rd = sl_res(depth_tex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        sl::Resource rm = sl_res(mvec_tex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        sl::Resource ro = sl_res(out_tex, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        sl::Extent ext{0, 0, sw_w, sw_h};
        sl::ResourceTag tags[] = {
            sl::ResourceTag(&rd, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &ext),
            sl::ResourceTag(&rm, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &ext),
            sl::ResourceTag(&rc, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent, &ext),
            sl::ResourceTag(&ro, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, &ext),
        };
        p_slSetTagForFrame(*token, vp, tags, dlss_ok ? 4 : 2, (sl::CommandBuffer *)cl);
        if (dlss_ok) {
            sl::DLSSOptions o{};
            o.mode = sl::DLSSMode::eDLAA;
            o.dlaaPreset = o.qualityPreset = o.balancedPreset = o.performancePreset = o.ultraPerformancePreset = sl::DLSSPreset::ePresetK;
            o.outputWidth = sw_w;
            o.outputHeight = sw_h;
            o.colorBuffersHDR = sl::Boolean::eFalse;
            if (p_slDLSSSetOptions(vp, o) == sl::Result::eOk) {
                const sl::BaseStructure *inputs[] = {&vp};
                sl::Result r = p_slEvaluateFeature(sl::kFeatureDLSS, *token, inputs, 1, (sl::CommandBuffer *)cl);
                if (r == sl::Result::eOk) dlaa_done = true;
                else { static int n; if (n++ < 5) LOG("DLAA evaluate failed: %d\n", (int)r); }
            }
        }
    }
    ID3D12Resource *src = dlaa_done ? out_tex : color_tex;
    const D3D12_RESOURCE_STATES src_state = dlaa_done ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    barrier(src, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
    cl->CopyResource(back, src);
    barrier(back, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    barrier(src, D3D12_RESOURCE_STATE_COPY_SOURCE, src_state);
    barrier(color_tex, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    if (use_fsr && fg_ok) kfsr::frame(cl, fsr_swap, depth_tex, mvec_tex, sw_w, sw_h, want_fg, dt_ms);
    cl->Close();
    back->Release();
    ID3D12CommandList *lists[] = {cl};
    queue->ExecuteCommandLists(1, lists);
    if (sl_frame && p_slPCLSetMarker) {
        p_slPCLSetMarker(sl::PCLMarker::eRenderSubmitEnd, *token);
        p_slPCLSetMarker(sl::PCLMarker::ePresentStart, *token);
    }
    // FG paces the generated frame itself (Present with interval 1 is supported when bIsVsyncSupportAvailable)
    const UINT sync = vsync ? 1 : 0;
    HRESULT hr = swap->Present(sync, (sync == 0 && tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (sl_frame && p_slPCLSetMarker) p_slPCLSetMarker(sl::PCLMarker::ePresentEnd, *token);
    queue->Signal(fence, ++fence_value);
    frame_fence[bi] = fence_value;
    frame_index++;
    if (FAILED(hr)) { static int n; if (n++ < 5) LOG("Present failed: 0x%08lx\n", (unsigned long)hr); }
    if (fg_ok && !use_fsr && (frame_index == 120 || frame_index % 1800 == 0)) {
        sl::DLSSGState s{};
        sl::ViewportHandle vp(0);
        if (p_slDLSSGGetState(vp, s, nullptr) == sl::Result::eOk)
            LOG("frame generation: status 0x%x, presented %u frames since last check, max %u generated\n", (unsigned)s.status,
                s.numFramesActuallyPresented, s.numFramesToGenerateMax);
    }
}

static DWORD WINAPI present_thread(void *) {
    for (;;) {
        EnterCriticalSection(&pt_cs);
        while (!pt_quit && pt_state != PT_POSTED) SleepConditionVariableCS(&pt_cv, &pt_cs, INFINITE);
        if (pt_quit) { LeaveCriticalSection(&pt_cs); break; }
        pt_state = PT_TAKEN;
        pt_busy = true;
        const bool want_fg = pt_fg;
        LeaveCriticalSection(&pt_cs);
        if (!failed) present_frame(want_fg);
        EnterCriticalSection(&pt_cs);
        if (pt_state == PT_TAKEN) pt_state = PT_IDLE;  // (a failure before the copy)
        pt_busy = false;
        WakeAllConditionVariable(&pt_cv);
        LeaveCriticalSection(&pt_cs);
    }
    return 0;
}

// Emulation thread, GL context current: called at every swap of the GL renderer.
static int present(void *sdl_window) {
    if (failed) return 0;
    SDL_Window *win = (SDL_Window *)sdl_window;
    if (!swap) {
        const LONG st = dev_state;
        if (st == 0) return 0;  // still loading: OpenGL presents this frame
        if (st < 0 || !init(win)) {
            failed = true;
            LOG("falling back to OpenGL presentation\n");
            return 0;
        }
        fg_applied = fg_on;
        InitializeCriticalSection(&pt_cs);
        InitializeConditionVariable(&pt_cv);
        pt_thread = CreateThread(nullptr, 0, present_thread, nullptr, 0, nullptr);
        if (!pt_thread) { failed = true; LOG("present thread failed: OpenGL presents\n"); return 0; }
    }
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    if (ww > 0 && wh > 0 && ((UINT)ww != sw_w || (UINT)wh != sw_h)) {
        EnterCriticalSection(&pt_cs);
        while (pt_busy || pt_state == PT_POSTED || pt_state == PT_TAKEN) {
            if (pt_state == PT_POSTED) { pt_state = PT_IDLE; continue; }  // drop it: the size changes
            SleepConditionVariableCS(&pt_cv, &pt_cs, INFINITE);
        }
        pt_state = PT_WRITING;  // the thread stays away while the textures are rebuilt
        LeaveCriticalSection(&pt_cs);
        resize((UINT)ww, (UINT)wh);
        EnterCriticalSection(&pt_cs);
        pt_state = PT_IDLE;
        LeaveCriticalSection(&pt_cs);
        if (failed) return 0;
    }
    if (fg_policy()) return 1;  // a repeated image: FG generates the frame in its place
    // Wait only while the present thread copies the previous image out of the shared texture (a GPU copy, short);
    // a posted image it has not taken yet is simply replaced by this newer one.
    EnterCriticalSection(&pt_cs);
    while (pt_state == PT_TAKEN) SleepConditionVariableCS(&pt_cv, &pt_cs, INFINITE);
    pt_state = PT_WRITING;
    LeaveCriticalSection(&pt_cs);
    // GL: the finished window image -> the shared texture (flipped: GL rows go bottom-up)
    GLint old_read = 0, old_draw = 0;
    glGetIntegerv(K_GL_READ_FRAMEBUFFER_BINDING, &old_read);
    glGetIntegerv(K_GL_DRAW_FRAMEBUFFER_BINDING, &old_draw);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer_(K_GL_READ_FRAMEBUFFER, 0);
    glBindFramebuffer_(K_GL_DRAW_FRAMEBUFFER, gl_fbo);
    glBlitFramebuffer_(0, 0, (GLint)sw_w, (GLint)sw_h, 0, (GLint)sw_h, (GLint)sw_w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer_(K_GL_READ_FRAMEBUFFER, (GLuint)old_read);
    glBindFramebuffer_(K_GL_DRAW_FRAMEBUFFER, (GLuint)old_draw);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glFinish();
    EnterCriticalSection(&pt_cs);
    pt_state = PT_POSTED;
    pt_fg = fg_on;
    WakeAllConditionVariable(&pt_cv);
    LeaveCriticalSection(&pt_cs);
    return 1;
}

static void shutdown_d3d12(void) {
    if (!swap) return;
    if (pt_thread) {
        EnterCriticalSection(&pt_cs);
        pt_quit = true;
        WakeAllConditionVariable(&pt_cv);
        LeaveCriticalSection(&pt_cs);
        WaitForSingleObject(pt_thread, 5000);
        CloseHandle(pt_thread);
        pt_thread = nullptr;
    }
    set_fg_options(false);
    if (use_fsr) kfsr::shutdown(fsr_swap);
    wait_gpu();
    if (sl_ok && p_slShutdown) p_slShutdown();
}

namespace {
struct Install {
    Install() {
        const char *e = getenv("KONGO_PRESENT");
        if (e && !_stricmp(e, "d3d12")) {
            psx_present_override = present;
            atexit(shutdown_d3d12);
            HANDLE t = CreateThread(nullptr, 0, device_thread, nullptr, 0, nullptr);
            if (t) CloseHandle(t);
            else dev_state = -1;
        }
    }
} install;
}
