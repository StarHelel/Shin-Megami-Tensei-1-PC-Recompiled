// [KONGO] T072: AMD FSR 4 Upscaling (native AA) and AMD FSR Frame Generation for the DirectX 12 presentation path
// (kongo_d3d12.cpp). See kongo_fsr.cpp.
#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>

namespace kfsr {
// Device thread: loads the FidelityFX DLLs next to the exe. On a GPU that is not AMD (vendor id) it unlocks the FSR 4
// INT8 model, and the ML frame generation, by their support checks (unofficial, as OptiScaler does).
bool load(ID3D12Device *dev, unsigned vendor_id, bool want_aa, bool want_fg);
// [KONGO] T075: before load(): pick the FSR 3.1.x providers (upscaler, frame generation and its swapchain) through
// FFX's version override even where FFX would pick FSR 4 / ML frame generation (AMD RDNA 3/4), as on the Xbox One X.
void prefer_fsr3(bool on);
bool aa_available();
bool fg_available();
bool fg_active();  // the frame generation context exists (after create)
// The swapchain through the FSR Frame Generation proxy (only when fg_available()); nullptr on failure.
IDXGISwapChain4 *create_swapchain(IDXGIFactory *factory, ID3D12CommandQueue *queue, HWND hwnd, DXGI_SWAP_CHAIN_DESC1 *desc);
// Size-dependent contexts (upscaler, frame generation); destroy() waits for the proxy's pending presents first.
bool create(UINT w, UINT h);
// [KONGO] T075: render size (upscaler input, depth/motion) apart from the output (display) size, and the swapchain's
// back buffer format (frame generation): FSR Quality on the native D3D12 renderer, whose swapchain is B8G8R8A8.
bool create(UINT render_w, UINT render_h, UINT out_w, UINT out_h, DXGI_FORMAT back_buffer_format);
void warm_up();  // device thread, after load(): the first context creations are slow (driver shader compiles)
void destroy();
// Native AA colour -> out (both w x h; colour in NON_PIXEL_SHADER_RESOURCE, out in UNORDERED_ACCESS).
bool upscale(ID3D12GraphicsCommandList *cl, ID3D12Resource *color, ID3D12Resource *depth, ID3D12Resource *mvec,
             ID3D12Resource *out, UINT w, UINT h, float dt_ms);
// [KONGO] T075: colour/depth/motion render_w x render_h -> out out_w x out_h (Quality: render = out / 1.5).
bool upscale(ID3D12GraphicsCommandList *cl, ID3D12Resource *color, ID3D12Resource *depth, ID3D12Resource *mvec,
             ID3D12Resource *out, UINT render_w, UINT render_h, UINT out_w, UINT out_h, float dt_ms);
// Every presented frame, before Present: frame generation configure (+ prepare when on).
void frame(ID3D12GraphicsCommandList *cl, IDXGISwapChain4 *swap, ID3D12Resource *depth, ID3D12Resource *mvec, UINT w, UINT h,
           bool fg_enabled, float dt_ms);
void shutdown(IDXGISwapChain4 *swap);
const char *aa_name();  // e.g. "FSR 4.1.2 (INT8)"
const char *fg_name();  // e.g. "FSR FG 4.0.2"
}  // namespace kfsr
