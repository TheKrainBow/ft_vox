#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

// Math that gives the same bits on every platform, for world generation:
// clients and server generate the same world from the seed (docs/adr/0001-multiplayer.md).
// Only +, -, *, / and floor (exact in IEEE 754); libm's sin/cos differ between glibc and MinGW.
// -std=c++17 keeps GCC from fusing a*b+c into FMA, which would change results per CPU.
namespace detmath {

inline uint64_t splitmix64(uint64_t v) {
	v += 0x9E3779B97F4A7C15ull;
	v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
	v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
	return v ^ (v >> 31);
}

// Same permutation for a seed on every standard library (std::shuffle is implementation-defined).
template <typename It>
void shuffle(It first, It last, uint64_t seed) {
	std::size_t n = std::size_t(last - first);
	uint64_t state = seed;
	for (std::size_t i = n; i > 1; --i) {
		state = splitmix64(state);
		std::size_t j = std::size_t(state % i);
		auto tmp = first[i - 1];
		first[i - 1] = first[j];
		first[j] = tmp;
	}
}

inline double sin(double x) {
	const double pi = 3.14159265358979323846;
	const double twoPi = 6.28318530717958647692;
	x -= std::floor(x / twoPi + 0.5) * twoPi; // [-pi, pi]
	if (x > pi / 2) x = pi - x;               // sin(pi - x) = sin(x)
	else if (x < -pi / 2) x = -pi - x;
	double x2 = x * x;
	// Taylor series to x^13: error below 1e-11 on [-pi/2, pi/2].
	return x * (1.0 + x2 * (-1.0 / 6 + x2 * (1.0 / 120 + x2 * (-1.0 / 5040 + x2 * (1.0 / 362880
		+ x2 * (-1.0 / 39916800 + x2 * (1.0 / 6227020800.0)))))));
}

inline double cos(double x) { return detmath::sin(x + 1.57079632679489661923); }
inline float sinf(float x) { return float(detmath::sin(double(x))); }

}
