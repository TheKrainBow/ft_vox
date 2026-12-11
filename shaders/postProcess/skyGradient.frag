#version 430 core
in vec2 texCoords;
out vec4 FragColor;
uniform mat4 invProjection;
uniform mat3 invViewRot;
uniform vec3 skyTopColor;
uniform vec3 skyHorizonColor;
uniform bool physicalSky; // else the old two-colour gradient
uniform sampler2D skyView;

// Copy of skyview.glsl: tests/water_lighting.cpp compiles this file without #include.
vec2 skyViewUV(vec3 dir)
{
	float elevation = asin(clamp(dir.y, 0.0, 1.0));
	return vec2(atan(dir.z, dir.x) / (2.0 * 3.14159265) + 0.5, sqrt(elevation / (0.5 * 3.14159265)));
}

vec3 sampleSkyView(sampler2D skyView, vec3 dir)
{
	return texture(skyView, skyViewUV(normalize(dir))).rgb;
}

void main() {
	vec4 ray = invProjection * vec4(texCoords*2.0-1.0,1.0,1.0);
	vec3 direction = normalize(invViewRot * ray.xyz);
	if (physicalSky) {
		FragColor = vec4(sampleSkyView(skyView, direction), 1.0);
		return;
	}
	float height = pow(clamp(direction.y,0.0,1.0),0.55);
	FragColor = vec4(mix(skyHorizonColor,skyTopColor,height),1.0);
}
