/* SPDX-License-Identifier: GPL-2.0-or-later */
// Exercise the production candidate and source callbacks without a GPU or a licensed model.
#include "Live2DRenderer.hpp"
#include "Live2DAndroid.hpp"
#include <obs.h>
#include <cassert>
#include <set>

using namespace live2d;
static obs_source_info source;
static std::set<gs_texture_t *> textures;
static gs_texture_t *drawn;
static bool fail;
static int depth, blend;
static uint32_t allocated;

void clickSourcePicker(const obs_source_info &source);
static int opened;
void live2d::openPicker(QWidget *)
{
	++opened;
}

void obs_register_source_s(const obs_source_info *info, size_t size)
{
	assert(size == sizeof(source));
	source = *info;
}
void obs_enter_graphics()
{
	++depth;
}
void obs_leave_graphics()
{
	assert(--depth >= 0);
}
gs_texture_t *gs_texture_create(uint32_t w, uint32_t h, gs_color_format format, uint32_t levels, const uint8_t **data,
				uint32_t)
{
	assert(depth && w == h && w >= minRenderSize && w <= maxRenderSize);
	allocated = w;
	assert(format == GS_RGBA && levels == 1 && data && *data);
	assert((*data)[3] == 0 && (*data)[4 * (w * (h / 2) + w / 2) + 3] == 255);
	if (fail) {
		return nullptr;
	}
	auto texture = reinterpret_cast<gs_texture_t *>(new int(1));
	textures.insert(texture);
	return texture;
}
void gs_texture_destroy(gs_texture_t *t)
{
	assert(depth && textures.erase(t) == 1);
	delete reinterpret_cast<int *>(t);
}
void gs_blend_state_push()
{
	++blend;
}
void gs_blend_state_pop()
{
	--blend;
}
void gs_blend_function(gs_blend_type a, gs_blend_type b)
{
	assert(blend && a == GS_BLEND_ONE && b == GS_BLEND_INVSRCALPHA);
}
void obs_source_draw(gs_texture_t *t, int, int, uint32_t w, uint32_t h, bool flip)
{
	assert(textures.count(t) && blend && w == canvas && h == canvas && !flip);
	drawn = t;
}
static gs_texture_t *frame()
{
	drawn = nullptr;
	obs_enter_graphics();
	source.video_render(nullptr, nullptr);
	obs_leave_graphics();
	assert(!blend && !depth);
	return drawn;
}
int main()
{
	const QStringList params{"ParamAngleX", "PARAM_ANGLE_X", "PARAM_ANGLE_Y", "CustomPitch"};
	assert(parameterBinding(params, {}, 0) == "ParamAngleX");
	assert(parameterBinding(params, {}, 1) == "PARAM_ANGLE_Y");
	assert(parameterBinding(params, {}, 2).isEmpty());
	assert(parameterBinding(params, {"", "CustomPitch"}, 0).isEmpty());
	assert(parameterBinding(params, {"", "CustomPitch"}, 1) == "CustomPitch");
	registerSource();
	clickSourcePicker(source);
	assert(opened == 1);
	assert(!frame() && !hasModel());
	unsigned a = newRequest();
	assert(prepare(a, {}, true, false).image.width() == 1920 && allocated == 1920);
	assert(!frame() && apply(a, {}, 0));
	auto old = frame();
	assert(old && !hasModel());
	unsigned b = newRequest();
	assert(prepare(b, {}, true, true).image.width() == 1920 && allocated == 1920);
	assert(textures.size() == 2 && frame() == old);
	unsigned c = newRequest();
	assert(textures.size() == 1 && !apply(b, {}, 0));
	assert(prepare(b, {}, true, false).image.isNull());
	fail = true;
	assert(!prepare(c, {}, true, true).error.isEmpty());
	assert(!apply(c, {}, 0) && frame() == old);
	fail = false;
	Model model;
	model.relativePath = "Example/avatar.model3.json";
	model.textures.append(Texture{"tex.png", 4096, 4096});
	assert(!prepare(c, model, false, false).error.isEmpty());
	assert(!apply(c, {}, 0) && frame() == old);
	for (int side : {255, 4097}) {
		const auto id = newRequest();
		assert(!prepare(id, {}, true, true, side).error.isEmpty());
		assert(!apply(id, {}, 0) && frame() == old);
	}
	for (int side : {256, 512, 768, 1080, 1111, 1440, 1920, 2048, 2160, 4096}) {
		const auto id = newRequest();
		assert(prepare(id, {}, true, side == 1111, side).image.size() == QSize(side, side));
		assert(int(allocated) == side);
		assert(source.get_width(nullptr) == 768 && source.get_height(nullptr) == 768);
		assert(apply(id, {}, 0) && frame() && textures.size() == 1);
	}
	releaseRenderer();
	assert(!frame() && textures.empty());
}
