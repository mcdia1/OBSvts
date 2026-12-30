/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Live2DCubism.hpp"
extern "C" __attribute__((visibility("default"))) const live2d::CubismApi *obs_cubism_api_v1()
{
	static const live2d::CubismApi api{live2d::loadCubism, live2d::shutdownCubism};
	return &api;
}
