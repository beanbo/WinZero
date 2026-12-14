// DXIL, SDL3 GPU vertex uniforms at b0, space1.
#include "model.hlsli"
cbuffer View : register(b0, space1) {
    float time;
    float aspect;
    float radius;
    float mode;
    float2 viewport;
};
struct Vertex {
    float4 position : SV_Position;
    float3 color : COLOR0;
    float2 cell : TEXCOORD0;
    nointerpolation uint marker : TEXCOORD1;
};
Vertex vs(float4 instance : TEXCOORD0, uint index : SV_VertexID) {
    Vertex result;
    result.cell = 0;
    result.marker = 0;
    float3 center = instance.xyz;
    if (mode > 1.5 && index >= 12) {
        // One 46 x 14 pixel quad. Snap to whole pixels after projecting the anchor.
        uint k = index - 12;
        float2 corner = float2(k==0||k==3||k==5 ? 0 : 1, k==0||k==1||k==3 ? 1 : 0);
        float2 anchor = (center.xy / center.z * float2(.5/aspect,-.5) + .5) * viewport;
        float2 origin = round(anchor - float2(23,17 + .9 * radius * viewport.y / center.z));
        origin = clamp(origin, 0, max(0, viewport - float2(46,14)));
        result.cell = corner * float2(23,7);
        float2 pixel = origin + result.cell * 2;
        result.position = float4(pixel / viewport * float2(2,-2) + float2(-1,1), 0, 1);
        result.marker = (uint)instance.w + 1;
        result.color = 0;
        return result;
    }
    float angle = time*0.52 + instance.w*6.28;
    float2 axis = float2(cos(angle),sin(angle));
    float3 vertexOffset;
    float shade = 0.9;
    if (mode < 0.5) {
        float3 v = mesh[index];
        vertexOffset = float3(dot(v.xz,axis),v.y,dot(v.xz,float2(-axis.y,axis.x)));
        shade = 0.42+0.15*(index/3%4)+0.1*vertexOffset.y;
    } else if (mode < 1.5) {
        vertexOffset = float3(index==0 ? 0.0 : (index==1 ? -.65 : .65),index==0 ? .8 : -.55,0);
    } else {
        // Cross-shaped selection beacons, submitted as an independent instance batch.
        uint k = index%6;
        float2 offset = float2(k==0||k==3||k==5 ? -1 : 1, k==0||k==1||k==3 ? -1 : 1);
        vertexOffset = float3(offset*(index<6 ? float2(.48,.09) : float2(.09,.48))+float2(0,1.3),-.1);
    }
    float3 world = center + vertexOffset*radius;
    result.position = float4(world.x/aspect,world.y,world.z*.5,world.z);
    result.color = mode>1.5 ? float3(1,.86,.54) : ramp[(uint)(instance.w*7)%8]*shade;
    return result;
}
// A compact numeric atlas. Each digit stores five rows of three bits, top row first.
static const uint digits[10] = {31599,11415,29671,29647,23497,31183,31215,29257,31727,31695};
static const uint divisors[5] = {10000,1000,100,10,1};
float4 ps(Vertex input) : SV_Target {
    if (input.marker) {
        uint2 cell = (uint2)input.cell;
        if (cell.x >= 2 && cell.x < 21 && cell.y >= 1 && cell.y <= 5) {
            uint x = cell.x-2;
            uint digit = ((input.marker-1) / divisors[x/4]) % 10;
            uint bit = 14 - (cell.y-1)*3 - min(x%4,2u);
            if (x%4 != 3 && ((digits[digit] >> bit) & 1u))
                return float4(.88,1,.95,1);
        }
        return float4(0,.086,.137,1);
    }
    return float4(input.color,1);
}
