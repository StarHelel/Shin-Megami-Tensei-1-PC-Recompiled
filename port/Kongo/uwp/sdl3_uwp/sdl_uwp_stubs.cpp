// T075 phase 4, SDL3 for UWP: what a console build has no use for. The UWP build always runs the D3D12 renderer
// (no OpenGL), presents with its own swap chain (no SDL 2D renderer) and is driven by a controller (no mouse cursor).
// Every call here fails cleanly or reports "nothing", so the runtime's fallbacks stay quiet.
#include "sdl_uwp_internal.h"

#include <cstdlib>
#include <cstring>

extern "C" {

// ---------------------------------------------------------------- mouse and cursor
struct SDL_Cursor { int unused; };
static SDL_Cursor s_cursor;

SDL_MouseButtonFlags SDLCALL SDL_GetMouseState(float *x, float *y) {
    if (x) *x = 0;
    if (y) *y = 0;
    return 0;
}
SDL_MouseButtonFlags SDLCALL SDL_GetGlobalMouseState(float *x, float *y) { return SDL_GetMouseState(x, y); }
SDL_MouseButtonFlags SDLCALL SDL_GetRelativeMouseState(float *x, float *y) { return SDL_GetMouseState(x, y); }
bool SDLCALL SDL_SetWindowRelativeMouseMode(SDL_Window *, bool) { return true; }
SDL_Cursor *SDLCALL SDL_CreateSystemCursor(SDL_SystemCursor) { return &s_cursor; }
SDL_Cursor *SDLCALL SDL_GetDefaultCursor(void) { return &s_cursor; }
bool SDLCALL SDL_SetCursor(SDL_Cursor *) { return true; }
bool SDLCALL SDL_ShowCursor(void) { return true; }
bool SDLCALL SDL_HideCursor(void) { return true; }
bool SDLCALL SDL_CursorVisible(void) { return false; }

// ---------------------------------------------------------------- surfaces (window icon, overlay capture)
SDL_Surface *SDLCALL SDL_CreateSurfaceFrom(int w, int h, SDL_PixelFormat format, void *pixels, int pitch) {
    SDL_Surface *s = (SDL_Surface *)calloc(1, sizeof(SDL_Surface));
    if (!s) return nullptr;
    s->flags = SDL_SURFACE_PREALLOCATED;
    s->format = format;
    s->w = w;
    s->h = h;
    s->pitch = pitch;
    s->pixels = pixels;
    s->refcount = 1;
    return s;
}
SDL_Surface *SDLCALL SDL_ConvertSurface(SDL_Surface *src, SDL_PixelFormat format) {
    if (!src || src->format != format) { sdluwp::fail("UWP: no pixel format conversion"); return nullptr; }
    const size_t bytes = (size_t)src->pitch * (size_t)src->h;
    void *px = malloc(bytes ? bytes : 1);
    if (!px) return nullptr;
    if (src->pixels) memcpy(px, src->pixels, bytes);
    SDL_Surface *s = SDL_CreateSurfaceFrom(src->w, src->h, format, px, src->pitch);
    if (s) s->flags = 0;  // owns its pixels
    else free(px);
    return s;
}
void SDLCALL SDL_DestroySurface(SDL_Surface *s) {
    if (!s) return;
    if (!(s->flags & SDL_SURFACE_PREALLOCATED)) free(s->pixels);
    free(s);
}

// ---------------------------------------------------------------- SDL 2D renderer (software/netplay present path)
SDL_Renderer *SDLCALL SDL_CreateRenderer(SDL_Window *, const char *) {
    sdluwp_trace("sdl: CreateRenderer (none)\n");
    sdluwp::fail("UWP: no SDL renderer (the D3D12 renderer presents)");
    return nullptr;
}
void SDLCALL SDL_DestroyRenderer(SDL_Renderer *) {}
SDL_Texture *SDLCALL SDL_CreateTexture(SDL_Renderer *, SDL_PixelFormat, SDL_TextureAccess, int, int) {
    sdluwp::fail("UWP: no SDL renderer");
    return nullptr;
}
void SDLCALL SDL_DestroyTexture(SDL_Texture *) {}
bool SDLCALL SDL_UpdateTexture(SDL_Texture *, const SDL_Rect *, const void *, int) { return false; }
bool SDLCALL SDL_LockTexture(SDL_Texture *, const SDL_Rect *, void **, int *) { return false; }
void SDLCALL SDL_UnlockTexture(SDL_Texture *) {}
bool SDLCALL SDL_SetTextureBlendMode(SDL_Texture *, SDL_BlendMode) { return false; }
bool SDLCALL SDL_SetTextureScaleMode(SDL_Texture *, SDL_ScaleMode) { return false; }
bool SDLCALL SDL_SetRenderDrawColor(SDL_Renderer *, Uint8, Uint8, Uint8, Uint8) { return false; }
bool SDLCALL SDL_RenderClear(SDL_Renderer *) { return false; }
bool SDLCALL SDL_RenderTexture(SDL_Renderer *, SDL_Texture *, const SDL_FRect *, const SDL_FRect *) { return false; }
bool SDLCALL SDL_RenderPresent(SDL_Renderer *) { return false; }
bool SDLCALL SDL_SetRenderVSync(SDL_Renderer *, int) { return false; }
bool SDLCALL SDL_SetRenderLogicalPresentation(SDL_Renderer *, int, int, SDL_RendererLogicalPresentation) { return false; }
bool SDLCALL SDL_GetRenderLogicalPresentation(SDL_Renderer *, int *w, int *h, SDL_RendererLogicalPresentation *m) {
    if (w) *w = 0;
    if (h) *h = 0;
    if (m) *m = SDL_LOGICAL_PRESENTATION_DISABLED;
    return false;
}
bool SDLCALL SDL_GetRenderOutputSize(SDL_Renderer *, int *w, int *h) {
    if (w) *w = 0;
    if (h) *h = 0;
    return false;
}
SDL_Surface *SDLCALL SDL_RenderReadPixels(SDL_Renderer *, const SDL_Rect *) { return nullptr; }

// ---------------------------------------------------------------- OpenGL: none (the UWP build runs D3D12 only)
bool SDLCALL SDL_GL_SetAttribute(SDL_GLAttr, int) { return true; }
SDL_GLContext SDLCALL SDL_GL_CreateContext(SDL_Window *) {
    sdluwp_trace("sdl: GL_CreateContext (none)\n");
    sdluwp::fail("UWP: no OpenGL (use the D3D12 renderer)");
    return nullptr;
}
bool SDLCALL SDL_GL_DestroyContext(SDL_GLContext) { return true; }
bool SDLCALL SDL_GL_MakeCurrent(SDL_Window *, SDL_GLContext) { return false; }
SDL_GLContext SDLCALL SDL_GL_GetCurrentContext(void) { return nullptr; }
SDL_FunctionPointer SDLCALL SDL_GL_GetProcAddress(const char *) { return nullptr; }
bool SDLCALL SDL_GL_SwapWindow(SDL_Window *) { return false; }
bool SDLCALL SDL_GL_SetSwapInterval(int) { return false; }
bool SDLCALL SDL_GL_GetSwapInterval(int *interval) {
    if (interval) *interval = 0;
    return false;
}

// opengl32.dll's own entry points, which gpu_gl_renderer.c and kongo_d3d12.cpp import directly. They never run in
// the UWP build (no GL context); each returns 0 (x64: every argument is ignored, rax = 0 suits void, GLenum and
// pointer returns alike).
#define KONGO_GL_STUB(n) uintptr_t n(void) { return 0; }
KONGO_GL_STUB(glBindTexture) KONGO_GL_STUB(glClear) KONGO_GL_STUB(glClearColor) KONGO_GL_STUB(glClearDepth)
KONGO_GL_STUB(glClearStencil) KONGO_GL_STUB(glColorMask) KONGO_GL_STUB(glCopyTexImage2D)
KONGO_GL_STUB(glCopyTexSubImage2D) KONGO_GL_STUB(glDeleteTextures) KONGO_GL_STUB(glDepthFunc)
KONGO_GL_STUB(glDepthMask) KONGO_GL_STUB(glDisable) KONGO_GL_STUB(glDrawArrays) KONGO_GL_STUB(glEnable)
KONGO_GL_STUB(glFinish) KONGO_GL_STUB(glFlush) KONGO_GL_STUB(glGenTextures) KONGO_GL_STUB(glGetBooleanv)
KONGO_GL_STUB(glGetError) KONGO_GL_STUB(glGetFloatv) KONGO_GL_STUB(glGetIntegerv) KONGO_GL_STUB(glGetString)
KONGO_GL_STUB(glGetTexImage) KONGO_GL_STUB(glGetTexLevelParameteriv) KONGO_GL_STUB(glGetTexParameteriv)
KONGO_GL_STUB(glIsEnabled) KONGO_GL_STUB(glLineWidth) KONGO_GL_STUB(glPixelStorei) KONGO_GL_STUB(glReadBuffer)
KONGO_GL_STUB(glReadPixels) KONGO_GL_STUB(glScissor) KONGO_GL_STUB(glStencilFunc) KONGO_GL_STUB(glStencilMask)
KONGO_GL_STUB(glStencilOp) KONGO_GL_STUB(glTexImage2D) KONGO_GL_STUB(glTexParameterf) KONGO_GL_STUB(glTexParameteri)
KONGO_GL_STUB(glTexSubImage2D) KONGO_GL_STUB(glViewport)

}  // extern "C"
