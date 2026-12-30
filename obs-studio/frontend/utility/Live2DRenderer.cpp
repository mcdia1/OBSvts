/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DRenderer.hpp"
#include <obs.h>
#include <util/platform.h>
#include <QPainter>
#include <atomic>
#include <memory>

#ifdef OBS_CUBISM
#include "Live2DCubism.hpp"
#include "Live2DAndroid.hpp"
#endif

namespace live2d {
namespace {

struct Graphics {
	Graphics() { obs_enter_graphics(); }
	~Graphics() { obs_leave_graphics(); }
};

struct Avatar {
	gs_texture_t *texture = nullptr;
	bool marker = false;
	uint64_t previous = 0;
	uint64_t frames = 0;
	int fps = 24;
#ifdef OBS_CUBISM
	std::unique_ptr<CubismRig> rig;
#endif
	~Avatar()
	{
#ifdef OBS_CUBISM
		rig.reset();
#endif
		if (texture) {
			gs_texture_destroy(texture);
		}
	}
};

// Accessed only with the OBS graphics lock, including video_render.
std::unique_ptr<Avatar> current, candidate;
std::atomic<unsigned> generation{0};
std::atomic<qint64> renderedSession{0};

QImage testPattern(int size)
{
	QImage image(size, size, QImage::Format_RGBA8888_Premultiplied);
	image.fill(Qt::transparent);
	QPainter p(&image);
	p.setRenderHint(QPainter::Antialiasing);
	p.scale(size / 100., size / 100.);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(20, 48, 70, 175));
	p.drawEllipse(6, 6, 88, 88);
	p.setPen(QPen(QColor(77, 240, 205), 3));
	p.drawEllipse(10, 10, 80, 80);
	p.setBrush(Qt::white);
	p.setPen(Qt::NoPen);
	p.drawPolygon(QPolygon{{50, 18}, {68, 43}, {56, 43}, {56, 66}, {44, 66}, {44, 43}, {32, 43}});
	p.setBrush(QColor(255, 176, 85));
	p.drawEllipse(45, 73, 10, 10);
	return image;
}

void render(void *, gs_effect_t *)
{
	auto *avatar = current.get();
	if (!avatar || !avatar->texture) {
		return;
	}
#ifdef OBS_CUBISM
	const auto now = os_gettime_ns();
	if (avatar->rig && now >= avatar->previous) {
		Signals data;
		const auto session = sessionId();
		const bool tracked = session && latestFace(data);
		if (!avatar->rig->draw(tracked ? &data : nullptr, nullptr)) {
			renderedSession = 0;
			return;
		}
		const uint64_t step = 1000000000ULL / avatar->fps;
		avatar->previous = std::max(now, avatar->previous + step);
		if (avatar->previous == now) {
			avatar->previous += step;
		}
		renderedSession = tracked ? session : 0;
		if (++avatar->frames % (5 * avatar->fps) == 1) {
			blog(LOG_INFO, "[Live2D] frame=%llu tracked=%d", (unsigned long long)avatar->frames, tracked);
		}
	}
#endif
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	obs_source_draw(avatar->texture, 0, 0, canvas, canvas, !avatar->marker);
	gs_blend_state_pop();
}
} // namespace

void registerSource()
{
	obs_source_info info{};
	info.id = sourceId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_DO_NOT_DUPLICATE | OBS_SOURCE_CAP_DONT_SHOW_PROPERTIES;
	info.get_name = [](void *) {
		return "Live2D";
	};
	info.create = [](obs_data_t *, obs_source_t *source) -> void * {
		return source;
	};
	info.destroy = [](void *) {
	};
	info.get_width = info.get_height = [](void *) -> uint32_t {
		return canvas;
	};
	info.video_render = render;
	obs_register_source(&info);
}

unsigned newRequest()
{
	const auto id = ++generation;
	Graphics lock;
	candidate.reset();
	return id;
}

Preview prepare(unsigned request, const Model &model, bool marker, bool balanced)
{
	Preview out;
	if (!marker && !model.valid()) {
		out.error = model.errors.join('\n');
		return out;
	}
	if (request != generation) {
		return out;
	}
	const int size = balanced ? canvas : 512;
	Graphics lock;
	if (request != generation) {
		return out;
	}
	candidate.reset();
	auto next = std::make_unique<Avatar>();
	next->marker = marker;
	next->fps = balanced ? 30 : 24;
	if (marker) {
		out.image = testPattern(size);
		if (out.image.isNull()) {
			out.error = QStringLiteral("测试图内存不足");
			return out;
		}
		const uint8_t *data = out.image.constBits();
		next->texture = gs_texture_create(size, size, GS_RGBA, 1, &data, 0);
	} else {
#ifdef OBS_CUBISM
		// Cubism already emits premultiplied display-space RGBA. Avoid a second sRGB encode.
		next->texture = gs_texture_create(size, size, GS_RGBA_UNORM, 1, nullptr, GS_RENDER_TARGET);
		if (next->texture) {
			next->rig = loadCubism(model, next->texture, out);
			if (!next->rig || out.image.isNull()) {
				return out;
			}
		}
#else
		out.error = QStringLiteral("此构建未接入 Cubism Native SDK。可检查模型文件或使用透明测试图。");
		return out;
#endif
	}
	if (!next->texture) {
		out.error = QStringLiteral("无法分配人物纹理，请检查 GPU 内存");
		out.image = {};
	} else if (request == generation) {
		candidate = std::move(next);
	}
	return out;
}

bool apply(unsigned request, const QStringList &bindings, int expression)
{
	Graphics lock;
	if (request != generation || !candidate) {
		return false;
	}
#ifdef OBS_CUBISM
	if (candidate->rig) {
		candidate->rig->configure(bindings, expression);
	}
#else
	Q_UNUSED(bindings);
	Q_UNUSED(expression);
#endif
	current = std::move(candidate);
	renderedSession = 0;
	return true;
}

bool hasModel()
{
	Graphics lock;
	return current && !current->marker;
}

bool trackingReady()
{
#ifdef OBS_CUBISM
	const auto rendered = renderedSession.load();
	return rendered && rendered == sessionId();
#else
	return false;
#endif
}

void releaseRenderer()
{
	++generation;
	Graphics lock;
	renderedSession = 0;
	current.reset();
	candidate.reset();
#ifdef OBS_CUBISM
	shutdownCubism();
#endif
}
} // namespace live2d
