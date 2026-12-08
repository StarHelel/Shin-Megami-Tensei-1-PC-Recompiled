// [KONGO] T074: native Direct3D 12 renderer (kongo_d3d12_renderer.cpp), textured primitives. HLSL port of PSXRecomp's
// Vulkan geo_tex.vert/geo_tex.frag (comments there): raw 1555 VRAM sampled as integers, CLUT decode per depth, texture
// window, optional Beetle-style bilinear, texel-0 cutout, STP-split discard, PS1 *2 colour modulation. Output alpha =
// bit15 of the written pixel.
// [KONGO] T076: HD texture replacements (t1), ported from the GL renderer's textured fragment shader (hd_texel,
// hd_texel_filtered, alpha modes 1 Beetle / 2 Duck opaque / 3 Duck semi / 4 composed / 5 indexed through the live CLUT).
cbuffer TexPush : register(b0) {
    float u_shift;
    float u_xoff;
    float u_xhalf;
    int   u_semipass;   // 0 = all texels, 1 = STP=0 only, 2 = STP=1 only
    int   u_maskset;    // GP0(E6h) set-mask: OR bit15 into the output
    int   u_filter;     // 1 = bilinear
    int2  u_pad;
    int4  u_twin;       // texture window: mask_x, mask_y, off_x, off_y
};

Texture2D<uint> u_vram : register(t0);
Texture2D<float4> u_hd : register(t1);
SamplerState s_linear : register(s1);

struct TexIn {
    float2 pos    : POSITION;
    float2 uv     : TEXCOORD0;
    float4 col    : COLOR;
    float2 tpage  : TEXCOORD1;
    float2 clut   : TEXCOORD2;
    float  depth  : TEXCOORD3;
    float  raw    : TEXCOORD4;
    float4 limits : TEXCOORD5;
    float  q      : TEXCOORD6;
    float4 hd_src : TEXCOORD7;   // replacement origin u/v, source w/h (texels)
    float  hd_mode: TEXCOORD8;   // 0 none, 1..5 alpha mode
};

struct TexOut {
    float4 pos : SV_Position;
    noperspective   float2 uv     : TEXCOORD0;
    noperspective   float4 col    : COLOR0;
    nointerpolation int2   tpage  : TEXCOORD1;
    nointerpolation int2   clut   : TEXCOORD2;
    nointerpolation int    depth  : TEXCOORD3;
    nointerpolation int    raw    : TEXCOORD4;
    nointerpolation int4   limits : TEXCOORD5;
    linear          float2 uv_p   : TEXCOORD6;   // perspective-correct UV
    nointerpolation int    persp  : TEXCOORD7;
    nointerpolation float4 hd_src : TEXCOORD8;
    nointerpolation int    hd_mode: TEXCOORD9;
    noperspective   float2 npos   : TEXCOORD10;  // native VRAM position (dithering)
    nointerpolation int    dith   : TEXCOORD11;
};

// PS1 dithering ([video] dithering, as the GL renderer's psx_dither): the 4x4 offset matrix on the native VRAM grid
// (npos), then truncation to 5 bits, written in the 0..31/31 basis the pack pass reads back.
float3 psx_dither(float3 c, float2 npos) {
    static const float m[16] = {-4.0, 0.0, -3.0, 1.0, 2.0, -2.0, 3.0, -1.0,
                                -3.0, 1.0, -4.0, 0.0, 3.0, -1.0, 2.0, -2.0};
    int2 p = int2(floor(npos)) & 3;
    return clamp(floor((c * 255.0 + m[p.y * 4 + p.x]) / 8.0), 0.0, 31.0) / 31.0;
}

TexOut vs_main(TexIn a) {
    TexOut o;
    o.uv = a.uv; o.uv_p = a.uv; o.col = a.col;
    o.persp = (a.q > 0.0) ? 1 : 0;
    o.tpage = int2(a.tpage + 0.5);
    o.clut = int2(a.clut + 0.5);
    o.depth = int(a.depth + 0.5);
    o.raw = int(a.raw + 0.5) & 1;
    o.dith = int(a.raw + 0.5) >> 1;
    o.npos = a.pos;
    o.limits = int4(floor(a.limits + 0.5));
    o.hd_src = a.hd_src;
    o.hd_mode = int(a.hd_mode + 0.5);
    float w = (a.q > 0.0) ? (1.0 / a.q) : 1.0;
    float2 ndc = float2((a.pos.x + u_shift + u_xoff) / u_xhalf - 1.0,
                        -((a.pos.y + u_shift) / 256.0 - 1.0));
    o.pos = float4(ndc * w, 0.0, w);
    return o;
}

int vram_at(int x, int y) {
    return (int)u_vram.Load(int3(x & 1023, y & 511, 0));
}

int fetch_texel(TexOut i, int u, int v) {
    u &= 255; v &= 255;
    if ((u_twin.x | u_twin.y) != 0) {
        u = (u & ~(u_twin.x * 8)) | ((u_twin.z & u_twin.x) * 8);
        v = (v & ~(u_twin.y * 8)) | ((u_twin.w & u_twin.y) * 8);
    } else {
        u = clamp(u, i.limits.x, i.limits.z);
        v = clamp(v, i.limits.y, i.limits.w);
    }
    if (i.depth == 0) {
        int px = vram_at(i.tpage.x + (u >> 2), i.tpage.y + v);
        return vram_at(i.clut.x + ((px >> ((u & 3) * 4)) & 0xF), i.clut.y);
    } else if (i.depth == 1) {
        int px = vram_at(i.tpage.x + (u >> 1), i.tpage.y + v);
        return vram_at(i.clut.x + ((px >> ((u & 1) * 8)) & 0xFF), i.clut.y);
    }
    return vram_at(i.tpage.x + u, i.tpage.y + v);
}

int neighbour_texel(TexOut i, int2 base, int2 p) {
    if ((u_twin.x | u_twin.y) == 0) {
        int2 pg = base & int2(~255, ~255);
        p = clamp(p, pg + i.limits.xy, pg + i.limits.zw);
    }
    return fetch_texel(i, p.x, p.y);
}

float3 col5(int raw) {
    return float3(float(raw & 31), float((raw >> 5) & 31), float((raw >> 10) & 31)) / 31.0;
}

float4 hd_texel(TexOut i, float2 uv) {
    int2 p = int2(floor(uv));
    float2 f = uv - floor(uv);
    p &= int2(255, 255);
    if ((u_twin.x | u_twin.y) != 0) {
        p = (p & ~(u_twin.xy * 8)) | ((u_twin.zw & u_twin.xy) * 8);
    } else {
        // Clamped to the prim's UV bounds, the sub-texel position to the clamped edge too (no 1px neighbour sliver).
        int2 q = clamp(p, i.limits.xy, i.limits.zw);
        f = float2(q.x > p.x ? 0.0 : (q.x < p.x ? 0.999 : f.x), q.y > p.y ? 0.0 : (q.y < p.y ? 0.999 : f.y));
        p = q;
    }
    float2 t = (float2(p) + f - i.hd_src.xy) / i.hd_src.zw;
    uint w, h, levels;
    u_hd.GetDimensions(0, w, h, levels);
    int2 at = clamp(int2(floor(t * float2(w, h))), int2(0, 0), int2(w, h) - 1);
    return u_hd.Load(int3(at, 0));
}

// Filtered: the mip chain through SampleGrad, footprint clamped to the prim's own UV bounds (no atlas bleed). A texture
// window or a UV outside the page stays on hd_texel.
float4 hd_texel_filtered(TexOut i, float2 uv, float2 dx, float2 dy) {
    if ((u_twin.x | u_twin.y) != 0 || any(uv < 0.0) || any(uv >= 256.0)) return hd_texel(i, uv);
    uint w, h, levels;
    u_hd.GetDimensions(0, w, h, levels);
    float2 sz = float2(w, h);
    float2 gx = dx / i.hd_src.zw, gy = dy / i.hd_src.zw;
    // The clamp is inset by one texel of the coarsest mip trilinear reads here (not half a level-0 texel): the
    // bilinear taps of a coarse level otherwise reach past the prim's UV bounds into the atlas neighbour, a dark
    // 1px seam where two ceiling quads meet (the D3D12 frame is drawn at up to 4x and upscaled, so it samples
    // coarser levels than the GL renderer at the same output size).
    float lod = clamp(log2(max(max(length(gx * sz), length(gy * sz)), 1e-6)), 0.0, float(levels - 1));
    float2 inset = (lod > 0.0 ? exp2(ceil(lod)) : 0.5) / sz;
    float2 lo = (float2(i.limits.xy) - i.hd_src.xy) / i.hd_src.zw;
    float2 hi = (float2(i.limits.zw) + 1.0 - i.hd_src.xy) / i.hd_src.zw;
    float2 mid = (lo + hi) * 0.5;
    lo = min(lo + inset, mid);
    hi = max(hi - inset, mid);
    float2 t = clamp((uv - i.hd_src.xy) / i.hd_src.zw, lo, hi);
    return u_hd.SampleGrad(s_linear, t, gx, gy);
}

float4 ps_main(TexOut i) : SV_Target {
    int stp; float3 rgb;
    float2 uv = (i.persp != 0) ? i.uv_p : i.uv;
    float2 dx = ddx(uv), dy = ddy(uv);
    if (i.hd_mode == 5) {
        // Indexed replacement: red = CLUT index (alpha 0 transparent) through this draw's live CLUT; up to 4x4 nearest
        // taps over the footprint, the opaque ones averaged; under half coverage is cutout.
        uint w, h, levels;
        u_hd.GetDimensions(0, w, h, levels);
        float2 hs = float2(w, h) / i.hd_src.zw;
        float2 fx = abs(dx) * hs, fy = abs(dy) * hs;
        int n = clamp(int(ceil(max(max(fx.x + fy.x, fx.y + fy.y), 1.0))), 1, 4);
        float3 sum = float3(0.0, 0.0, 0.0);
        int hit = 0;
        stp = 0;
        [loop] for (int jy = 0; jy < n; ++jy) {
            [loop] for (int jx = 0; jx < n; ++jx) {
                float2 o = dx * ((float(jx) + 0.5) / float(n) - 0.5) + dy * ((float(jy) + 0.5) / float(n) - 0.5);
                float4 t = hd_texel(i, uv + o);
                int raw = t.a < 0.5 ? 0 : vram_at(i.clut.x + int(t.r * 255.0 + 0.5), i.clut.y);
                if (raw != 0) { sum += col5(raw); if (hit == 0) stp = (raw >> 15) & 1; ++hit; }
            }
        }
        if (hit * 2 < n * n) discard;
        rgb = sum / float(hit);
    } else if (i.hd_mode != 0) {
        float4 hd = u_filter != 0 ? hd_texel_filtered(i, uv, dx, dy) : hd_texel(i, uv);
        rgb = hd.rgb;
        if (i.hd_mode == 1) {
            // Replacement alpha owns coverage; the native STP bit keeps the prim's blend class.
            if (hd.a == 0.0) discard;
            int native = fetch_texel(i, int(floor(uv.x)), int(floor(uv.y)));
            stp = (native >> 15) & 1;
        } else if (i.hd_mode == 2) {
            if (hd.a < 128.0 / 255.0) discard;
            stp = 0;
        } else if (i.hd_mode == 4) {
            if (hd.a == 0.0) discard;
            stp = hd.a < 1.0 ? 1 : 0;
        } else {
            stp = hd.a <= 242.0 / 255.0 ? 1 : 0;
            if (all(hd == float4(0.0, 0.0, 0.0, 0.0)) || (stp == 0 && all(hd.rgb == float3(0.0, 0.0, 0.0)))) discard;
        }
    } else if (u_filter == 0) {
        int raw = fetch_texel(i, int(floor(uv.x)), int(floor(uv.y)));
        if (raw == 0) discard;
        rgb = col5(raw);
        stp = (raw >> 15) & 1;
    } else {
        uv += float2(u_shift, u_shift);
        int iu = int(floor(uv.x)), iv = int(floor(uv.y));
        float fx = uv.x - float(iu) - 0.5, fy = uv.y - float(iv) - 0.5;
        int sx = fx < 0.0 ? -1 : 1, sy = fy < 0.0 ? -1 : 1;
        fx = abs(fx); fy = abs(fy);
        int c00 = fetch_texel(i, iu, iv);
        if (c00 == 0) discard;
        int2 b = int2(iu, iv);
        int c10 = neighbour_texel(i, b, int2(iu + sx, iv));
        int c01 = neighbour_texel(i, b, int2(iu, iv + sy));
        int c11 = neighbour_texel(i, b, int2(iu + sx, iv + sy));
        float w00 = (c00 == 0 ? 0.0 : 1.0) * (1.0 - fx) * (1.0 - fy);
        float w10 = (c10 == 0 ? 0.0 : 1.0) * fx * (1.0 - fy);
        float w01 = (c01 == 0 ? 0.0 : 1.0) * (1.0 - fx) * fy;
        float w11 = (c11 == 0 ? 0.0 : 1.0) * fx * fy;
        float opac = w00 + w10 + w01 + w11;
        rgb = (col5(c00) * w00 + col5(c10) * w10 + col5(c01) * w01 + col5(c11) * w11) / opac;
        float stpf = (float((c00 >> 15) & 1) * w00 + float((c10 >> 15) & 1) * w10
                    + float((c01 >> 15) & 1) * w01 + float((c11 >> 15) & 1) * w11) / opac;
        stp = stpf >= 0.5 ? 1 : 0;
    }
    if (u_semipass == 1 && stp == 1) discard;
    if (u_semipass == 2 && stp == 0) discard;
    if (i.raw == 0) rgb = saturate(rgb * i.col.rgb * 2.0);
    if (i.dith != 0) rgb = psx_dither(rgb, i.npos);
    return float4(rgb, (stp == 1 || u_maskset == 1) ? 1.0 : 0.0);
}
