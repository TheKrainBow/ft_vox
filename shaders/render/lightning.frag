#version 430 core
// Bolts, sparks, smoke and scorch marks (StoneEngine::renderLightning), premultiplied:
// alpha 0 adds light, rgb 0 darkens. Soft across the quad (and along it for round
// ones); hidden behind the scene and liquids (their depth textures, like clouds.frag).
in vec4 vColour;
in vec2 vEdge;
out vec4 FragColor;
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth;

void main()
{
	ivec2 p = ivec2(gl_FragCoord.xy);
	if (gl_FragCoord.z >= min(texelFetch(depthTexture, p, 0).r, texelFetch(liquidDepth, p, 0).r))
		discard;
	float x = 1.0 - abs(vEdge.x), y = 1.0 - vEdge.y * vEdge.y;
	FragColor = vColour * (x * x * y);
}
