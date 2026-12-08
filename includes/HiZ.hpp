#pragma once
#include "ft_vox.hpp"

// Occlusion depth pyramid of the main view. Level 0 is half the screen size;
// each texel holds the farthest depth under it, so a box whose nearest depth
// is behind it over the box's screen rectangle is hidden (frustum_cull.glsl).
class HiZ {
public:
	~HiZ() { destroy(); }
	// Copies the depth of srcFbo (multisampled or not, DEPTH_COMPONENT24) and
	// builds the pyramid. Leaves srcFbo bound and the previous program in use.
	void build(GLuint srcFbo, int width, int height);
	void destroy();
	GLuint texture() const { return _tex; }
	int levels() const { return _levels; }
	int width() const { return _w; }
	int height() const { return _h; }
private:
	void resize(int width, int height);
	GLuint _program = 0, _depthFbo = 0, _depthTex = 0, _tex = 0;
	GLint _locFromDepth = -1, _locSrcSize = -1, _locDstSize = -1, _locDepthTex = -1;
	int _w = 0, _h = 0, _levels = 0;
};
