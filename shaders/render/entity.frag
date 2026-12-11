#version 430 core

#include "weather_light.glsl"
#include "lighting.glsl"

uniform sampler2D skin;

in vec2 TexCoord;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

void main() {
	vec4 texColor = texture(skin, TexCoord);
	if (texColor.a < 0.5) discard;
	if (fullBright) { FragColor = vec4(texColor.rgb * lightColor, 1.0); return; }
	FragColor = vec4(sceneLight(FragPos, normalize(Normal), 0.1) * texColor.rgb, 1.0);
}
