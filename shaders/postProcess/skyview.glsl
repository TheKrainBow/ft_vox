// The sky-view texture (skyView.frag): u = azimuth, v = sqrt(elevation / 90 deg),
// so the horizon gets most texels. Below the horizon gives the horizon's colour.
// Copied into fog.frag and skyGradient.frag (tests compile them without #include): keep in sync.
vec2 skyViewUV(vec3 dir)
{
	float elevation = asin(clamp(dir.y, 0.0, 1.0));
	return vec2(atan(dir.z, dir.x) / (2.0 * 3.14159265) + 0.5, sqrt(elevation / (0.5 * 3.14159265)));
}

vec3 sampleSkyView(sampler2D skyView, vec3 dir)
{
	return texture(skyView, skyViewUV(normalize(dir))).rgb;
}
