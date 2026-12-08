// [KONGO] T074: native Direct3D 12 renderer (kongo_d3d12_renderer.cpp), untextured geometry. HLSL port of PSXRecomp's
// Vulkan geo.vert/geo.frag (comments there). D3D clip space has +y up, so the VRAM y is negated.
cbuffer GeoPush : register(b0) {
    float u_shift;
    float u_xoff;
    float u_xhalf;
};

struct GeoOut {
    float4 pos : SV_Position;
    noperspective float4 col : COLOR0;
    noperspective float2 npos : TEXCOORD0;   // native VRAM position (dithering)
    nointerpolation int dith : TEXCOORD1;
};

// PS1 dithering ([video] dithering, as the GL renderer's psx_dither): the 4x4 offset matrix on the native VRAM grid
// (npos), then truncation to 5 bits, written in the 0..31/31 basis the pack pass reads back.
float3 psx_dither(float3 c, float2 npos) {
    static const float m[16] = {-4.0, 0.0, -3.0, 1.0, 2.0, -2.0, 3.0, -1.0,
                                -3.0, 1.0, -4.0, 0.0, 3.0, -1.0, 2.0, -2.0};
    int2 p = int2(floor(npos)) & 3;
    return clamp(floor((c * 255.0 + m[p.y * 4 + p.x]) / 8.0), 0.0, 31.0) / 31.0;
}

GeoOut vs_main(float2 in_pos : POSITION, float4 in_col : COLOR) {
    GeoOut o;
    o.pos = float4((in_pos.x + u_shift + u_xoff) / u_xhalf - 1.0,
                   -((in_pos.y + u_shift) / 256.0 - 1.0), 0.0, 1.0);
    o.col = in_col;
    o.dith = in_col.a >= 1.5 ? 1 : 0;   // the renderer adds 2 to the mask alpha of a dither-eligible prim
    o.col.a = in_col.a - (o.dith ? 2.0 : 0.0);
    o.npos = in_pos;
    return o;
}

float4 ps_main(GeoOut i) : SV_Target {
    return float4(i.dith != 0 ? psx_dither(i.col.rgb, i.npos) : i.col.rgb, i.col.a);
}
