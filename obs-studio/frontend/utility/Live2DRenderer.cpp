/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DRenderer.hpp"
#include "Live2DAndroid.hpp"
#include <obs.h>
#include <util/platform.h>
#include <QPainter>
#include <atomic>
#include <memory>

#include "Live2DCubism.hpp"
#ifdef __ANDROID__
#include <dlfcn.h>
#endif

namespace live2d {
namespace {

const CubismApi *cubism()
{
#ifdef OBS_CUBISM
	static const CubismApi linked{loadCubism, shutdownCubism};
	return &linked;
#elif defined(__ANDROID__)
	// Only load a native library packaged with the app. Never load code from the model directory.
	static const CubismApi *api = []() -> const CubismApi * {
		void *module = dlopen("libobs_cubism.so", RTLD_NOW | RTLD_LOCAL);
		if (!module) {
			blog(LOG_INFO, "[Live2D] Optional Cubism module unavailable: %s", dlerror());
			return nullptr;
		}
		auto entry = reinterpret_cast<CubismEntry>(dlsym(module, "obs_cubism_api_v1"));
		if (!entry) {
			blog(LOG_WARNING, "[Live2D] Incompatible Cubism module: %s", dlerror());
			dlclose(module);
			return nullptr;
		}
		return entry(); // Keep the module resident for the lifetime of its Qt resources and rigs.
	}();
	return api;
#else
	return nullptr;
#endif
}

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
	std::unique_ptr<CubismRig> rig;
	~Avatar()
	{
		rig.reset();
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
#if defined(OBS_CUBISM) || defined(__ANDROID__)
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

bool cubismAvailable()
{
	return cubism() != nullptr;
}

void registerSource()
{
	obs_source_info info{};
	info.id = sourceId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_DO_NOT_DUPLICATE;
	info.get_name = [](void *) {
		return "Live2D";
	};
	info.create = [](obs_data_t *, obs_source_t *source) -> void * {
		return source;
	};
	info.destroy = [](void *) {
	};
	info.get_properties = [](void *) {
		auto *props = obs_properties_create();
		obs_properties_add_button2(
			props, "open_picker", "Live2D 模型选择与面捕设置",
			[](obs_properties_t *, obs_property_t *, void *) {
				openPicker();
				return false;
			},
			nullptr);
		const char *hint = cubismAvailable()
			? "选择模型后点击「确认应用」，所有场景的 Live2D 来源会同步更新。"
			: "此版本未包含 Cubism Core，无法显示真实模型。可选择「透明测试图」并点击「确认应用」检查画面。";
		obs_properties_add_text(props, "model_hint", hint, OBS_TEXT_INFO);
		return props;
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

Preview prepare(unsigned request, const Model &model, bool marker, bool balanced, int renderSize)
{
	Preview out;
	if (renderSize < minRenderSize || renderSize > maxRenderSize) {
		out.error = QStringLiteral("渲染边长须在 %1 至 %2 像素之间").arg(minRenderSize).arg(maxRenderSize);
		return out;
	}
	if (!marker && !model.valid()) {
		out.error = model.errors.join('\n');
		return out;
	}
	if (request != generation) {
		return out;
	}
#ifdef __ANDROID__
	if (!marker && cubismAvailable()) {
		const auto budget = textureBudget();
		// In addition to the source PNGs, account for the active target and preview readback.
		const auto bytes = model.textureBytes() + qint64(renderSize) * renderSize * 4 * 2;
		if (budget >= 0 && bytes > budget) {
			out.error = QStringLiteral("内存不足，贴图与渲染至少需 %1 MiB，可用约 %2 MiB。请关闭其他应用或使用较小贴图。")
					    .arg((bytes + 1048575) / 1048576)
					    .arg(budget / 1048576);
			return out;
		}
	}
#endif
	Graphics lock;
	if (request != generation) {
		return out;
	}
	candidate.reset();
	auto next = std::make_unique<Avatar>();
	next->marker = marker;
	next->fps = balanced ? 30 : 24;
	if (marker) {
		out.image = testPattern(renderSize);
		if (out.image.isNull()) {
			out.error = QStringLiteral("测试图内存不足");
			return out;
		}
		const uint8_t *data = out.image.constBits();
		next->texture = gs_texture_create(renderSize, renderSize, GS_RGBA, 1, &data, 0);
	} else {
		const auto *api = cubism();
		if (!api) {
			out.error = QStringLiteral("此构建未接入 Cubism Native SDK。可检查模型文件或使用透明测试图。");
			return out;
		}
		// Cubism already emits premultiplied display-space RGBA. Avoid a second sRGB encode.
		next->texture = gs_texture_create(renderSize, renderSize, GS_RGBA_UNORM, 1, nullptr,
						  GS_RENDER_TARGET);
		if (next->texture) {
			next->rig = api->load(model, next->texture, out);
			if (!next->rig || out.image.isNull()) {
				return out;
			}
		}
	}
	if (!next->texture) {
		out.error = QStringLiteral("无法分配 %1 × %1 人物纹理，请降低渲染分辨率").arg(renderSize);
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
	if (candidate->rig) {
		candidate->rig->configure(bindings, expression);
	}
	current = std::move(candidate);
	renderedSession = 0;
	return true;
}

bool hasAvatar()
{
	Graphics lock;
	return current != nullptr;
}

bool hasModel()
{
	Graphics lock;
	return current && !current->marker;
}

bool trackingReady()
{
#if defined(OBS_CUBISM) || defined(__ANDROID__)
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
	if (auto *api = cubism())
		api->shutdown();
}
} // namespace live2d
