#version 450 core

layout(binding = 0) uniform sampler2DMS sceneDepth;
out vec4 FragColor;

void main()
{
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	float farthest = 0.0;
	for (int i = 0; i < textureSamples(sceneDepth); ++i)
		farthest = max(farthest, texelFetch(sceneDepth, pixel, i).r);
	gl_FragDepth = farthest;
	FragColor = vec4(0.0);
}
