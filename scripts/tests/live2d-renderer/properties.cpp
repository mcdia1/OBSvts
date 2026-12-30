/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <obs.h>
#include <cassert>
#include <cstring>

// Simulate a properties view and dispatch the button registered by the source.
struct obs_properties {
	obs_property_clicked_t open = nullptr;
	bool hasHint = false;
};

obs_properties_t *obs_properties_create()
{
	return new obs_properties;
}

obs_property_t *obs_properties_add_button2(obs_properties_t *props, const char *, const char *text,
					   obs_property_clicked_t callback, void *)
{
	assert(strstr(text, "模型选择"));
	props->open = callback;
	return nullptr;
}

obs_property_t *obs_properties_add_text(obs_properties_t *props, const char *, const char *text, obs_text_type type)
{
	props->hasHint = type == OBS_TEXT_INFO && strstr(text, "Cubism Core");
	return nullptr;
}

void clickSourcePicker(const obs_source_info &source)
{
	assert(!(source.output_flags & OBS_SOURCE_CAP_DONT_SHOW_PROPERTIES));
	assert(source.get_properties);
	auto *props = source.get_properties(nullptr);
	assert(props && props->hasHint && props->open);
	props->open(props, nullptr, nullptr);
	delete props;
}
