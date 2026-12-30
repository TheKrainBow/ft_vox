#pragma once

#include <glm/glm.hpp>
#include <optional>

enum class SwingAction { Break, Place, Attack };

// Offsets from the resting grip in camera space. The wrist turns the tool
// around the hand, slightly behind the shoulder on a mining stroke.
struct ArmMotion {
	glm::vec3 offset{0.0f};
	float yaw = 0, pitch = 0, roll = 0, wrist = 0, wristYaw = 0; // degrees
};

inline ArmMotion swingMotion(SwingAction action, float t, bool empty)
{
	auto pulse = [t](float start, float peak, float end) {
		return glm::smoothstep(start, peak, t) - glm::smoothstep(peak, end, t);
	};

	// Push a block straight out, then settle back without a wind-up.
	if (action == SwingAction::Place) {
		const float push = pulse(0, .28f, .8f);
		return {{-.03f * push, .025f * push, -.075f * push}, 8 * push, 18 * push, -3 * push, -12 * push};
	}

	const float reach = pulse(.1f, .43f, 1);
	if (empty) {
		// Bring the bare fist up from below the frame and punch along the sight line.
		const float raise = pulse(0, .34f, 1);
		return {{-.08f * reach, .045f * reach, -.08f * reach},
			16 * reach, 29 * raise + 6 * reach, -7 * reach, 0};
	}
	const float lift = pulse(0, .24f, .58f);
	const float across = pulse(.2f, .53f, 1);
	if (action == SwingAction::Attack)
		return {{-.08f * reach, .04f * reach, -.06f * reach},
			23 * across - 5 * lift, 22 * reach + 9 * lift, -11 * across, -38 * across, 26 * across};

	const float chop = pulse(.26f, .54f, .94f);
	return {{-.06f * reach, .03f * reach, -.07f * reach},
		13 * reach - 4 * lift, 16 * lift + 21 * reach - 7 * chop, -5 * across, 10 * lift - 32 * chop, 22 * reach};
}

// A fresh click can interrupt the return stroke. Blend from the actual pose
// over the first 90 ms so the hand doesn't snap back to rest between clicks.
inline ArmMotion firstPersonMotion(SwingAction action, float t, bool empty, const std::optional<ArmMotion> &from)
{
	if (t < 0) return {};
	ArmMotion m = swingMotion(action, t, empty);
	if (empty) // Hide the fist between punches, including after placing the last block.
		m.offset.y -= .85f * (1 - glm::smoothstep(0.f, .28f, t) + glm::smoothstep(.55f, 1.f, t));
	if (!from || t >= .2f) return m;
	const float blend = glm::smoothstep(0.f, .2f, t);
	return {glm::mix(from->offset, m.offset, blend), glm::mix(from->yaw, m.yaw, blend),
		glm::mix(from->pitch, m.pitch, blend), glm::mix(from->roll, m.roll, blend),
		glm::mix(from->wrist, m.wrist, blend), glm::mix(from->wristYaw, m.wristYaw, blend)};
}
