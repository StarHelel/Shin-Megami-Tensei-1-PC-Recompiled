// [KONGO] T074: native Direct3D 12 renderer (kongo_d3d12_renderer.cpp), PACK compute pass. HLSL port of PSXRecomp's
// Vulkan pack.comp: the RGBA8 supersampled VRAM image re-encoded into the native R16_UINT raw mirror (the texture
// sampling source), each native pixel taking the top-left sample of its SxS block.
cbuffer PackPush : register(b0) {
    int u_scale;
    int u_off_x;
    int u_off_y;
};

Texture2D<float4> u_hr : register(t0);
RWTexture2D<uint> u_raw : register(u0);

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy) + int2(u_off_x, u_off_y);
    if (p.x >= 1024 || p.y >= 512) return;
    float4 c = u_hr.Load(int3(p * u_scale, 0));
    uint r = uint(c.r * 255.0 + 0.5) >> 3;
    uint g = uint(c.g * 255.0 + 0.5) >> 3;
    uint b = uint(c.b * 255.0 + 0.5) >> 3;
    u_raw[p] = r | (g << 5) | (b << 10) | (c.a >= 0.5 ? 0x8000u : 0u);
}
