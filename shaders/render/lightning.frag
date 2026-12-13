#version 430 core
// Added to the frame: bright in the middle of the quad, nothing at its sides; hidden
// behind the scene and liquids (their depth textures, like clouds.frag).
in vec4 vColour;
in float vEdge;
out vec4 FragColor;
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth;

void main()
{
	ivec2 p = ivec2(gl_FragCoord.xy);
	if (gl_FragCoord.z >= min(texelFetch(depthTexture, p, 0).r, texelFetch(liquidDepth, p, 0).r))
		discard;
	float x = 1.0 - abs(vEdge);
	FragColor = vec4(vColour.rgb * x * x, 0.0);
}
