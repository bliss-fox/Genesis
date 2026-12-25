#include "globals.hlsli"

Texture2D fontTex : register(t0);
SamplerState fontSampler : register(s0);

struct PSInput
{
    float4 pos : SV_Position;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    return input.col * fontTex.Sample(fontSampler, input.uv);
}
