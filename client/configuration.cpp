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

#include "configuration.h"
#include "application.h"
#include "decoder/decoder.h"
#include "utils/contains.h"
#include "utils/json_string.h"
#include "wivrn_packets.h"

#include <fstream>
#include <functional>
#include <magic_enum.hpp>
#include <string_view>
#include <type_traits>
#include <vector>

#ifdef __ANDROID__
#include "android/permissions.h"
#endif

// If no refresh rate is configured, don't select a too high one
static const float max_default_rate = 100;

// key <-> member serialization descriptor for scalar settings (see config_fields()).
// The few settings that aren't scalars are handled explicitly in save()/load().
struct config_field
{
	std::function<void(std::ostream &, const configuration &)> save;
	std::function<void(simdjson::dom::element, configuration &)> load;
};

namespace
{
template <typename>
inline constexpr bool is_optional_v = false;
template <typename T>
inline constexpr bool is_optional_v<std::optional<T>> = true;

template <typename T>
struct remove_optional
{
	using type = T;
};
template <typename T>
struct remove_optional<std::optional<T>>
{
	using type = T;
};

std::ostream & operator<<(std::ostream & stream, feature f)
{
	return stream << "\"" << magic_enum::enum_name(f) << "\"";
}

template <typename T>
void write_value(std::ostream & json, const T & value)
{
	if constexpr (std::is_same_v<T, bool>)
		json << std::boolalpha << value;
	else if constexpr (std::is_same_v<T, std::string>)
		json << json_string(value);
	else if constexpr (std::is_enum_v<T>)
		json << json_string(magic_enum::enum_name(value));
	else if constexpr (std::is_integral_v<T>)
		json << (uint64_t)value;
	else // floating point
		json << value;
}

template <typename T>
std::optional<T> read_value(simdjson::simdjson_result<simdjson::dom::element> val)
{
	if constexpr (std::is_same_v<T, bool>)
	{
		if (val.is_bool())
			return val.get_bool();
	}
	else if constexpr (std::is_same_v<T, std::string>)
	{
		if (val.is_string())
			return std::string(std::string_view(val.get_string().value()));
	}
	else if constexpr (std::is_enum_v<T>)
	{
		if (val.is_string())
		{
			auto name = val.get_string().value();
			for (const auto & [e, n]: magic_enum::enum_entries<T>())
				if (name == n)
					return e;
		}
	}
	else if constexpr (std::is_integral_v<T>)
	{
		if (val.is_uint64())
			return (T)val.get_uint64();
		if (val.is_int64() and int64_t(val.get_int64()) >= 0)
			return (T)val.get_int64();
	}
	else // floating point
	{
		if (val.is_double())
			return (T)val.get_double();
		if (val.is_int64())
			return (T)val.get_int64();
		if (val.is_uint64())
			return (T)val.get_uint64();
	}
	return std::nullopt;
}

// build a field for a plain member: bool / float / integral / std::string / enum,
// optionally wrapped in std::optional (only written when set)
template <typename T>
config_field scalar(const char * key, T configuration::* member)
{
	return {
	        .save = [key, member](std::ostream & json, const configuration & c) {
		        if constexpr (is_optional_v<T>)
		        {
			        if (c.*member)
			        {
				        json << ",\"" << key << "\":";
				        write_value(json, *(c.*member));
			        }
		        }
		        else
		        {
			        json << ",\"" << key << "\":";
			        write_value(json, c.*member);
		        } },
	        .load = [key, member](simdjson::dom::element root, configuration & c) {
		        if (auto v = read_value<typename remove_optional<T>::type>(root[key]))
			        c.*member = *v; },
	};
}
} // namespace

bool configuration::check_feature(feature f) const
{
	{
		std::lock_guard lock(mutex);

		auto & system = application::get_system();

		auto it = features.find(f);
		if (it == features.end())
			return false;

		// Skip permission checks if not requested
		if (not it->second)
			return false;
		switch (f)
		{
			case feature::microphone:
				break;
			case feature::hand_tracking:
				if (not system.hand_tracking_supported())
					return false;
				break;
			case feature::eye_gaze:
				if (not application::get_eye_gaze_supported())
					return false;
				break;
			case feature::face_tracking:
				if (system.face_tracker_supported() == xr::face_tracker_type::none)
					return false;
				break;
			case feature::body_tracking:
				if (system.body_tracker_supported() == xr::body_tracker_type::none)
					return false;
				break;
		}
	}
#ifdef __ANDROID__
	return check_permission(application::get_hmd_traits().permission_name(f));
#else
	return true;
#endif
}

void configuration::set_feature(feature f, bool state)
{
#ifdef __ANDROID__
	if (state)
	{
		request_permission(application::get_hmd_traits().permission_name(f), [this, f](bool granted) {
			{
				std::lock_guard lock(mutex);
				features[f] = granted;
			}
			save();
		});

		return;
	}
#endif
	{
		std::lock_guard lock(mutex);
		features[f] = state;
	}
	save();
}

configuration::configuration(xr::system & system, xr::session & session)
{
	passthrough_enabled = system.passthrough_supported() == xr::passthrough_type::color;
	features[feature::hand_tracking] = system.hand_tracking_supported();

	const auto & rates = session.get_refresh_rates();
	preferred_refresh_rate = rates.empty() ? 0 : rates[0];
	for (auto rate: rates)
	{
		if (rate >= max_default_rate)
			break;
		preferred_refresh_rate = rate;
	}
}

configuration::configuration(xr::system & system, xr::session & session, const std::filesystem::path & config_path) :
        configuration(system, session)
{
	try
	{
		simdjson::dom::parser parser;
		simdjson::dom::element root = parser.load(config_path.native());
		for (simdjson::dom::object i: simdjson::dom::array(root["servers"]))
		{
			server_data data{
			        .autoconnect = i["autoconnect"].get_bool(),
			        .manual = i["manual"].get_bool(),
			        .visible = false,
			        .compatible = true,
			        .service = {
			                .name = (std::string)i["pretty_name"],
			                .hostname = (std::string)i["hostname"],
			                .port = (int)i["port"].get_int64(),
			                .tcp_only = i["tcp_only"].is_bool() && i["tcp_only"].get_bool(),
			                .txt = {{"cookie", (std::string)i["cookie"]}}

			        }};
			servers.emplace(data.service.txt["cookie"], data);
		}

		float default_refresh_rate = preferred_refresh_rate;

		for (const auto & f: config_fields())
			f.load(root, *this);

		// refresh rate must be supported by this headset, otherwise fall back to the default
		const auto & rates = session.get_refresh_rates();
		if (preferred_refresh_rate != 0 and not utils::contains(rates, preferred_refresh_rate))
			preferred_refresh_rate = default_refresh_rate;

		if (auto val = root["body_parts"]; val.is_object())
		{
			for (const auto & [b, name]: magic_enum::enum_entries<wivrn::from_headset::body_part_mask>())
			{
				const auto & body_part = val[name];
				if (!body_part.is_bool())
					continue;

				if (body_part.get_bool())
				{
					body_part_mask |= std::to_underlying(b);
				}
				else
				{
					body_part_mask &= ~std::to_underlying(b);
				}
			}
		}

		// nested object
		if (auto val = root["openxr_post_processing"]; val.is_object())
		{
			auto obj = val.get_object();
			openxr_post_processing = {};
			if (auto v = obj["super_sampling"]; v.is_int64())
				openxr_post_processing.super_sampling = v.get_int64();
			if (auto v = obj["sharpening"]; v.is_int64())
				openxr_post_processing.sharpening = v.get_int64();
		}

		// feature flags, keyed by enum name
		for (const auto & [f, name]: magic_enum::enum_entries<feature>())
			if (auto val = root[name]; val.is_bool())
				features[f] = val.get_bool();

		if (system.passthrough_supported() == xr::passthrough_type::none)
			passthrough_enabled = false;
	}
	catch (std::exception & e)
	{
		spdlog::warn("Cannot read configuration: {}", e.what());
	}
}

const std::vector<config_field> & configuration::config_fields()
{
	static const std::vector<config_field> fields = {
	        scalar("resolution_scale", &configuration::resolution_scale),
	        scalar("headset_resolution_scale", &configuration::headset_resolution_scale),
	        scalar("lock_headset_resolution", &configuration::lock_headset_resolution),
	        scalar("manual_stream_scale", &configuration::manual_stream_scale),
	        scalar("cas_sharpness", &configuration::cas_sharpness),
	        scalar("foveation_mode", &configuration::foveation_setting),
	        scalar("bitrate_bps", &configuration::bitrate_bps),
	        scalar("enable_stream_gui", &configuration::enable_stream_gui),
	        scalar("app_list_view", &configuration::app_list_view),
	        scalar("app_icon_size", &configuration::app_icon_size),
	        scalar("theme_preset", &configuration::theme_preset),
	        scalar("theme_accent", &configuration::theme_accent),
	        scalar("theme_rounding", &configuration::theme_rounding),
	        scalar("theme_card_rounding", &configuration::theme_card_rounding),
	        scalar("theme_font_scale", &configuration::theme_font_scale),
	        scalar("theme_background_alpha", &configuration::theme_background_alpha),
	        scalar("passthrough_enabled", &configuration::passthrough_enabled),
	        scalar("passthrough_boundary_enabled", &configuration::passthrough_boundary_enabled),
	        scalar("mic_unprocessed_audio", &configuration::mic_unprocessed_audio),
	        scalar("forward_keyboard", &configuration::forward_keyboard),
	        scalar("forward_mouse", &configuration::forward_mouse),
	        scalar("forward_gamepad", &configuration::forward_gamepad),
	        scalar("emulated_gamepad", &configuration::emulated_gamepad),
	        scalar("virtual_keyboard_layout", &configuration::virtual_keyboard_layout),
	        scalar("override_foveation_enable", &configuration::override_foveation_enable),
	        scalar("override_foveation_pitch", &configuration::override_foveation_pitch),
	        scalar("override_foveation_distance", &configuration::override_foveation_distance),
	        scalar("first_run", &configuration::first_run),
	        scalar("locale", &configuration::locale),
	        scalar("environment_model", &configuration::environment_model),
	        scalar("high_power_mode", &configuration::high_power_mode),
	        scalar("low_latency_display", &configuration::low_latency_display),
	        scalar("pacing_mode", &configuration::pacing_setting),
	        scalar("fps_divider", &configuration::fps_divider),
	        scalar("extended_config", &configuration::extended_config),
	        scalar("preferred_refresh_rate", &configuration::preferred_refresh_rate),
	        scalar("minimum_refresh_rate", &configuration::minimum_refresh_rate),
	        scalar("stream_scale", &configuration::stream_scale),
	        scalar("codec", &configuration::codec),
	        scalar("bit_depth", &configuration::bit_depth),
	        scalar("usb_network", &configuration::usb_network),
	        scalar("height_offset_standing", &configuration::height_offset_standing),
	        scalar("height_offset_seated", &configuration::height_offset_seated),
	        scalar("default_posture", &configuration::default_posture),
	};
	return fields;
}

void configuration::save()
{
	std::lock_guard lock(mutex);

	std::stringstream ss;

	for (auto & [cookie, server_data]: servers)
	{
		if (server_data.autoconnect or server_data.manual)
		{
			ss << "{";
			ss << "\"autoconnect\":" << std::boolalpha << server_data.autoconnect << ",";
			ss << "\"manual\":" << std::boolalpha << server_data.manual << ",";
			ss << "\"pretty_name\":" << json_string(server_data.service.name) << ",";
			ss << "\"hostname\":" << json_string(server_data.service.hostname) << ",";
			ss << "\"port\":" << server_data.service.port << ",";
			ss << "\"tcp_only\":" << std::boolalpha << server_data.service.tcp_only << ",";
			ss << "\"cookie\":" << json_string(cookie);
			ss << "},";
		}
	}

	std::string servers_str = ss.str();
	if (servers_str != "")
		servers_str.pop_back(); // Remove last comma

	std::ofstream json(application::get_config_path() / "client.json");

	json << "{\"servers\":[" << servers_str << "]";

	for (const auto & f: config_fields())
		f.save(json, *this);

	// nested object
	json << ",\"openxr_post_processing\":{\"super_sampling\":" << openxr_post_processing.super_sampling;
	json << ",\"sharpening\":" << openxr_post_processing.sharpening << "}";

	{
		bool first = true;
		json << ",\"body_parts\": {";
		for (const auto & [b, name]: magic_enum::enum_entries<wivrn::from_headset::body_part_mask>())
		{
			if (not first)
				json << ",";
			first = false;
			json << '"' << name << "\":" << std::boolalpha << bool(body_part_mask & std::to_underlying(b));
		}
		json << "}";
	}

	// feature flags, keyed by enum name
	for (auto & [key, value]: features)
		json << "," << key << ":" << std::boolalpha << value;

	json << "}";
}

void configuration::set_stream_scale(float val)
{
	stream_scale = val;
}

float configuration::get_stream_scale() const
{
	if (stream_scale)
		return *stream_scale;
	return get_default_stream_scale();
}

float configuration::get_default_stream_scale() const
{
	return 1.0f;
}

void configuration::set_foveation_mode(foveation_mode mode)
{
	if (foveation_setting != mode)
	{
		foveation_setting = mode;
		// Snap headset resolution to the smart default for the newly chosen mode
		// (83% in Off for fast 120 Hz decode; 100% native in foveated modes).
		headset_resolution_scale.reset();
	}
}

foveation_mode configuration::get_foveation_mode() const
{
	auto mode = foveation_setting.value_or(get_default_foveation_mode());
	if (mode == foveation_mode::manual and not extended_config)
		return foveation_mode::mild;
	return mode;
}

foveation_mode configuration::get_default_foveation_mode() const
{
	return check_feature(feature::eye_gaze) ? foveation_mode::aggressive : foveation_mode::mild;
}

namespace
{
uint32_t snap64(uint32_t v)
{
	return std::max<uint32_t>(64, ((v + 31) / 64) * 64);
}

std::pair<uint16_t, uint16_t> fit_eye_box(uint32_t w, uint32_t h, uint32_t max_w, uint32_t max_h)
{
	if (w > max_w or h > max_h)
	{
		const double s = std::min(double(max_w) / w, double(max_h) / h);
		w = std::max<uint32_t>(1, uint32_t(std::floor(w * s)));
		h = std::max<uint32_t>(1, uint32_t(std::floor(h * s)));
	}
	return {uint16_t(w), uint16_t(h)};
}

wivrn::video_codec resolve_active_codec(const configuration & cfg)
{
	if (cfg.codec)
		return *cfg.codec;
	for (const auto & cap: wivrn::decoder::supported_codecs())
		if (cap.codec != wivrn::video_codec::raw)
			return cap.codec;
	return wivrn::video_codec::h265;
}

double resolve_stream_fps(const configuration & cfg, float target_fps)
{
	if (target_fps > 0.0f)
		return double(target_fps);
	if (cfg.preferred_refresh_rate > 0.0f)
		return double(cfg.preferred_refresh_rate) / double(std::max(1u, cfg.fps_divider));
	return 90.0;
}

// Compute the per-eye linear scale factor that keeps a 2-eye SBS stream within
// `budget_fraction` of the headset's measured hardware decoder throughput at `fps`.
double decode_budget_scale(const configuration & cfg, uint32_t native_w, uint32_t native_h, double budget_fraction, float target_fps)
{
	if (native_w == 0 or native_h == 0)
		return 1.0;
	const double d_meas = wivrn::decoder::max_decode_pixels_per_sec(resolve_active_codec(cfg));
	const double fps = std::max(30.0, resolve_stream_fps(cfg, target_fps));
	const double sbs_px_budget = (d_meas / fps) * budget_fraction;
	return std::sqrt(sbs_px_budget / (2.0 * double(native_w) * double(native_h)));
}
} // namespace

float configuration::get_default_headset_scale(foveation_mode mode, uint32_t native_w, uint32_t native_h, float target_fps) const
{
	if (mode != foveation_mode::off)
		return 1.0f;
	if (native_w == 0 or native_h == 0)
		return 0.83f;
	// Linear (non-foveated) frames stay well under single-frame decode budget at ~63% of measured throughput.
	const double budget_s = decode_budget_scale(*this, native_w, native_h, 0.63, target_fps);
	const double max_lin_s = max_linear_headset_pct(native_w, native_h) * 0.01;
	return float(std::clamp(std::min(1.0, budget_s), 0.50, max_lin_s));
}

float configuration::get_headset_scale(uint32_t native_w, uint32_t native_h, float target_fps) const
{
	return headset_resolution_scale.value_or(get_default_headset_scale(get_foveation_mode(), native_w, native_h, target_fps));
}

int configuration::max_linear_headset_pct(uint32_t native_w, uint32_t native_h) const
{
	const int max_cap = extended_config ? 150 : 130;
	if (native_w == 0 or native_h == 0)
		return 100;
	const double s = std::min(double(max_linear_eye_width) / native_w, double(max_linear_eye_height) / native_h);
	return std::clamp(int(std::lround(s * 100.0)), 50, max_cap);
}

int configuration::max_headset_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w, uint32_t max_swapchain_h) const
{
	const int render_pct = std::max(50, int(std::lround(resolution_scale * 100.0f)));
	int mode_cap = get_foveation_mode() == foveation_mode::off
	                       ? max_linear_headset_pct(native_w, native_h)
	                       : (extended_config ? 150 : 130);
	// Respect the runtime's advertised maxImageRect unless Extended configuration is enabled
	// (some runtimes like Pico advertise 2560x2560 while still accepting larger swapchains).
	if (not extended_config and max_swapchain_w > 0 and max_swapchain_h > 0 and native_w > 0 and native_h > 0)
	{
		const double hw_max = std::min(double(max_swapchain_w) / native_w, double(max_swapchain_h) / native_h);
		const int hw_max_pct = std::max(50, int(std::floor(hw_max * 100.0)));
		mode_cap = std::min(mode_cap, hw_max_pct);
	}
	return std::clamp(std::min(render_pct, mode_cap), 50, mode_cap);
}

int configuration::effective_headset_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w, uint32_t max_swapchain_h, float target_fps) const
{
	const int max_pct = max_headset_pct(native_w, native_h, max_swapchain_w, max_swapchain_h);
	const int raw_pct = (extended_config and lock_headset_resolution)
	                            ? int(std::lround(resolution_scale * 100.0f))
	                            : int(std::lround(get_headset_scale(native_w, native_h, target_fps) * 100.0f));
	return std::clamp(raw_pct, 50, max_pct);
}

int configuration::max_manual_stream_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w, uint32_t max_swapchain_h, float target_fps) const
{
	const int max_lin = max_linear_headset_pct(native_w, native_h);
	const int headset_pct = effective_headset_pct(native_w, native_h, max_swapchain_w, max_swapchain_h, target_fps);
	return std::clamp(std::min(headset_pct, max_lin), 30, max_lin);
}

int configuration::effective_manual_stream_pct(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w, uint32_t max_swapchain_h, float target_fps) const
{
	const int max_pct = max_manual_stream_pct(native_w, native_h, max_swapchain_w, max_swapchain_h, target_fps);
	return std::clamp(int(std::lround(manual_stream_scale * 100.0f)), 30, max_pct);
}

std::pair<uint16_t, uint16_t> configuration::compute_headset_eye_extent(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w, uint32_t max_swapchain_h, float target_fps) const
{
	const double scale = effective_headset_pct(native_w, native_h, max_swapchain_w, max_swapchain_h, target_fps) * 0.01;
	uint32_t w = std::max<uint32_t>(1, uint32_t(std::lround(native_w * scale)));
	uint32_t h = std::max<uint32_t>(1, uint32_t(std::lround(native_h * scale)));
	if (not extended_config and max_swapchain_w > 0 and max_swapchain_h > 0)
		std::tie(w, h) = fit_eye_box(w, h, max_swapchain_w, max_swapchain_h);
	if (get_foveation_mode() == foveation_mode::off)
	{
		auto [fw, fh] = fit_eye_box(snap64(w), snap64(h), max_linear_eye_width, max_linear_eye_height);
		return {uint16_t(fw & ~uint16_t(63)), uint16_t(fh & ~uint16_t(63))};
	}
	return {uint16_t(w), uint16_t(h)};
}

std::pair<uint16_t, uint16_t> configuration::compute_stream_eye_extent(uint32_t native_w, uint32_t native_h, uint32_t max_swapchain_w, uint32_t max_swapchain_h, float target_fps) const
{
	const uint32_t render_w = std::max<uint32_t>(1, uint32_t(std::lround(native_w * resolution_scale)));
	const uint32_t render_h = std::max<uint32_t>(1, uint32_t(std::lround(native_h * resolution_scale)));
	const auto [hw, hh] = compute_headset_eye_extent(native_w, native_h, max_swapchain_w, max_swapchain_h, target_fps);

	uint32_t sw = hw;
	uint32_t sh = hh;
	switch (get_foveation_mode())
	{
		case foveation_mode::off:
			break;
		case foveation_mode::mild: {
			// Two-constraint budget: stay within 46% of measured single-frame decode throughput
			// (foveated streams have higher spatial entropy) AND <= 80% linear scale for bitrate efficiency.
			const double mild_scale = std::min(0.80, decode_budget_scale(*this, native_w, native_h, 0.46, target_fps));
			sw = std::min<uint32_t>(sw, std::max<uint32_t>(1, uint32_t(std::lround(native_w * mild_scale))));
			sh = std::min<uint32_t>(sh, std::max<uint32_t>(1, uint32_t(std::lround(native_h * mild_scale))));
			break;
		}
		case foveation_mode::aggressive: {
			const double ratio_cap = check_feature(feature::eye_gaze) ? 0.40 : 0.60;
			const double agg_scale = std::min(ratio_cap, decode_budget_scale(*this, native_w, native_h, 0.32, target_fps));
			sw = std::min<uint32_t>(sw, std::max<uint32_t>(1, uint32_t(std::lround(native_w * agg_scale))));
			sh = std::min<uint32_t>(sh, std::max<uint32_t>(1, uint32_t(std::lround(native_h * agg_scale))));
			break;
		}
		case foveation_mode::manual: {
			const double man_scale = effective_manual_stream_pct(native_w, native_h, max_swapchain_w, max_swapchain_h, target_fps) * 0.01;
			sw = std::min<uint32_t>(sw, std::max<uint32_t>(1, uint32_t(std::lround(native_w * man_scale))));
			sh = std::min<uint32_t>(sh, std::max<uint32_t>(1, uint32_t(std::lround(native_h * man_scale))));
			break;
		}
	}
	sw = std::min(snap64(sw), render_w);
	sh = std::min(snap64(sh), render_h);
	auto [fw, fh] = fit_eye_box(sw, sh, max_linear_eye_width, max_linear_eye_height);
	return {uint16_t(std::max<uint32_t>(64, fw & ~uint16_t(63))), uint16_t(std::max<uint32_t>(64, fh & ~uint16_t(63)))};
}

float configuration::get_height_offset() const
{
	std::lock_guard lock(mutex);
	return default_posture == posture::seated ? height_offset_seated : height_offset_standing;
}

void configuration::set_height_offset(float value)
{
	std::lock_guard lock(mutex);
	(default_posture == posture::seated ? height_offset_seated : height_offset_standing) = value;
}

posture configuration::get_posture() const
{
	std::lock_guard lock(mutex);
	return default_posture;
}

void configuration::set_posture(posture p)
{
	std::lock_guard lock(mutex);
	default_posture = p;
}

void configuration::set_pacing_mode(wivrn::pacing_mode mode)
{
	std::lock_guard lock(mutex);
	pacing_setting = mode;
	low_latency_display = (mode != wivrn::pacing_mode::smooth);
}

wivrn::pacing_mode configuration::get_pacing_mode() const
{
	std::lock_guard lock(mutex);
	if (pacing_setting)
		return *pacing_setting;
	return low_latency_display ? wivrn::pacing_mode::automatic : wivrn::pacing_mode::smooth;
}
