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
};

GeoOut vs_main(float2 in_pos : POSITION, float4 in_col : COLOR) {
    GeoOut o;
    o.pos = float4((in_pos.x + u_shift + u_xoff) / u_xhalf - 1.0,
                   -((in_pos.y + u_shift) / 256.0 - 1.0), 0.0, 1.0);
    o.col = in_col;
    return o;
}

float4 ps_main(GeoOut i) : SV_Target {
    return i.col;
}
