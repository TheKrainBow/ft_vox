#version 430 core

#include "weather_light.glsl"
#include "local_shadow.glsl"
#include "block_light.glsl"
#include "lighting.glsl"

uniform sampler2D skin;
uniform bool worldPass;

in vec2 TexCoord;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

void main() {
	vec4 texColor = texture(skin, TexCoord);
	if (texColor.a < 0.5) discard;
	// Exclude moving entities from terrain crack repair. Only the inventory
	// preview uses alpha for blending.
	vec3 light = fullBright ? lightColor : sceneLight(FragPos, normalize(Normal), 0.1);
	FragColor = vec4(light * texColor.rgb, worldPass ? 0.0 : 1.0);
}
