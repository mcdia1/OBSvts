/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "Live2DModels.hpp"
#include <QImage>
#include <array>

namespace live2d {

inline constexpr const char *sourceId = "android_live2d";
inline constexpr int canvas = 768; // stable OBS scene coordinates across quality changes
inline constexpr const char *channels[] = {"ParamAngleX",   "ParamAngleY",     "ParamAngleZ",    "ParamEyeLOpen",
					   "ParamEyeROpen", "ParamMouthOpenY", "ParamMouthForm", "ParamEyeBallX",
					   "ParamEyeBallY", "ParamBrowLY",     "ParamBrowRY"};
using Signals = std::array<float, std::size(channels)>;
bool latestFace(Signals &values);

struct Preview {
	QImage image;
	QString error;
	QStringList parameters;
	QStringList expressions;
};

// Each request invalidates older workers. Only an accepted first frame can be promoted.
unsigned newRequest();
Preview prepare(unsigned request, const Model &model, bool marker, bool balanced);
bool apply(unsigned request, const QStringList &bindings, int expression);
void registerSource();
void releaseRenderer();
bool cubismAvailable();
bool hasAvatar();
bool hasModel();
bool trackingReady();

} // namespace live2d
