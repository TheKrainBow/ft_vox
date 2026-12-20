#version 430 core
// The clouds (clouds.frag, maybe at half resolution) over the frame.
in vec2 texCoords;
out vec4 FragColor;
uniform sampler2D screenTexture;
uniform sampler2D cloudTexture; // premultiplied colour, coverage
uniform sampler2D depthTexture;
uniform sampler2D liquidDepth;
uniform mat4 inverseProjection;
uniform mat3 invViewRot;
uniform float layerOffset; // signed height from the camera to the nearest cloud boundary

void main()
{
	vec3 scene = texture(screenTexture, texCoords).rgb;
	vec4 cloud = texture(cloudTexture, texCoords);
	// A filtered half-resolution cloud sample may belong to the sky beside a
	// blade of grass. Keep surfaces in front of the cloud layer unobscured.
	if (layerOffset != 0.0 && cloud.a > 0.0) {
		float depth = min(texture(depthTexture, texCoords).r, texture(liquidDepth, texCoords).r);
		vec4 viewPos = inverseProjection * vec4(texCoords * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
		float height = (invViewRot * viewPos.xyz).y / viewPos.w;
		if (depth < 0.99999 && height * sign(layerOffset) < abs(layerOffset))
			cloud = vec4(0.0);
	}
	vec3 color = scene * (1.0 - cloud.a) + cloud.rgb;
	// Inside the layer, shallow opacity gradients can round to visible contours
	// on the 8-bit scene target. Dither by at most half a colour level.
	if (layerOffset == 0.0 && cloud.a > 0.0 && cloud.a < 1.0) {
		float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
		color += (noise - 0.5) / 255.0;
	}
	FragColor = vec4(color, 1.0);
}
