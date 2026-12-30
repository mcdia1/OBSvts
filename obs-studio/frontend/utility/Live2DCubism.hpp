/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "Live2DRenderer.hpp"
#include <graphics/graphics.h>
#include <memory>

namespace live2d {
struct CubismRig {
	virtual ~CubismRig() = default;
	virtual bool draw(const Signals *values, QImage *first) = 0;
	virtual void configure(const QStringList &bindings, int expression) = 0;
};
std::unique_ptr<CubismRig> loadCubism(const Model &model, gs_texture_t *target, Preview &preview);
void shutdownCubism();
} // namespace live2d
