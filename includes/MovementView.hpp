#pragma once

#include <algorithm>

// Restart from the displayed value when the target changes mid-transition.
class ViewTransition {
	float _from, _value, _target;
	float _elapsed = 0.0f;
public:
	explicit ViewTransition(float initial) : _from(initial), _value(initial), _target(initial) {}
	float value() const { return _value; }
	void limitAbove(float limit) {
		if (_value > limit) {
			_from = _value = limit;
			_elapsed = 0.0f;
		}
	}
	float advance(float target, float dt, float duration) {
		if (_target != target) {
			_from = _value;
			_target = target;
			_elapsed = 0.0f;
		}
		_elapsed += dt;
		const float t = std::min(_elapsed / duration, 1.0f);
		_value = t == 1.0f ? target : _from + (target - _from) * t * t * (3.0f - 2.0f * t);
		return _value;
	}
};

inline float movementFovScale(bool sprinting, bool sneaking, float sneakScale, float intensity)
{
	const float scale = sneaking ? sneakScale : sprinting ? 1.15f : 1.0f;
	return 1.0f + (scale - 1.0f) * intensity;
}
