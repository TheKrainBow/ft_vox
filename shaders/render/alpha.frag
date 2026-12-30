#version 430 core

uniform sampler2DArray textureArray;
uniform bool showtrianglemesh; // wireframe mode toggle

in vec2 TexCoord;
flat in int TextureID;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

#include "weather_light.glsl"
#include "local_shadow.glsl"
#include "block_light.glsl"
#include "lighting.glsl"

uniform vec4 exitClip;
void main() {
	if (dot(exitClip,vec4(FragPos,1.))<0.) discard;
	// Only leaves reach this shader, but keep guard
	if (TextureID != 11 && TextureID != 26 && TextureID != 31) discard;

	vec4 texColor = texture(textureArray, vec3(TexCoord, TextureID));
	// In wireframe mode, don't discard by alpha so edges remain visible
	if (!showtrianglemesh) {
		// Masked alpha: discard mostly transparent texels so depth behaves like opaque
		if (texColor.a < 0.5) discard;
	}

	// As in flower.frag, mark cutouts for greedyMeshing.frag.
	vec3 light = fullBright ? lightColor : sceneLight(FragPos, normalize(Normal), 0.2);
	FragColor = vec4(light * texColor.rgb, 0.0);
}
