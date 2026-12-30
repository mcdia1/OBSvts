/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "Live2DModels.hpp"
#include <obs.h>
#include <GLES3/gl31.h>
#include <QFile>
#include <QImage>
#ifdef __ANDROID__
#include <QtPng/png.h>
#else
#include <png.h>
#endif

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

// Decode with libpng directly. Qt's process-wide image allocation limit can reject
// 8192² RGBA, and decoding and converting full-size copies would waste 512 MiB.
struct TexturePng {
	png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
	png_infop info = png ? png_create_info_struct(png) : nullptr;
	int passes = 0;

	TexturePng() = default;
	TexturePng(const TexturePng &) = delete;
	TexturePng &operator=(const TexturePng &) = delete;
	~TexturePng()
	{
		if (png)
			png_destroy_read_struct(&png, &info, nullptr);
	}

	// Each libpng operation has a local error boundary. No C++ objects with
	// destructors are created between setjmp and a possible png_error.
	bool begin(QFile &file, const Texture &t)
	{
		if (!info)
			return false;
		if (setjmp(png_jmpbuf(png)))
			return false;
		png_set_read_fn(png, &file, [](png_structp input, png_bytep dest, png_size_t bytes) {
			auto *source = static_cast<QFile *>(png_get_io_ptr(input));
			if (source->read(reinterpret_cast<char *>(dest), qint64(bytes)) != qint64(bytes))
				png_error(input, "Short PNG read");
		});
		png_set_user_limits(png, maxTextureSide, maxTextureSide);
		png_set_chunk_malloc_max(png, 8 * 1024 * 1024);
		png_read_info(png, info);
		if (png_get_image_width(png, info) != png_uint_32(t.width) ||
		    png_get_image_height(png, info) != png_uint_32(t.height))
			return false;
		const auto color = png_get_color_type(png, info);
		png_set_expand(png);
		png_set_strip_16(png);
		if (!(color & PNG_COLOR_MASK_COLOR))
			png_set_gray_to_rgb(png);
		if (!(color & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
			png_set_add_alpha(png, 255, PNG_FILLER_AFTER);
		passes = png_set_interlace_handling(png);
		png_read_update_info(png, info);
		return png_get_bit_depth(png, info) == 8 && png_get_rowbytes(png, info) == size_t(t.width) * 4;
	}

	bool read(uchar *pixels, int stride, int rows, bool last)
	{
		if (setjmp(png_jmpbuf(png)))
			return false;
		for (int i = 0; i < rows; ++i)
			png_read_row(png, pixels + i * stride, nullptr);
		if (last)
			png_read_end(png, nullptr);
		return true;
	}
};

// The caller owns all generated names, including partially uploaded textures on failure.
inline QString uploadTexture(const Texture &t, QList<GLuint> &textures)
{
	if (!supportedTextureSize(t.width, t.height))
		return QStringLiteral("贴图宽高均须在 %1 至 %2 像素之间").arg(minTextureSide).arg(maxTextureSide);
	GLint limit = 0, minor = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
	glGetIntegerv(GL_MINOR_VERSION, &minor);
	if (minor < 1)
		return QStringLiteral("核验纹理需要 OpenGL ES 3.1");
	if (t.width > limit || t.height > limit)
		return QStringLiteral("超出 GPU 上限 %1").arg(limit);

	// Non-interlaced images use at most 4 MiB of staging memory. Adam7 needs
	// previous passes in their original layout and uses one full RGBA buffer.
	constexpr int block = 128;
	TexturePng decoder;
	QFile file(t.path);
	QImage image;
	{
		DecodeScope outside;
		if (!file.open(QIODevice::ReadOnly) || !decoder.begin(file, t))
			return QStringLiteral("PNG 文件无效、不可读或尺寸已变化");
		image = QImage(t.width, decoder.passes == 1 ? block : t.height, QImage::Format_RGBA8888);
		if (image.isNull())
			return QStringLiteral("贴图解码内存不足");
		if (decoder.passes > 1) {
			image.fill(Qt::transparent);
			for (int pass = 1; pass < decoder.passes; ++pass) {
				if (!decoder.read(image.bits(), t.width * 4, t.height, false))
					return QStringLiteral("交错 PNG 解码失败");
			}
		}
	}

	textures.append(0);
	auto &id = textures.last();
	{
		GLState restore;
		glGenTextures(1, &id);
		if (!id)
			return QStringLiteral("无法创建 GPU 贴图");
		glBindTexture(GL_TEXTURE_2D, id);
		// Cubism R6 selects a mipmap filter. Keep only the original level resident.
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, t.width, t.height);
		GLint w = 0, h = 0;
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
		const auto error = glGetError();
		if (error == GL_OUT_OF_MEMORY)
			return QStringLiteral("GPU 内存不足");
		if (error || w != t.width || h != t.height)
			return QStringLiteral("原尺寸分配失败，GL %1").arg(error);
	}
	for (int y = 0; y < t.height; y += block) {
		const int count = qMin(block, t.height - y);
		auto *pixels = image.scanLine(decoder.passes == 1 ? 0 : y);
		{
			DecodeScope outside;
			if (!decoder.read(pixels, t.width * 4, count, y + count == t.height))
				return QStringLiteral("PNG 解码失败，请检查文件是否完整");
			for (int i = 0; i < count * t.width * 4; i += 4) {
				const int a = pixels[i + 3];
				for (int c = 0; c < 3; ++c)
					pixels[i + c] = uchar((pixels[i + c] * a + 127) / 255);
			}
		}
		GLState restore;
		glBindTexture(GL_TEXTURE_2D, id);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, t.width, count, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
		const auto error = glGetError();
		if (error == GL_OUT_OF_MEMORY)
			return QStringLiteral("GPU 内存不足");
		if (error)
			return QStringLiteral("原尺寸上传失败，GL %1").arg(error);
	}
	return {};
}
} // namespace live2d
