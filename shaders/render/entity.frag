#version 430 core

#include "weather_light.glsl"
#include "local_shadow.glsl"
#include "block_light.glsl"
#include "lighting.glsl"

uniform sampler2D skin;

in vec2 TexCoord;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

void main() {
	vec4 texColor = texture(skin, TexCoord);
	if (texColor.a < 0.5) discard;
	vec3 light = fullBright ? lightColor : sceneLight(FragPos, normalize(Normal), 0.1);
	FragColor = vec4(light * texColor.rgb, 1.0);
}
