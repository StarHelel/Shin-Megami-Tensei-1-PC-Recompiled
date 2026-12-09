// T075 phase 4, SDL3 for UWP: the one audio stream the runtime opens (psx_sdl_audio.cpp), over XAudio2.
// Pull model like SDL's: a feeder thread keeps BUFFERS buffers of CHUNK_FRAMES frames queued on the source voice and,
// when one finishes, asks the stream callback for more (the runtime's resampler/DRC writes it with
// SDL_PutAudioStreamData). Without a callback the stream plays what was put (push model). A short read is padded
// with silence (an underrun, as with SDL).
#include "sdl_uwp_internal.h"

#include <process.h>
#include <xaudio2.h>

#include <cstring>
#include <vector>

static const int BUFFERS = 3, CHUNK_FRAMES = 512;

struct SDL_AudioStream;

struct VoiceCb : IXAudio2VoiceCallback {
    HANDLE ev = nullptr;
    void STDMETHODCALLTYPE OnBufferEnd(void *) noexcept override { SetEvent(ev); }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) noexcept override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() noexcept override {}
    void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
    void STDMETHODCALLTYPE OnBufferStart(void *) noexcept override {}
    void STDMETHODCALLTYPE OnLoopEnd(void *) noexcept override {}
    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT) noexcept override {}
};

struct SDL_AudioStream {
    SDL_AudioSpec spec;
    SDL_AudioStreamCallback cb;
    void *ud;
    CRITICAL_SECTION lock;  // recursive: the callback runs inside it and calls SDL_PutAudioStreamData
    std::vector<Uint8> q;   // bytes put and not yet played
    IXAudio2SourceVoice *voice;
    VoiceCb vcb;
    HANDLE thread;
    volatile bool quit, paused;
    std::vector<Uint8> bufs[BUFFERS];
    int next;
    int frame_bytes;
};

extern "C" HRESULT kongo_uwp_xaudio2_create(IXAudio2 **out);  // sdl_uwp_xaudio.cpp

static IXAudio2 *s_xa;
static IXAudio2MasteringVoice *s_master;

static bool engine() {
    if (s_master) return true;
    HRESULT hr = kongo_uwp_xaudio2_create(&s_xa);
    if (SUCCEEDED(hr)) hr = s_xa->CreateMasteringVoice(&s_master);
    if (FAILED(hr)) return sdluwp::fail("XAudio2: 0x%08lx", (unsigned long)hr);
    return true;
}

static unsigned __stdcall feeder(void *p) {
    SDL_AudioStream *s = (SDL_AudioStream *)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const int need = CHUNK_FRAMES * s->frame_bytes;
    while (!s->quit) {
        WaitForSingleObject(s->vcb.ev, 5);
        if (s->quit) break;
        if (s->paused) continue;
        XAUDIO2_VOICE_STATE st;
        s->voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        for (UINT32 queued = st.BuffersQueued; queued < (UINT32)BUFFERS && !s->quit; queued++) {
            std::vector<Uint8> &b = s->bufs[s->next];
            s->next = (s->next + 1) % BUFFERS;
            EnterCriticalSection(&s->lock);
            if (s->cb && (int)s->q.size() < need)
                s->cb(s->ud, s, need - (int)s->q.size(), need);
            const int got = (int)s->q.size() < need ? (int)s->q.size() : need;
            memcpy(b.data(), s->q.data(), (size_t)got);
            s->q.erase(s->q.begin(), s->q.begin() + got);
            LeaveCriticalSection(&s->lock);
            if (got < need) memset(b.data() + got, 0, (size_t)(need - got));
            XAUDIO2_BUFFER xb{};
            xb.AudioBytes = (UINT32)need;
            xb.pAudioData = b.data();
            if (FAILED(s->voice->SubmitSourceBuffer(&xb))) break;
        }
    }
    return 0;
}

extern "C" {

SDL_AudioStream *SDLCALL SDL_OpenAudioDeviceStream(SDL_AudioDeviceID, const SDL_AudioSpec *spec,
                                                   SDL_AudioStreamCallback callback, void *userdata) {
    sdluwp_trace("sdl: OpenAudioDeviceStream\n");
    if (!spec || !engine()) return nullptr;
    const bool f32 = spec->format == SDL_AUDIO_F32LE;
    if (!f32 && spec->format != SDL_AUDIO_S16LE) { sdluwp::fail("UWP audio: format 0x%x", (unsigned)spec->format); return nullptr; }
    SDL_AudioStream *s = new SDL_AudioStream{};
    s->spec = *spec;
    s->cb = callback;
    s->ud = userdata;
    s->paused = true;  // as SDL: the device starts paused, the runtime resumes it
    s->frame_bytes = spec->channels * (f32 ? 4 : 2);
    InitializeCriticalSectionEx(&s->lock, 2000, 0);
    WAVEFORMATEX wf{};
    wf.wFormatTag = f32 ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
    wf.nChannels = (WORD)spec->channels;
    wf.nSamplesPerSec = (DWORD)spec->freq;
    wf.wBitsPerSample = (WORD)(f32 ? 32 : 16);
    wf.nBlockAlign = (WORD)s->frame_bytes;
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
    s->vcb.ev = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
    const HRESULT hr = s_xa->CreateSourceVoice(&s->voice, &wf, 0, XAUDIO2_DEFAULT_FREQ_RATIO, &s->vcb);
    if (FAILED(hr)) {
        CloseHandle(s->vcb.ev);
        DeleteCriticalSection(&s->lock);
        delete s;
        sdluwp::fail("XAudio2 source voice: 0x%08lx", (unsigned long)hr);
        return nullptr;
    }
    for (auto &b : s->bufs) b.resize((size_t)CHUNK_FRAMES * s->frame_bytes);
    s->thread = (HANDLE)_beginthreadex(nullptr, 0, feeder, s, 0, nullptr);
    return s;
}

SDL_AudioDeviceID SDLCALL SDL_GetAudioStreamDevice(SDL_AudioStream *s) { return s ? 2 : 0; }

bool SDLCALL SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) {
    if (!s) return false;
    s->paused = false;
    s->voice->Start(0);
    SetEvent(s->vcb.ev);
    return true;
}
bool SDLCALL SDL_PauseAudioStreamDevice(SDL_AudioStream *s) {
    if (!s) return false;
    s->paused = true;
    s->voice->Stop(0);
    return true;
}
bool SDLCALL SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len) {
    if (!s || len < 0 || (len && !buf)) return false;
    EnterCriticalSection(&s->lock);
    const Uint8 *p = (const Uint8 *)buf;
    s->q.insert(s->q.end(), p, p + len);
    LeaveCriticalSection(&s->lock);
    return true;
}
int SDLCALL SDL_GetAudioStreamQueued(SDL_AudioStream *s) {
    if (!s) return -1;
    EnterCriticalSection(&s->lock);
    const int n = (int)s->q.size();
    LeaveCriticalSection(&s->lock);
    return n;
}
bool SDLCALL SDL_ClearAudioStream(SDL_AudioStream *s) {
    if (!s) return false;
    EnterCriticalSection(&s->lock);
    s->q.clear();
    LeaveCriticalSection(&s->lock);
    return true;
}
bool SDLCALL SDL_LockAudioStream(SDL_AudioStream *s) {
    if (!s) return false;
    EnterCriticalSection(&s->lock);
    return true;
}
bool SDLCALL SDL_UnlockAudioStream(SDL_AudioStream *s) {
    if (!s) return false;
    LeaveCriticalSection(&s->lock);
    return true;
}
void SDLCALL SDL_DestroyAudioStream(SDL_AudioStream *s) {
    if (!s) return;
    s->quit = true;
    SetEvent(s->vcb.ev);
    WaitForSingleObject(s->thread, INFINITE);
    CloseHandle(s->thread);
    s->voice->DestroyVoice();
    CloseHandle(s->vcb.ev);
    DeleteCriticalSection(&s->lock);
    delete s;
}

}  // extern "C"
