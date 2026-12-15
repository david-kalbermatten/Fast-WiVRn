/*
 * WiVRn VR streaming
 * Copyright (C) 2024  Guillaume Meunier <guillaume.meunier@centraliens.net>
 * Copyright (C) 2024  Patrick Nicolas <patricknicolas@laposte.net>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "wivrn_discover.h"
#include "wivrn_packets.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <simdjson.h>
#include <string>
#include <type_traits>
#include <vector>
#include <openxr/openxr.h>

namespace xr
{
class session;
class system;
} // namespace xr

// key <-> member serialization descriptor, defined in configuration.cpp
struct config_field;

enum class feature
{
	microphone,
	hand_tracking,
	eye_gaze,
	face_tracking,
	body_tracking,
};

enum class posture
{
	standing,
	seated,
};

enum class foveation_mode : uint8_t
{
	off,
	mild,
	aggressive,
	manual,
};

class configuration
{
public:
	struct server_data
	{
		bool autoconnect;
		bool manual;
		bool visible;
		bool compatible;

		wivrn_discover::service service;
	};

	std::map<std::string, server_data> servers;
	float preferred_refresh_rate = 0;
	std::optional<float> minimum_refresh_rate;
	float resolution_scale = 1.2;
	std::optional<float> headset_resolution_scale;
	bool lock_headset_resolution = false;
	float manual_stream_scale = 0.83f;
	float cas_sharpness = 0.0f;
	std::optional<wivrn::video_codec> codec;
	uint32_t bitrate_bps = 80'000'000;
	uint8_t bit_depth = 10;

	bool passthrough_enabled = false;
	// XR_META_boundary_visibility, the boundary is always shown outside passthrough
	bool passthrough_boundary_enabled = false;
	bool mic_unprocessed_audio = false;

	// Input forwarding, per device. Off by default; only effective if the server permits it.
	bool forward_keyboard = false;
	bool forward_mouse = false;
	bool forward_gamepad = false;
	bool emulated_gamepad = false;

	std::underlying_type_t<wivrn::from_headset::body_part_mask> body_part_mask = ~0;

	bool enable_stream_gui = true;

	// application launcher: list vs grid, and grid icon size, 0 small 1 medium 2 large
	bool app_list_view = false;
	uint32_t app_icon_size = 0;

	// interface theme, defaults match the built-in "Dark" preset and "Blue" accent
	std::string theme_preset = "Dark";
	std::string theme_accent = "Blue";
	float theme_rounding = 8;
	float theme_card_rounding = 14;
	float theme_font_scale = 1.0;
	float theme_background_alpha = 0.75;

	// XR_FB_composition_layer_settings extension flags
	struct openxr_post_processing_settings
	{
		XrCompositionLayerSettingsFlagsFB super_sampling = 0;
		XrCompositionLayerSettingsFlagsFB sharpening = 0;
	};
	openxr_post_processing_settings openxr_post_processing{};

	std::string virtual_keyboard_layout = "QWERTY";

	std::string environment_model = "assets://ground.glb";

	bool override_foveation_enable = false;
	float override_foveation_pitch = -10 * M_PI / 180;
	float override_foveation_distance = 3;

	bool high_power_mode = true;
	bool low_latency_display = true;
	uint32_t fps_divider = 1;

	bool usb_network = false;

	// Allow unsafe config values
	bool extended_config = false;

	bool first_run = true;

	std::string locale;

	bool check_feature(feature f) const;
	void set_feature(feature f, bool state);

	static constexpr float default_height_offset_standing = 0;
	static constexpr float default_height_offset_seated = 0.45;

private:
	mutable std::mutex mutex;
	std::map<feature, bool> features;
	std::optional<float> stream_scale;
	std::optional<foveation_mode> foveation_setting;
	std::optional<wivrn::pacing_mode> pacing_setting;
	float height_offset_standing = default_height_offset_standing;
	float height_offset_seated = default_height_offset_seated;
	posture default_posture = posture::standing;

	// table of scalar settings shared by save()/load(); non-scalar settings are explicit
	static const std::vector<config_field> & config_fields();

public:
	configuration(xr::system &, xr::session &);
	configuration(xr::system &, xr::session &, const std::filesystem::path &);

	void save();

	void set_stream_scale(float);
	float get_stream_scale() const;
	float get_default_stream_scale() const;

	// Max 64-aligned per-eye video dimensions inside the 4096x2160 120 Hz SBS decode envelope.
	static constexpr uint32_t max_linear_eye_width = 2048;
	static constexpr uint32_t max_linear_eye_height = 2112;

	void set_foveation_mode(foveation_mode);
	foveation_mode get_foveation_mode() const;
	foveation_mode get_default_foveation_mode() const;

	void set_pacing_mode(wivrn::pacing_mode);
	wivrn::pacing_mode get_pacing_mode() const;

	float get_default_headset_scale(foveation_mode mode, uint32_t native_w = 0, uint32_t native_h = 0, float target_fps = 0.0f) const;
	float get_headset_scale(uint32_t native_w = 0, uint32_t native_h = 0, float target_fps = 0.0f) const;
	int max_linear_headset_pct(uint32_t native_w, uint32_t native_h) const;
	int max_headset_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w = 0, uint32_t max_swapchain_h = 0) const;
	int effective_headset_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w = 0, uint32_t max_swapchain_h = 0, float target_fps = 0.0f) const;
	int max_manual_stream_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w = 0, uint32_t max_swapchain_h = 0, float target_fps = 0.0f) const;
	int effective_manual_stream_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w = 0, uint32_t max_swapchain_h = 0, float target_fps = 0.0f) const;
	std::pair<uint16_t, uint16_t> compute_headset_eye_extent(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w = 0, uint32_t max_swapchain_h = 0, float target_fps = 0.0f) const;
	std::pair<uint16_t, uint16_t> compute_stream_eye_extent(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w = 0, uint32_t max_swapchain_h = 0, float target_fps = 0.0f) const;

	float get_height_offset() const;
	void set_height_offset(float);

	posture get_posture() const;
	void set_posture(posture);

	uint32_t max_bitrate(bool extended) const
	{
		return extended ? 800'000'000u : 200'000'000u;
	}

	uint32_t max_bitrate() const
	{
		return max_bitrate(extended_config);
	}
};
