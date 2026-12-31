/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "Live2DModels.hpp"
#include <QImage>
#include <array>

namespace live2d {

inline constexpr const char *sourceId = "android_live2d";
// OBS applies the scene transform to this logical rectangle. Keep old layouts
// intact while the underlying RGBA target and Cubism viewport change size.
inline constexpr int canvas = 768;
inline constexpr int minRenderSize = 256;
inline constexpr int maxRenderSize = 4096;
inline constexpr int defaultRenderSize = 1920;
inline constexpr const char *channels[] = {"ParamAngleX",   "ParamAngleY",     "ParamAngleZ",    "ParamEyeLOpen",
					   "ParamEyeROpen", "ParamMouthOpenY", "ParamMouthForm", "ParamEyeBallX",
					   "ParamEyeBallY", "ParamBrowLY",     "ParamBrowRY"};
// A missing preference means automatic selection. An empty saved ID means
// the user explicitly disabled that channel. Use the same rules on restore.
inline QString parameterBinding(const QStringList &parameters, const QStringList &bindings, int index)
{
	static constexpr const char *legacy[] = {
		"PARAM_ANGLE_X", "PARAM_ANGLE_Y", "PARAM_ANGLE_Z", "PARAM_EYE_L_OPEN", "PARAM_EYE_R_OPEN",
		"PARAM_MOUTH_OPEN_Y", "PARAM_MOUTH_FORM", "PARAM_EYE_BALL_X", "PARAM_EYE_BALL_Y",
		"PARAM_BROW_L_Y", "PARAM_BROW_R_Y"};
	static_assert(std::size(legacy) == std::size(channels));
	if (index < 0 || index >= int(std::size(channels)))
		return {};
	if (index < bindings.size())
		return bindings.at(index);
	const auto standard = QString::fromLatin1(channels[index]);
	if (parameters.contains(standard))
		return standard;
	const auto alternate = QString::fromLatin1(legacy[index]);
	return parameters.contains(alternate) ? alternate : QString();
}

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
Preview prepare(unsigned request, const Model &model, bool marker, bool balanced,
		int renderSize = defaultRenderSize);
bool apply(unsigned request, const QStringList &bindings, int expression);
void registerSource();
void releaseRenderer();
bool cubismAvailable();
bool hasAvatar();
bool hasModel();
bool trackingReady();

} // namespace live2d
