#version 430 core
#include "weather_light.glsl"
#include "local_shadow.glsl"
#include "block_light.glsl"
#include "lighting.glsl"
flat out vec3 light;
layout(location=0) in vec4 centerSize;
layout(location=1) in vec4 instanceSprite;
layout(location=2) in vec4 instanceAppearance;
uniform mat4 view, projection;
uniform vec2 viewportSize;
flat out float filterRadius;
flat out float span;
flat out vec4 sprite, appearance;
flat out vec3 center;
out vec2 uv;

void main() {
	sprite = instanceSprite;
	appearance = instanceAppearance;
	center = centerSize.xyz;
	// Each small fragment has one lighting sample, independent of pixel coverage.
	light = fullBright || appearance.z>0. ? vec3(1.) :
		sceneLight(center+cameraPos,normalize(vec3(.25,1.,.35)),0.);
	uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
	vec4 at = view * vec4(center, 1.);
	int kind = int(sprite.x);
	vec4 clip = projection*at;
	span = .5*viewportSize.y*projection[1][1]*centerSize.w/max(.001,clip.w);
	filterRadius = 0.;
	if (kind==13) {
		at.xyz += mat3(view)*vec3(uv.x-.5,0.,uv.y-.5)*centerSize.w;
	} else if (kind==12) {
		// Project the flight path onto the billboard, including perspective
		// convergence when flying straight into or away from the screen.
		vec3 path = mat3(view)*sprite.yzw;
		vec2 axis = path.xy + at.xy * (path.z / -at.z);
		float extent = length(axis);
		axis /= max(.001,extent);
		vec2 across = vec2(-axis.y,axis.x);
		at.xy += axis*(uv.x-.5)*centerSize.w*min(extent,1.)
			+ across*(uv.y-.5)*.043;
		light = mix(light,vec3(1.),.32);
	} else {
		float angle = sprite.w;
		if (kind>=2 && span<10.) {
			// Leave room for partial pixel coverage outside a tiny quad.
			float detail = smoothstep(4.,10.,span);
			uv = .5+(uv-.5)*(1.+(1.-detail)/max(.001,span));
			angle *= detail;
		}
		float c = cos(angle), s = sin(angle);
		// A billboard has constant clip w. Its texel footprint is known
		// even on triangles clipped by the viewport or a depth boundary.
		filterRadius = min(.49,4.*(abs(c)+abs(s))/max(.001,span));
		at.xy += mat2(c,s,-s,c) * (uv-.5) * centerSize.w;
	}
	gl_Position = projection * at;
}
