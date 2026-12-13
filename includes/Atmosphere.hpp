#pragma once

#include <array>
#include <fstream>
#include <sstream>
#include <string>

// Constants of the physical sky (shaders/postProcess/atmosphere.glsl), tuned live
// with the F3+T panel and kept in sky.cfg. Distances in km, coefficients per km;
// the scales multiply Earth's measured coefficients (Hillaire 2020).
struct AtmosphereParams {
	float rayleighScale = 1.0f;  // x (5.802, 13.558, 33.1)e-3: blue sky
	float rayleighHeight = 8.0f; // density halves every 0.69 x this
	float mieScale = 1.0f;       // x 3.996e-3 scattering, 4.4e-3 absorption: haze around the sun
	float mieHeight = 1.2f;
	float mieG = 0.8f;           // forward scattering of the haze
	float ozoneScale = 1.0f;     // x (0.650, 1.881, 0.085)e-3: the blue of twilight
	float multiScatter = 0.5f;   // cheap stand-in for light scattered more than once
	float sunIntensity = 20.0f;
	float moonIntensity = 0.6f;  // the moon's light, scattered like the sun's
	float exposure = 2.0f;       // radiance -> screen: 1 - exp(-L * exposure)
	float altitude = 0.2f;       // the eye at sea level, km
	float altitudeScale = 1.0f;  // km climbed per 1000 blocks above sea level
	float nightFloor = 1.0f;     // x the old night sky colour, so nights are not black
	float twilight = 0.85f;      // sunrise/sunset grade: orange, pink, deep blue (skyView.frag)
	// Clouds (shaders/postProcess/clouds.frag)
	float cloudScale = 800.0f;   // blocks per shape noise tile (4 cells: a cumulus ~ 200 blocks)
	float cloudDetail = 120.0f;  // blocks per detail noise tile
	float cloudDensity = 5.0f;
	float cloudAbsorption = 0.08f; // extinction per block at density 1
	float cloudLight = 0.08f;    // x sun/moon intensity: direct light on clouds
	float cloudAmbient = 1.0f;   // x the zenith sky colour
	float fogDensity = 1.0f;     // ground fog, x the weather's fog amount

	struct Field { const char *key; float AtmosphereParams::*value; float min, max, step; };
	static const std::array<Field, 21> &fields() {
		static const std::array<Field, 21> list{{
			{"rayleighScale", &AtmosphereParams::rayleighScale, 0.0f, 4.0f, 0.05f},
			{"rayleighHeight", &AtmosphereParams::rayleighHeight, 1.0f, 20.0f, 0.1f},
			{"mieScale", &AtmosphereParams::mieScale, 0.0f, 10.0f, 0.05f},
			{"mieHeight", &AtmosphereParams::mieHeight, 0.2f, 5.0f, 0.05f},
			{"mieG", &AtmosphereParams::mieG, 0.0f, 0.99f, 0.01f},
			{"ozoneScale", &AtmosphereParams::ozoneScale, 0.0f, 4.0f, 0.05f},
			{"multiScatter", &AtmosphereParams::multiScatter, 0.0f, 2.0f, 0.05f},
			{"sunIntensity", &AtmosphereParams::sunIntensity, 1.0f, 60.0f, 0.5f},
			{"moonIntensity", &AtmosphereParams::moonIntensity, 0.0f, 3.0f, 0.02f},
			{"exposure", &AtmosphereParams::exposure, 0.1f, 8.0f, 0.05f},
			{"altitude", &AtmosphereParams::altitude, 0.0f, 10.0f, 0.05f},
			{"altitudeScale", &AtmosphereParams::altitudeScale, 0.0f, 20.0f, 0.1f},
			{"nightFloor", &AtmosphereParams::nightFloor, 0.0f, 3.0f, 0.05f},
			{"twilight", &AtmosphereParams::twilight, 0.0f, 1.0f, 0.05f},
			{"cloudScale", &AtmosphereParams::cloudScale, 100.0f, 4000.0f, 10.0f},
			{"cloudDetail", &AtmosphereParams::cloudDetail, 20.0f, 600.0f, 5.0f},
			{"cloudDensity", &AtmosphereParams::cloudDensity, 0.0f, 20.0f, 0.1f},
			{"cloudAbsorption", &AtmosphereParams::cloudAbsorption, 0.005f, 0.5f, 0.005f},
			{"cloudLight", &AtmosphereParams::cloudLight, 0.0f, 0.3f, 0.005f},
			{"cloudAmbient", &AtmosphereParams::cloudAmbient, 0.0f, 4.0f, 0.05f},
			{"fogDensity", &AtmosphereParams::fogDensity, 0.0f, 5.0f, 0.05f},
		}};
		return list;
	}

	// key=value lines; unknown keys and bad values are skipped (defaults stay).
	void load(const std::string &path) {
		std::ifstream in(path);
		for (std::string line; std::getline(in, line);) {
			const size_t eq = line.find('=');
			if (eq == std::string::npos)
				continue;
			for (const Field &f : fields())
				if (line.compare(0, eq, f.key) == 0 && eq == std::string(f.key).size()) {
					std::istringstream v(line.substr(eq + 1));
					float x;
					if (v >> x && x >= f.min && x <= f.max)
						this->*f.value = x;
				}
		}
	}
	bool save(const std::string &path) const {
		std::ofstream out(path);
		for (const Field &f : fields())
			out << f.key << '=' << this->*f.value << '\n';
		return bool(out);
	}
};
