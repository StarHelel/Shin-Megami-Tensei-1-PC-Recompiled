// T075 phase 4: UWP probe. Proves the whole UWP path with the toolchain the port will use (clang-cl, MSVC ABI,
// store CRT, WindowsApp.lib) before the SDL3-for-UWP layer is written:
//   CoreWindow (CoreApplication::Run) -> D3D12 device at FL 11.0 + swap chain for the CoreWindow -> clears;
//   Windows.Gaming.Input gamepads (A = green, B = red); XAudio2 (a short quiet tone);
//   the package folder (read) and LocalState (write: probe.log). Quits by itself after 20 s.
#include <windows.h>
#include <unknwn.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <xaudio2.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.UI.Core.h>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::Gaming::Input;
using namespace winrt::Windows::UI::Core;

static FILE *g_log;
static void logf(const char *fmt, ...) {
    if (!g_log) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
}

struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    CoreWindow m_window{nullptr};

    IFrameworkView CreateView() { return *this; }
    void Initialize(CoreApplicationView const &) {}
    void Load(hstring const &) {}
    void Uninitialize() {}
    void SetWindow(CoreWindow const &w) { m_window = w; }

    void Run() {
        const std::wstring local(Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str());
        const std::wstring pkg(Windows::ApplicationModel::Package::Current().InstalledLocation().Path().c_str());
        _wfopen_s(&g_log, (local + L"\\probe.log").c_str(), L"w");
        logf("LocalState: %ls", local.c_str());
        logf("package: %ls", pkg.c_str());
        FILE *f = nullptr;
        _wfopen_s(&f, (pkg + L"\\AppxManifest.xml").c_str(), L"rb");
        logf("read from package: %s", f ? "ok" : "FAILED");
        if (f) fclose(f);

        m_window.Activate();

        // ---- D3D12 + swap chain for the CoreWindow
        com_ptr<IDXGIFactory4> fac;
        check_hresult(CreateDXGIFactory2(0, IID_PPV_ARGS(fac.put())));
        com_ptr<IDXGIAdapter1> ad;
        com_ptr<ID3D12Device> dev;
        for (UINT i = 0; fac->EnumAdapters1(i, ad.put()) != DXGI_ERROR_NOT_FOUND; i++, ad = nullptr) {
            DXGI_ADAPTER_DESC1 d;
            ad->GetDesc1(&d);
            if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(ad.get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(dev.put())))) {
                logf("d3d12: %ls (FL 11.0 device)", d.Description);
                break;
            }
        }
        if (!dev) { logf("d3d12: no device"); CoreApplication::Exit(); return; }
        D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_6_0};
        dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm);
        logf("d3d12: shader model %x", sm.HighestShaderModel);
        com_ptr<ID3D12CommandQueue> q;
        D3D12_COMMAND_QUEUE_DESC qd{};
        check_hresult(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(q.put())));
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Scaling = DXGI_SCALING_STRETCH;
        com_ptr<IDXGISwapChain1> sc1;
        HRESULT hr = fac->CreateSwapChainForCoreWindow(q.get(), winrt::get_unknown(m_window), &sd, nullptr, sc1.put());
        logf("swap chain for CoreWindow: hr=0x%08lx", (unsigned long)hr);
        if (FAILED(hr)) { CoreApplication::Exit(); return; }
        auto sc = sc1.as<IDXGISwapChain3>();
        sc->GetDesc1(&sd);
        logf("swap chain: %ux%u", sd.Width, sd.Height);
        com_ptr<ID3D12DescriptorHeap> rtvh;
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2};
        check_hresult(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(rtvh.put())));
        const UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        com_ptr<ID3D12Resource> bb[2];
        for (UINT i = 0; i < 2; i++) {
            check_hresult(sc->GetBuffer(i, IID_PPV_ARGS(bb[i].put())));
            D3D12_CPU_DESCRIPTOR_HANDLE h = rtvh->GetCPUDescriptorHandleForHeapStart();
            h.ptr += i * inc;
            dev->CreateRenderTargetView(bb[i].get(), nullptr, h);
        }
        com_ptr<ID3D12CommandAllocator> ca;
        check_hresult(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(ca.put())));
        com_ptr<ID3D12GraphicsCommandList> cl;
        check_hresult(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ca.get(), nullptr, IID_PPV_ARGS(cl.put())));
        cl->Close();
        com_ptr<ID3D12Fence> fence;
        check_hresult(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.put())));
        UINT64 fv = 0;
        HANDLE ev = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS);

        // ---- XAudio2: 0.4 s of a quiet 440 Hz tone
        com_ptr<IXAudio2> xa;
        IXAudio2MasteringVoice *mv = nullptr;
        IXAudio2SourceVoice *sv = nullptr;
        std::vector<short> tone(48000 * 2 / 5);
        hr = XAudio2Create(xa.put(), 0, XAUDIO2_DEFAULT_PROCESSOR);
        if (SUCCEEDED(hr)) hr = xa->CreateMasteringVoice(&mv);
        if (SUCCEEDED(hr)) {
            WAVEFORMATEX wf{WAVE_FORMAT_PCM, 1, 48000, 96000, 2, 16, 0};
            for (size_t i = 0; i < tone.size(); i++) tone[i] = (short)(1000 * sin(i * 2 * 3.14159265 * 440 / 48000));
            hr = xa->CreateSourceVoice(&sv, &wf);
            XAUDIO2_BUFFER b{};
            b.AudioBytes = (UINT32)(tone.size() * 2);
            b.pAudioData = (const BYTE *)tone.data();
            b.Flags = XAUDIO2_END_OF_STREAM;
            if (SUCCEEDED(hr)) hr = sv->SubmitSourceBuffer(&b);
            if (SUCCEEDED(hr)) hr = sv->Start();
        }
        logf("xaudio2: hr=0x%08lx", (unsigned long)hr);

        // ---- loop: events, gamepads, clear + present
        const ULONGLONG t0 = GetTickCount64();
        unsigned frames = 0, pads_max = 0, presses = 0;
        bool was_down = false;
        while (GetTickCount64() - t0 < 20000) {
            m_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            auto pads = Gamepad::Gamepads();
            if (pads.Size() > pads_max) pads_max = pads.Size();
            float col[4] = {0.05f, 0.05f, 0.25f + 0.2f * (float)sin(frames * 0.05), 1};
            bool down = false;
            if (pads.Size()) {
                const GamepadReading r = pads.GetAt(0).GetCurrentReading();
                if ((r.Buttons & GamepadButtons::A) == GamepadButtons::A) { col[0] = 0; col[1] = 0.7f; col[2] = 0; down = true; }
                if ((r.Buttons & GamepadButtons::B) == GamepadButtons::B) { col[0] = 0.7f; col[1] = 0; col[2] = 0; down = true; }
            }
            if (down && !was_down) presses++;
            was_down = down;
            const UINT i = sc->GetCurrentBackBufferIndex();
            ca->Reset();
            cl->Reset(ca.get(), nullptr);
            D3D12_RESOURCE_BARRIER br{};
            br.Transition.pResource = bb[i].get();
            br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            br.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            br.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            cl->ResourceBarrier(1, &br);
            D3D12_CPU_DESCRIPTOR_HANDLE h = rtvh->GetCPUDescriptorHandleForHeapStart();
            h.ptr += i * inc;
            cl->ClearRenderTargetView(h, col, 0, nullptr);
            std::swap(br.Transition.StateBefore, br.Transition.StateAfter);
            cl->ResourceBarrier(1, &br);
            cl->Close();
            ID3D12CommandList *l[] = {cl.get()};
            q->ExecuteCommandLists(1, l);
            sc->Present(1, 0);
            q->Signal(fence.get(), ++fv);
            fence->SetEventOnCompletion(fv, ev);
            WaitForSingleObject(ev, INFINITE);
            frames++;
        }
        logf("frames: %u in 20 s (%.1f fps)", frames, frames / 20.0);
        logf("gamepads: %u connected, %u A/B presses", pads_max, presses);
        if (sv) sv->DestroyVoice();
        if (mv) mv->DestroyVoice();
        logf("done");
        fclose(g_log);
        CloseHandle(ev);
        CoreApplication::Exit();
    }
};

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    init_apartment();
    CoreApplication::Run(make<App>());
    return 0;
}
