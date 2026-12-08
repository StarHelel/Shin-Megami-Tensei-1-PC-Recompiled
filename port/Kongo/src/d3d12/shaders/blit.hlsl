// [KONGO] T074: native Direct3D 12 renderer (kongo_d3d12_renderer.cpp), vertex-less quad blit for CPU->VRAM upload
// flushes and VRAM->VRAM copies. HLSL port of PSXRecomp's Vulkan blit.vert/blit.frag (comments there): exact integer
// source fetch, STP split for the stencil mirror of bit15, set-mask ORed into the output alpha.
cbuffer BlitPush : register(b0) {
    float u_shift;
    int   u_stp_pass;   // 0 = all, 1 = bit15=0 only, 2 = bit15=1 only
    int   u_maskset;
    int   u_src_div;
    int2  u_src_off;
    int2  u_pad;
    int4  u_rect;       // x0, y0, x1, y1 (native px)
};

Texture2D<float4> u_src : register(t0);

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    const float2 c[6] = { float2(0, 0), float2(1, 0), float2(0, 1),
                          float2(1, 0), float2(0, 1), float2(1, 1) };
    float2 uv = c[id];
    float px = lerp(float(u_rect.x), float(u_rect.z), uv.x);
    float py = lerp(float(u_rect.y), float(u_rect.w), uv.y);
    return float4((px + u_shift) / 512.0 - 1.0, -((py + u_shift) / 256.0 - 1.0), 0.0, 1.0);
}

float4 ps_main(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float4 c = u_src.Load(int3(p / u_src_div + u_src_off, 0));
    bool stp = c.a >= 0.5;
    if (u_stp_pass == 1 && stp) discard;
    if (u_stp_pass == 2 && !stp) discard;
    return float4(c.rgb, (stp || u_maskset != 0) ? 1.0 : 0.0);
}
