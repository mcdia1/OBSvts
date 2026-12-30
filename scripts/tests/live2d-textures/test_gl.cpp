/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DTexture.hpp"
#include <EGL/egl.h>
#include <QTemporaryDir>
#include <cassert>
#include <cstdio>

// No competing graphics owner in this single-threaded test.
static bool held = true;
void obs_leave_graphics()
{
	assert(held);
	held = false;
}
void obs_enter_graphics()
{
	assert(!held);
	held = true;
}

int main()
{
	using namespace live2d;
	auto display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	assert(eglInitialize(display, nullptr, nullptr));
	EGLConfig config;
	EGLint count;
	const EGLint attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
	assert(eglChooseConfig(display, attrs, &config, 1, &count) && count);
	const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
	auto context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
	assert(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
	printf("Renderer %s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
	QTemporaryDir dir;
	assert(dir.isValid());
	GLuint fbo;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glViewport(5, 6, 99, 55);
	glEnable(GL_SCISSOR_TEST);
	glActiveTexture(GL_TEXTURE3);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 128);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
	glPixelStorei(GL_UNPACK_SKIP_PIXELS, 1);
	QList<GLuint> names;
	const QSize sizes[] = {{2048, 2048}, {4096, 2048}, {4096, 4096}, {4096, 4096}, {4097, 4096}};
	for (int i = 0; i < 5; ++i) {
		auto size = sizes[i];
		Texture t{dir.filePath(QStringLiteral("贴图 %1.png").arg(i)), size.width(), size.height()};
		{
			QImage image(size, QImage::Format_RGBA8888);
			image.fill(Qt::transparent);
			for (int y = 0; y < t.height; ++y) {
				image.setPixelColor(t.width - 1, y, QColor(255, i * 40, 0, 128));
			}
			assert(image.save(t.path, "PNG"));
		}
		auto error = uploadTexture(t, names);
		assert(held);
		if (t.width > 4096) {
			assert(!error.isEmpty() && names.size() == 2);
			break;
		}
		if (!error.isEmpty()) {
			fprintf(stderr, "%s\n", qUtf8Printable(error));
		}
		assert(error.isEmpty());
		GLint value, viewport[4];
		glGetIntegerv(GL_VIEWPORT, viewport);
		assert(viewport[0] == 5 && viewport[1] == 6 && viewport[2] == 99 && viewport[3] == 55);
		glGetIntegerv(GL_FRAMEBUFFER_BINDING, &value);
		assert(GLuint(value) == fbo && glIsEnabled(GL_SCISSOR_TEST));
		glGetIntegerv(GL_ACTIVE_TEXTURE, &value);
		assert(value == GL_TEXTURE3);
		glGetIntegerv(GL_UNPACK_ROW_LENGTH, &value);
		assert(value == 128);
		glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &value);
		assert(value == 1);
		for (int j = 0; j < names.size(); ++j) {
			glBindTexture(GL_TEXTURE_2D, names[j]);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &value);
			assert(value == 0); // Cubism R6 must be able to sample a single-level texture.
			glBindTexture(GL_TEXTURE_2D, 0);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, names[j], 0);
			assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
			unsigned char pixels[8] = {};
			glReadPixels(t.width - 2, t.height - 1, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
			assert(glGetError() == GL_NO_ERROR);
			assert(pixels[3] == 0 && pixels[4] == 128 && pixels[5] == (i + 1 - names.size() + j) * 20 &&
			       pixels[6] == 0 && pixels[7] == 128);
		}
		printf("Verified %d x %d, %d resident texture(s)\n", t.width, t.height, int(names.size()));
		if (i < 2) {
			glDeleteTextures(names.size(), names.constData());
			names.clear();
		}
	}
	glDeleteTextures(names.size(), names.constData());
	glDeleteFramebuffers(1, &fbo);
	assert(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
	assert(eglDestroyContext(display, context));
	assert(eglTerminate(display));
	puts("PASS original-size GLES upload, state restore, premultiplication and 4097 rejection");
}
