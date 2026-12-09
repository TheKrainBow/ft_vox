#version 430 core

layout(binding = 0) uniform sampler2D nearLiquid;
layout(binding = 1) uniform sampler2D farLiquid;
layout(binding = 2) uniform sampler2D nearLiquidDepth;

out vec4 FragColor;

void main()
{
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	vec4 nearLayer = texelFetch(nearLiquid, pixel, 0);
	if (nearLayer.a == 0.0)
		discard;
	vec4 farLayer = texelFetch(farLiquid, pixel, 0);
	gl_FragDepth = texelFetch(nearLiquidDepth, pixel, 0).r;
	FragColor = vec4(nearLayer.rgb * nearLayer.a, nearLayer.a)
	          + vec4(farLayer.rgb * farLayer.a, farLayer.a) * (1.0 - nearLayer.a);
}
