#include "globals.hlsli"

CBUFFER(ImGuiCB, 0)
{
    float4 ScaleTranslate;
};

struct VSInput
{
    float2 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct PSInput
{
    float4 pos : SV_Position;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};

PSInput main(VSInput input)
{
    PSInput output;
    output.pos = float4(input.pos.xy * ScaleTranslate.xy + ScaleTranslate.zw, 0.0f, 1.0f);
    output.col = input.col;
    output.uv  = input.uv;
    return output;
}
