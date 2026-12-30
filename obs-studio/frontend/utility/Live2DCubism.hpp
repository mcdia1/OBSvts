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

// The optional APK module is built with the same Qt, libc++ and application headers.
struct CubismApi {
	decltype(&loadCubism) load;
	decltype(&shutdownCubism) shutdown;
};
using CubismEntry = const CubismApi *(*)();
} // namespace live2d
