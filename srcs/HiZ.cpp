#include "HiZ.hpp"
#include <algorithm>

void HiZ::destroy()
{
	if (_program) glDeleteProgram(_program);
	if (_depthFbo) glDeleteFramebuffers(1, &_depthFbo);
	if (_depthTex) glDeleteTextures(1, &_depthTex);
	if (_tex) glDeleteTextures(1, &_tex);
	_program = _depthFbo = _depthTex = _tex = 0;
	_w = _h = _levels = 0;
}

void HiZ::resize(int width, int height)
{
	if (_depthFbo) glDeleteFramebuffers(1, &_depthFbo);
	if (_depthTex) glDeleteTextures(1, &_depthTex);
	if (_tex) glDeleteTextures(1, &_tex);
	_w = width;
	_h = height;

	// Single-sample copy of the scene depth (a multisampled one cannot be fetched as sampler2D).
	glCreateTextures(GL_TEXTURE_2D, 1, &_depthTex);
	glTextureStorage2D(_depthTex, 1, GL_DEPTH_COMPONENT24, _w, _h);
	glTextureParameteri(_depthTex, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTextureParameteri(_depthTex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glCreateFramebuffers(1, &_depthFbo);
	glNamedFramebufferTexture(_depthFbo, GL_DEPTH_ATTACHMENT, _depthTex, 0);
	glNamedFramebufferDrawBuffer(_depthFbo, GL_NONE);
	glNamedFramebufferReadBuffer(_depthFbo, GL_NONE);

	// GL mip sizes round down: the last texel of a level also covers the odd
	// row or column left over below it (hiz_build.glsl).
	const int w0 = (_w + 1) / 2, h0 = (_h + 1) / 2;
	_levels = 1;
	for (int m = std::max(w0, h0); m > 1; m /= 2) ++_levels;
	glCreateTextures(GL_TEXTURE_2D, 1, &_tex);
	glTextureStorage2D(_tex, _levels, GL_R32F, w0, h0);
	glTextureParameteri(_tex, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
	glTextureParameteri(_tex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

void HiZ::build(GLuint srcFbo, int width, int height)
{
	if (width <= 0 || height <= 0) return;
	if (!_program) {
		_program = compileComputeShader("shaders/compute/hiz_build.glsl");
		_locFromDepth = glGetUniformLocation(_program, "fromDepth");
		_locSrcSize = glGetUniformLocation(_program, "srcSize");
		_locDstSize = glGetUniformLocation(_program, "dstSize");
		_locDepthTex = glGetUniformLocation(_program, "depthTex");
	}
	if (width != _w || height != _h) resize(width, height);

	glBlitNamedFramebuffer(srcFbo, _depthFbo, 0, 0, _w, _h, 0, 0, _w, _h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

	GLint prev = 0;
	glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
	glUseProgram(_program);
	glBindTextureUnit(7, _depthTex);
	glUniform1i(_locDepthTex, 7);
	int srcW = _w, srcH = _h;
	for (int level = 0; level < _levels; ++level) {
		const int dstW = level == 0 ? (srcW + 1) / 2 : std::max(srcW / 2, 1);
		const int dstH = level == 0 ? (srcH + 1) / 2 : std::max(srcH / 2, 1);
		glUniform1i(_locFromDepth, level == 0);
		glUniform2i(_locSrcSize, srcW, srcH);
		glUniform2i(_locDstSize, dstW, dstH);
		glBindImageTexture(0, _tex, std::max(level - 1, 0), GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
		glBindImageTexture(1, _tex, level, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
		glDispatchCompute(GLuint((dstW + 7) / 8), GLuint((dstH + 7) / 8), 1);
		glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
		srcW = dstW;
		srcH = dstH;
	}
	glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
	glBindTextureUnit(7, 0);
	glUseProgram(GLuint(prev));
	glBindFramebuffer(GL_FRAMEBUFFER, srcFbo);
}
