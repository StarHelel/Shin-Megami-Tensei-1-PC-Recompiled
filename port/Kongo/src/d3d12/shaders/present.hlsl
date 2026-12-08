// [KONGO] T074: native Direct3D 12 renderer (kongo_d3d12_renderer.cpp), swapchain present pass. HLSL port of
// PSXRecomp's Vulkan present.vert/present.frag: a fullscreen triangle inside the letterbox viewport samples the
// displayed region and writes it opaque (VRAM alpha is the PSX mask bit, never window transparency).
cbuffer PresentPush : register(b0) {
    float4 u_src_rect;  // displayed region in normalized source coords: x0, y0, x1, y1
    int    u_linear;    // 1 = bilinear, 0 = nearest
};

Texture2D<float4> u_src : register(t0);
SamplerState s_point : register(s0);
SamplerState s_linear : register(s1);

struct PresentOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

PresentOut vs_main(uint id : SV_VertexID) {
    PresentOut o;
    float2 p = float2(float((id << 1) & 2), float(id & 2));
    o.uv = p;
    o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    return o;
}

float4 ps_main(PresentOut i) : SV_Target {
    float2 uv = lerp(u_src_rect.xy, u_src_rect.zw, i.uv);
    float3 c = u_linear != 0 ? u_src.Sample(s_linear, uv).rgb : u_src.Sample(s_point, uv).rgb;
    return float4(c, 1.0);
}
