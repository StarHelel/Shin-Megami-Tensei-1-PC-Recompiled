// [KONGO] T074: native Direct3D 12 renderer (kongo_d3d12_renderer.cpp), textured primitives. HLSL port of PSXRecomp's
// Vulkan geo_tex.vert/geo_tex.frag (comments there): raw 1555 VRAM sampled as integers, CLUT decode per depth, texture
// window, optional Beetle-style bilinear, texel-0 cutout, STP-split discard, PS1 *2 colour modulation. Output alpha =
// bit15 of the written pixel.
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
};

TexOut vs_main(TexIn a) {
    TexOut o;
    o.uv = a.uv; o.uv_p = a.uv; o.col = a.col;
    o.persp = (a.q > 0.0) ? 1 : 0;
    o.tpage = int2(a.tpage + 0.5);
    o.clut = int2(a.clut + 0.5);
    o.depth = int(a.depth + 0.5);
    o.raw = int(a.raw + 0.5);
    o.limits = int4(floor(a.limits + 0.5));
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

float4 ps_main(TexOut i) : SV_Target {
    int stp; float3 rgb;
    float2 uv = (i.persp != 0) ? i.uv_p : i.uv;
    if (u_filter == 0) {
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
    return float4(rgb, (stp == 1 || u_maskset == 1) ? 1.0 : 0.0);
}
