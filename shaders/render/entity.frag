#version 430 core

#include "weather_light.glsl"
#include "local_shadow.glsl"
#include "block_light.glsl"
#include "lighting.glsl"

uniform sampler2D skin;
uniform float bodyFade;

in vec2 TexCoord;
in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

void main() {
	vec4 texColor = texture(skin, TexCoord);
	if (texColor.a < 0.5) discard;
	// Use the same screen-space mask for overlapping body parts and armour.
	if (bodyFade > 0.0) {
		float threshold = fract(52.9829189 * fract(dot(floor(gl_FragCoord.xy), vec2(0.06711056, 0.00583715))));
		if (threshold < bodyFade) discard;
	}
	vec3 light = fullBright ? lightColor : sceneLight(FragPos, normalize(Normal), 0.1);
	FragColor = vec4(light * texColor.rgb, 1.0);
}
