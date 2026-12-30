/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "Live2DModels.hpp"
#include <obs.h>
#include <GLES3/gl31.h>
#include <QImageReader>

namespace live2d {
// Cubism restores its own blend, program and attribute enables. Isolate client arrays from
// OBS's VAO and restore the extra framebuffer, sampler and transfer state used by this adapter.
struct GLState {
	GLint draw, read, viewport[4], vao, unit, pack, unpack, row, packRow;
	// Model texture, clipping mask, and the 5-r.6 destination blend texture.
	GLint textures[3], samplers[3], blendRgb, blendAlpha;
	GLfloat clear[4];
	static constexpr GLenum transfers[] = {GL_PACK_ALIGNMENT, GL_UNPACK_ALIGNMENT,   GL_PACK_SKIP_PIXELS,
					       GL_PACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS};
	GLint saved[std::size(transfers)];
	GLboolean scissor, mask[4];

	GLState()
	{
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
		glGetIntegerv(GL_VIEWPORT, viewport);
		glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
		glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
		for (size_t i = 0; i < std::size(textures); ++i) {
			glActiveTexture(GL_TEXTURE0 + i);
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[i]);
			glGetIntegerv(GL_SAMPLER_BINDING, &samplers[i]);
			glBindSampler(i, 0);
		}
		glActiveTexture(GL_TEXTURE0);
		glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendRgb);
		glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendAlpha);
		glBlendEquation(GL_FUNC_ADD);
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
		glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
		glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row);
		glGetIntegerv(GL_PACK_ROW_LENGTH, &packRow);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		for (size_t i = 0; i < std::size(transfers); ++i) {
			glGetIntegerv(transfers[i], &saved[i]);
			glPixelStorei(transfers[i], i < 2 ? 4 : 0);
		}
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		glPixelStorei(GL_PACK_ROW_LENGTH, 0);
		glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
		glGetBooleanv(GL_COLOR_WRITEMASK, mask);
		scissor = glIsEnabled(GL_SCISSOR_TEST);
		glDisable(GL_SCISSOR_TEST);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glBindVertexArray(0);
	}
	~GLState()
	{
		glBindVertexArray(vao);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
		glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
		for (size_t i = 0; i < std::size(textures); ++i) {
			glActiveTexture(GL_TEXTURE0 + i);
			glBindTexture(GL_TEXTURE_2D, textures[i]);
			glBindSampler(i, samplers[i]);
		}
		glActiveTexture(unit);
		glBlendEquationSeparate(blendRgb, blendAlpha);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
		for (size_t i = 0; i < std::size(transfers); ++i) {
			glPixelStorei(transfers[i], saved[i]);
		}
		glPixelStorei(GL_UNPACK_ROW_LENGTH, row);
		glPixelStorei(GL_PACK_ROW_LENGTH, packRow);
		glClearColor(clear[0], clear[1], clear[2], clear[3]);
		glColorMask(mask[0], mask[1], mask[2], mask[3]);
		if (scissor) {
			glEnable(GL_SCISSOR_TEST);
		}
	}
};

// Worker owns the candidate. Don't hold the shared OBS graphics context during disk/PNG work.
struct DecodeScope {
	DecodeScope() { obs_leave_graphics(); }
	~DecodeScope() { obs_enter_graphics(); }
};

// The caller owns all generated names, including partially uploaded textures on failure.
inline QString uploadTexture(const Texture &t, QList<GLuint> &textures)
{
	if (t.width < 1 || t.height < 1 || t.width > 4096 || t.height > 4096) {
		return QStringLiteral("贴图尺寸应在 1 至 4096 像素之间");
	}
	GLint limit = 0, minor = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
	glGetIntegerv(GL_MINOR_VERSION, &minor);
	if (minor < 1) {
		return QStringLiteral("核验纹理需要 OpenGL ES 3.1");
	}
	if (t.width > limit || t.height > limit) {
		return QStringLiteral("超出 GPU 上限 %1").arg(limit);
	}
	QImage image;
	{
		DecodeScope outside;
		QImageReader reader(t.path, "png");
		reader.setAutoTransform(false);
		if (reader.size() != QSize(t.width, t.height)) {
			return QStringLiteral("PNG 尺寸发生变化");
		}
		image = reader.read().convertToFormat(QImage::Format_RGBA8888_Premultiplied);
		if (image.isNull() || image.size() != QSize(t.width, t.height)) {
			return QStringLiteral("解码失败或内存不足：") + reader.errorString();
		}
	}
	GLState restore;
	textures.append(0);
	auto &id = textures.last();
	glGenTextures(1, &id);
	glBindTexture(GL_TEXTURE_2D, id);
	// Cubism R6 switches to trilinear filtering on every draw. Our only resident
	// level is the full-size image. Keep the texture complete without extra mip storage.
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.constBits());
	GLint w = 0, h = 0;
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
	GLenum error = glGetError();
	if (error == GL_OUT_OF_MEMORY) {
		return QStringLiteral("GPU 内存不足");
	}
	if (error || !id || w != t.width || h != t.height) {
		return QStringLiteral("原尺寸上传失败，GL %1").arg(error);
	}
	return {};
}
} // namespace live2d
