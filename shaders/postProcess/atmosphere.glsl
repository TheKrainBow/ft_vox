// Single-scattering physical atmosphere (Rayleigh + Mie + ozone), in km.
// Constants come from AtmosphereParams (includes/Atmosphere.hpp, F3+T panel).
uniform vec3 rayleighScattering; // per km, already scaled
uniform float rayleighHeight;
uniform float mieScattering;
uniform float mieAbsorption;
uniform float mieHeight;
uniform float mieG;
uniform vec3 ozoneAbsorption;
uniform float multiScatter;
uniform float viewerAltitude; // km above the ground

const float PLANET_RADIUS = 6360.0;
const float ATMOSPHERE_RADIUS = 6460.0;
const float PI = 3.14159265358979;

// Distances along rd to the sphere of radius r around the origin; x < 0 when behind or missed.
vec2 raySphere(vec3 ro, vec3 rd, float r)
{
	float b = dot(ro, rd);
	float c = dot(ro, ro) - r * r;
	float d = b * b - c;
	if (d < 0.0) return vec2(-1.0);
	float s = sqrt(d);
	return vec2(-b - s, -b + s);
}

void atmosphereMedium(float h, out vec3 rayleigh, out float mie, out vec3 extinction)
{
	float densityR = exp(-h / rayleighHeight);
	float densityM = exp(-h / mieHeight);
	float densityO = max(0.0, 1.0 - abs(h - 25.0) / 15.0); // ozone layer around 25 km
	rayleigh = rayleighScattering * densityR;
	mie = mieScattering * densityM;
	extinction = rayleigh + vec3(mie + mieAbsorption * densityM) + ozoneAbsorption * densityO;
}

// Light left from a light source above the atmosphere when it reaches p.
vec3 transmittanceTo(vec3 p, vec3 l)
{
	if (raySphere(p, l, PLANET_RADIUS).x > 0.0) return vec3(0.0); // behind the planet
	float t = raySphere(p, l, ATMOSPHERE_RADIUS).y;
	const int STEPS = 8;
	float dt = t / float(STEPS);
	vec3 depth = vec3(0.0);
	for (int i = 0; i < STEPS; ++i) {
		vec3 r; float m; vec3 e;
		atmosphereMedium(length(p + l * (float(i) + 0.5) * dt) - PLANET_RADIUS, r, m, e);
		depth += e * dt;
	}
	return exp(-depth);
}

float phaseRayleigh(float c) { return 3.0 / (16.0 * PI) * (1.0 + c * c); }

float phaseMie(float c, float g) // Cornette-Shanks
{
	float g2 = g * g;
	return 3.0 / (8.0 * PI) * (1.0 - g2) * (1.0 + c * c) / ((2.0 + g2) * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

// Light scattered toward the eye along dir by two light sources (sun and moon).
vec3 skyRadiance(vec3 dir, vec3 sunDir, float sunIntensity, vec3 moonDir, float moonIntensity)
{
	vec3 ro = vec3(0.0, PLANET_RADIUS + viewerAltitude, 0.0);
	float tMax = raySphere(ro, dir, ATMOSPHERE_RADIUS).y;
	float ground = raySphere(ro, dir, PLANET_RADIUS).x;
	if (ground > 0.0) tMax = ground;
	const int STEPS = 32;
	float dt = tMax / float(STEPS);
	float cosSun = dot(dir, sunDir), cosMoon = dot(dir, moonDir);
	vec3 transmittance = vec3(1.0), radiance = vec3(0.0);
	for (int i = 0; i < STEPS; ++i) {
		vec3 p = ro + dir * (float(i) + 0.5) * dt;
		vec3 r; float m; vec3 e;
		atmosphereMedium(length(p) - PLANET_RADIUS, r, m, e);
		vec3 sunLight = transmittanceTo(p, sunDir) * sunIntensity;
		vec3 moonLight = transmittanceTo(p, moonDir) * moonIntensity;
		vec3 scattered = (r * phaseRayleigh(cosSun) + m * phaseMie(cosSun, mieG)) * sunLight
			+ (r * phaseRayleigh(cosMoon) + m * phaseMie(cosMoon, mieG)) * moonLight
			+ (r + m) * (sunLight + moonLight) * multiScatter / (4.0 * PI);
		vec3 stepTransmittance = exp(-e * dt);
		// Integrated over the step (Hillaire 2015): exact for constant medium within it.
		radiance += transmittance * (scattered - scattered * stepTransmittance) / max(e, vec3(1e-7));
		transmittance *= stepTransmittance;
	}
	return radiance;
}
