/*
 * WiVRn VR streaming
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

#include "audio_pipewire.h"

#include "driver/configuration.h"
#include "driver/wivrn_session.h"
#include "os/os_time.h"
#include "util/u_logging.h"
#include "utils/ring_buffer.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <magic_enum.hpp>
#include <memory>
#include <mutex>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <sstream>
#include <string_view>
#include <thread>

namespace wivrn
{

namespace
{
struct deleter
{
	void operator()(pw_main_loop * loop)
	{
		pw_main_loop_destroy(loop);
	}
	void operator()(pw_stream * stream)
	{
		pw_stream_set_active(stream, false);
		pw_stream_flush(stream, false);
		pw_stream_destroy(stream);
	}
};

// Default-device selection for the WiVRn audio nodes.
//
// wireplumber assigns session priorities in the 1000-1600 range for alsa
// sinks and 2000-2600 for sources, but the ranges vary across versions, so
// a fixed value near them is not a reliable way to win the default-device
// policy. The bump below lifts the WiVRn nodes above every assigned class:
// the policy then picks them on connect, and re-evaluates back to the
// previous device when they disappear on disconnect (verified live: after
// clearing the configured default with a bumped node still running, the
// policy picks it again immediately).
//
// On top of the bump, the wpctl helpers below capture the manually
// configured default (wpctl status "Settings / Default Configured Devices"
// section, identified by node name), override it once on connect, and
// restore it on disconnect. wpctl is not available inside the flatpak
// sandbox (the manifest only exposes the pipewire socket), where everything
// degrades to the priority bump alone. See todo/01-audio-auto-switch.md.
constexpr int sink_base_priority = 1700;
constexpr int source_base_priority = 2700;
constexpr int default_selection_priority_bump = 30000;

// Values of the audio-recording-device and audio-playback-device config
// keys: "disabled" leaves the defaults and the priority bump untouched,
// "headset" selects the WiVRn nodes, and anything else is a PipeWire node
// name selected in the dashboard. An empty config value falls back to
// "headset".
constexpr std::string_view audio_mode_disabled = "disabled";
constexpr std::string_view audio_mode_headset = "headset";

struct default_override_state
{
	std::mutex mutex;
	// wireplumber device ids of the manually configured defaults to restore,
	// empty on a side that had no manual default before the override
	std::string previous_sink_id;
	std::string previous_source_id;
	// true once a wpctl set-default override was applied on that side
	bool sink_overridden = false;
	bool source_overridden = false;
};

// Full wpctl status output, or empty when wpctl is not usable (not
// installed, e.g. inside the sandbox, or pipewire not running).
std::string wpctl_status()
{
	std::string output;
	FILE * pipe = popen("wpctl status 2>/dev/null", "r");
	if (pipe == nullptr)
		return output;
	char buffer[4096];
	while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
		output += buffer;
	if (pclose(pipe) != 0)
		output.clear();
	return output;
}

// wpctl set-default takes a wireplumber device id. Returns true on success.
bool wpctl_set_default(const std::string & id)
{
	return std::system((std::string("wpctl set-default ") + id + " >/dev/null 2>&1").c_str()) == 0;
}

// wpctl clear-default drops the configured defaults so the policy
// re-evaluates. Returns true on success.
bool wpctl_clear_default()
{
	return std::system("wpctl clear-default >/dev/null 2>&1") == 0;
}

struct wpctl_device_ids
{
	// ids of the nodes whose description matches the WiVRn sink/source
	std::string sink_id;
	std::string source_id;
	// node names of the manually configured defaults, when any
	std::string configured_sink_name;
	std::string configured_source_name;
	// all sink/source ids, for inspect-based node name resolution
	std::vector<std::string> sink_ids;
	std::vector<std::string> source_ids;
};

// Parses the Sinks:, Sources: and Settings sections of wpctl status.
// Device lines look like "  *   78. Description [vol: 0.75]"; the tree
// prefix contains utf-8 characters, so parsing scans for the first '*' or
// ascii digit instead of assuming fixed column positions. The configured
// defaults, when any, are listed under "Default Configured Devices:" as
// "<index>. <media class> <node name>" without tree characters.
wpctl_device_ids parse_wpctl_status(const std::string & status, const std::string & sink_description, const std::string & source_description)
{
	wpctl_device_ids result;
	enum section_t
	{
		none,
		sinks,
		sources,
		configured
	};
	section_t section = none;

	std::istringstream stream(status);
	std::string line;
	while (std::getline(stream, line))
	{
		// "Default Configured Devices:" contains "Devices:", so it must be
		// matched first
		if (line.find("Default Configured Devices:") != std::string::npos)
		{
			section = configured;
			continue;
		}
		if (line.find("Sinks:") != std::string::npos)
		{
			section = sinks;
			continue;
		}
		if (line.find("Sources:") != std::string::npos)
		{
			section = sources;
			continue;
		}
		if (line.find("Devices:") != std::string::npos or line.find("Filters:") != std::string::npos or line.find("Streams:") != std::string::npos or line.find("Video") != std::string::npos or line.find("Settings") != std::string::npos)
		{
			section = none;
			continue;
		}

		if (section == sinks or section == sources)
		{
			const bool is_sink = section == sinks;

			// skip the tree prefix, then accept an optional default marker
			size_t pos = 0;
			while (pos < line.size() and line[pos] != '*' and not(line[pos] >= '0' and line[pos] <= '9'))
				++pos;
			if (pos == line.size())
				continue;
			if (line[pos] == '*')
				++pos;
			while (pos < line.size() and line[pos] == ' ')
				++pos;

			size_t id_end = pos;
			while (id_end < line.size() and line[id_end] >= '0' and line[id_end] <= '9')
				++id_end;
			if (id_end == pos or id_end >= line.size() or line[id_end] != '.')
				continue;
			const std::string id = line.substr(pos, id_end - pos);

			auto name = std::string_view(line).substr(id_end + 1);
			const auto name_start = name.find_first_not_of(' ');
			if (name_start == std::string_view::npos)
				continue;
			name = name.substr(name_start);
			if (const auto bracket = name.find(" ["); bracket != std::string_view::npos)
				name = name.substr(0, bracket);
			while (not name.empty() and name.back() == ' ')
				name.remove_suffix(1);

			if (is_sink)
				result.sink_ids.push_back(id);
			else
				result.source_ids.push_back(id);

			if (is_sink and result.sink_id.empty() and name == sink_description)
				result.sink_id = id;
			else if (not is_sink and result.source_id.empty() and name == source_description)
				result.source_id = id;
		}
		else if (section == configured)
		{
			// "<index>. <media class> <node name>", e.g.
			// "         0. Audio/Sink    alsa_output.pci-0000_01_00.1.HiFi__sink"
			const auto dot = line.find(". ");
			if (dot == std::string::npos)
				continue;
			auto rest = std::string_view(line).substr(dot + 2);
			const auto space = rest.find(' ');
			if (space == std::string_view::npos)
				continue;
			const auto media_class = rest.substr(0, space);
			rest = rest.substr(space + 1);
			const auto name_start = rest.find_first_not_of(' ');
			if (name_start == std::string_view::npos)
				continue;
			rest = rest.substr(name_start);
			while (not rest.empty() and (rest.back() == ' ' or rest.back() == '\r'))
				rest.remove_suffix(1);

			if (media_class == "Audio/Sink")
				result.configured_sink_name = std::string(rest);
			else if (media_class == "Audio/Source")
				result.configured_source_name = std::string(rest);
		}
	}
	return result;
}

// Resolves a node name to its wireplumber device id by inspecting the ids
// collected from the Sinks:/Sources: sections. Returns empty on no match.
std::string resolve_node_id(const std::vector<std::string> & ids, const std::string & node_name)
{
	if (node_name.empty())
		return {};
	for (const auto & id: ids)
	{
		std::string out;
		FILE * pipe = popen((std::string("wpctl inspect ") + id + " 2>/dev/null").c_str(), "r");
		if (pipe == nullptr)
			continue;
		char buffer[1024];
		while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
			out += buffer;
		pclose(pipe);

		const auto marker = out.find("node.name = \"");
		if (marker == std::string::npos)
			continue;
		auto name = std::string_view(out).substr(marker + std::char_traits<char>::length("node.name = \""));
		const auto end = name.find('"');
		if (end == std::string_view::npos)
			continue;
		if (name.substr(0, end) == node_name)
			return id;
	}
	return {};
}

// Sleeps up to the given time in small steps, waking early on stop.
void stop_sleep(std::stop_token stop, int milliseconds)
{
	for (int i = 0; i < milliseconds and not stop.stop_requested(); i += 10)
		std::this_thread::sleep_for(std::chrono::milliseconds(std::min(10, milliseconds - i)));
}

// Runs on a helper thread started with the device: waits for wireplumber to
// register the audio nodes (device detection is asynchronous), captures the
// manually configured defaults once, then overrides them with set-default to
// the configured target: the WiVRn nodes in headset mode, the configured
// node name otherwise, and nothing at all in disabled mode. Retries briefly
// so a late registration does not lose the override; any failure leaves the
// priority bump as the only mechanism.
void apply_default_override(
        const std::string & sink_description,
        const std::string & source_description,
        std::string_view sink_mode,
        std::string_view source_mode,
        const std::shared_ptr<default_override_state> & state,
        std::stop_token stop)
{
	stop_sleep(stop, 500);

	for (int attempt = 0; attempt < 6 and not stop.stop_requested(); ++attempt)
	{
		const std::string status = wpctl_status();
		if (status.empty())
		{
			U_LOG_D("audio: wpctl unavailable, keeping priority-based default selection only");
			return;
		}

		const auto ids = parse_wpctl_status(status, sink_description, source_description);

		if (attempt == 0)
		{
			// Capture the configured defaults once, on the first query, so
			// later retries cannot overwrite what the user had set.
			std::scoped_lock lock(state->mutex);
			state->previous_sink_id = resolve_node_id(ids.sink_ids, ids.configured_sink_name);
			state->previous_source_id = resolve_node_id(ids.source_ids, ids.configured_source_name);
		}

		// Per-attempt targets: a side is done when its mode is disabled or
		// its override already landed; an enabled side whose target has not
		// shown up in wpctl yet keeps the retry going, because wireplumber
		// registers the device nodes asynchronously.
		std::string sink_target;
		std::string source_target;
		if (sink_mode != audio_mode_disabled)
			sink_target = sink_mode == audio_mode_headset ? ids.sink_id : resolve_node_id(ids.sink_ids, std::string(sink_mode));
		if (source_mode != audio_mode_disabled)
			source_target = source_mode == audio_mode_headset ? ids.source_id : resolve_node_id(ids.source_ids, std::string(source_mode));

		bool sink_done = false;
		bool source_done = false;
		{
			std::scoped_lock lock(state->mutex);
			sink_done = sink_mode == audio_mode_disabled or state->sink_overridden;
			source_done = source_mode == audio_mode_disabled or state->source_overridden;
		}
		if (sink_done and source_done)
			break;

		if (not sink_done and not sink_target.empty() and wpctl_set_default(sink_target))
		{
			std::scoped_lock lock(state->mutex);
			state->sink_overridden = true;
			U_LOG_I("audio: set the default audio output to the configured device (wireplumber id %s)", sink_target.c_str());
		}
		if (not source_done and not source_target.empty() and wpctl_set_default(source_target))
		{
			std::scoped_lock lock(state->mutex);
			state->source_overridden = true;
			U_LOG_I("audio: set the default audio input to the configured device (wireplumber id %s)", source_target.c_str());
		}

		if (stop.stop_requested())
			return;
		stop_sleep(stop, 400);
	}

	// A configured device that never appeared leaves the override off and the
	// policy selection stands, so this is worth one warning, not a retry loop.
	if (not stop.stop_requested())
	{
		std::scoped_lock lock(state->mutex);
		if (sink_mode != audio_mode_disabled and sink_mode != audio_mode_headset and not state->sink_overridden)
			U_LOG_W("audio: the configured default audio output \"%s\" was not found", std::string(sink_mode).c_str());
		if (source_mode != audio_mode_disabled and source_mode != audio_mode_headset and not state->source_overridden)
			U_LOG_W("audio: the configured default audio input \"%s\" was not found", std::string(source_mode).c_str());
	}
}

// Undoes the override: drops the configured defaults when a side had none
// before (the policy then re-selects a device), and re-configures the sides
// that had a manual default. Runs from the destructor, before the nodes are
// destroyed, so wireplumber never sees the default node vanish mid-restore.
void restore_default_overrides(const std::shared_ptr<default_override_state> & state)
{
	if (not state)
		return;

	std::string previous_sink_id;
	std::string previous_source_id;
	bool sink_overridden = false;
	bool source_overridden = false;
	{
		std::scoped_lock lock(state->mutex);
		previous_sink_id = state->previous_sink_id;
		previous_source_id = state->previous_source_id;
		sink_overridden = state->sink_overridden;
		source_overridden = state->source_overridden;
	}

	if (not(sink_overridden or source_overridden))
		return;

	const bool need_clear = (sink_overridden and previous_sink_id.empty()) or (source_overridden and previous_source_id.empty());
	if (need_clear)
	{
		// clear-default drops every configured default, so it must run
		// before the per-side restores below
		wpctl_clear_default();
		U_LOG_I("audio: cleared the audio default override, the policy re-selects a device");
	}

	// clear-default dropped every configured default, including sides this
	// code never overrode, so a clear must be followed by restoring every
	// remembered default; without one only the overridden sides need it.
	if ((need_clear or sink_overridden) and not previous_sink_id.empty())
	{
		if (wpctl_set_default(previous_sink_id))
			U_LOG_I("audio: restored the default audio sink (wireplumber id %s)", previous_sink_id.c_str());
		else
			U_LOG_W("audio: could not restore the default audio sink (wireplumber id %s)", previous_sink_id.c_str());
	}
	if ((need_clear or source_overridden) and not previous_source_id.empty())
	{
		if (wpctl_set_default(previous_source_id))
			U_LOG_I("audio: restored the default audio source (wireplumber id %s)", previous_source_id.c_str());
		else
			U_LOG_W("audio: could not restore the default audio source (wireplumber id %s)", previous_source_id.c_str());
	}
}

struct pipewire_device : public audio_device
{
	to_headset::audio_stream_description desc;
	wivrn_session & session;

	std::unique_ptr<pw_main_loop, deleter> pw_loop;

	struct speaker_sample
	{
		XrTime timestamp;
		std::vector<uint8_t> data;
	};

	std::unique_ptr<pw_stream, deleter> speaker;
	utils::ring_buffer<speaker_sample, 100> speaker_samples;
	std::atomic<uint64_t> speaker_seq{0};
	pw_stream_events speaker_events{
	        .version = PW_VERSION_STREAM_EVENTS,
	        .process = &pipewire_device::speaker_process,
	};

	utils::ring_buffer<audio_data, 100> mic_samples;
	std::atomic<size_t> mic_buffer_size_bytes;
	audio_data mic_current;
	std::unique_ptr<pw_stream, deleter> microphone;
	std::atomic<std::underlying_type_t<pw_stream_state>> mic_state{PW_STREAM_STATE_UNCONNECTED};
	pw_stream_events mic_events{
	        .version = PW_VERSION_STREAM_EVENTS,
	        .state_changed = &pipewire_device::mic_state_changed,
	        .process = &pipewire_device::mic_process,
	};
	std::jthread thread;
	std::jthread speaker_thread;

	// Default-device override: the helper thread captures the manually
	// configured wireplumber defaults and overrides them once our nodes are
	// registered; the destructor restores them. See the wpctl helpers above.
	std::shared_ptr<default_override_state> override_state;
	std::jthread override_thread;

	static void speaker_process(void * self_v);
	static void mic_process(void * self_v);
	static void mic_state_changed(void * self_v, pw_stream_state old, pw_stream_state state, const char * error);

	void process_mic_data(wivrn::audio_data &&) override;
	void pause() override;
	void resume() override;

	void speaker_worker(std::stop_token stop)
	{
		while (not stop.stop_requested())
		{
			uint64_t seq = speaker_seq.load(std::memory_order_acquire);
			bool drained = false;
			while (auto sample = speaker_samples.read())
			{
				drained = true;
				try
				{
					session.send_control(audio_data{
					        .timestamp = sample->timestamp,
					        .payload = std::span(sample->data),
					});
				}
				catch (std::exception & e)
				{
					U_LOG_D("Failed to send audio data: %s", e.what());
				}
			}
			if (drained)
				continue;
			if (stop.stop_requested())
				break;
			speaker_seq.wait(seq, std::memory_order_acquire);
		}
	}

	~pipewire_device()
	{
		// Stop the override helper, then restore the defaults it changed
		// while our nodes still exist.
		if (override_thread.joinable())
		{
			override_thread.request_stop();
			override_thread.join();
		}
		restore_default_overrides(override_state);
		pw_main_loop_quit(pw_loop.get());
		if (thread.joinable())
			thread.join();
		if (speaker_thread.joinable())
		{
			speaker_thread.request_stop();
			speaker_seq.fetch_add(1, std::memory_order_release);
			speaker_seq.notify_one();
			speaker_thread.join();
		}
	}

	pipewire_device(
	        const std::string & source_name,
	        const std::string & source_description,
	        const std::string & sink_name,
	        const std::string & sink_description,
	        const wivrn::from_headset::headset_info_packet & info,
	        wivrn::wivrn_session & session) :
	        session(session)
	{
		// Audio device switching targets, read once per session so a config
		// change applies on the next connection. An empty value falls back to
		// "headset"; an unreadable config keeps the headset defaults.
		std::string sink_mode = "headset";
		std::string source_mode = "headset";
		try
		{
			const wivrn::configuration audio_config;
			sink_mode = audio_config.audio_playback_device.empty() ? "headset" : audio_config.audio_playback_device;
			source_mode = audio_config.audio_recording_device.empty() ? "headset" : audio_config.audio_recording_device;
		}
		catch (std::exception & e)
		{
			U_LOG_W("audio: could not read the configuration, keeping the headset switching defaults: %s", e.what());
		}

		int argc = 0;
		pw_init(&argc, nullptr);

		pw_loop.reset(pw_main_loop_new(nullptr));
		if (info.speaker)
		{
			desc.speaker = {
			        .num_channels = info.speaker->num_channels,
			        .sample_rate = info.speaker->sample_rate,
			};

			// Calculate quantum size: 5ms buffer for low latency while maintaining stability
			// Smaller buffers (<5ms) risk underruns, larger ones (>10ms) add perceptible latency
			uint32_t quantum_size = (desc.speaker->sample_rate * 5) / 1000;

			std::string rate_str = std::format("1/{}", desc.speaker->sample_rate);
			std::string latency_str = std::format("{}/{}", quantum_size, desc.speaker->sample_rate);
			// The bump only applies in headset mode; a configured device is
			// selected explicitly through the wpctl override instead
			const std::string priority = std::to_string(sink_base_priority + (sink_mode == audio_mode_headset ? default_selection_priority_bump : 0));

			speaker.reset(pw_stream_new_simple(
			        pw_main_loop_get_loop(pw_loop.get()),
			        sink_name.c_str(),
			        pw_properties_new(
			                PW_KEY_NODE_NAME,
			                sink_name.c_str(),
			                PW_KEY_NODE_DESCRIPTION,
			                sink_description.c_str(),
			                PW_KEY_MEDIA_TYPE,
			                "Audio",
			                PW_KEY_MEDIA_CATEGORY,
			                "Capture",
			                PW_KEY_MEDIA_CLASS,
			                "Audio/Sink",
			                PW_KEY_MEDIA_ROLE,
			                "Game",
			                PW_KEY_PRIORITY_SESSION,
			                priority.c_str(),
			                PW_KEY_NODE_RATE,
			                // Set stream rate to match client, preventing PipeWire from doing
			                // unnecessary resampling which degrades audio quality
			                rate_str.c_str(),
			                // Declare target latency to help PipeWire optimize buffering
			                PW_KEY_NODE_LATENCY,
			                latency_str.c_str(),
			                NULL),
			        &speaker_events,
			        this));

			std::vector<uint8_t> buffer(1024);
			spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer.data(), uint32_t(buffer.size()));

			spa_audio_info_raw audio_info{
			        .format = SPA_AUDIO_FORMAT_S16,
			        .rate = desc.speaker->sample_rate,
			        .channels = desc.speaker->num_channels,
			};

			switch (audio_info.channels)
			{
				case 1:
					audio_info.position[0] = SPA_AUDIO_CHANNEL_MONO;
					break;
				case 2:
					audio_info.position[0] = SPA_AUDIO_CHANNEL_FL;
					audio_info.position[1] = SPA_AUDIO_CHANNEL_FR;
					break;
				default:
					U_LOG_W("No known audio mapping for %d channels speaker", audio_info.channels);
			}

			const spa_pod * params[1];
			params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &audio_info);

			// Stream flags:
			// - DRIVER: makes this node the graph clock master, preventing sync drift in the audio chain
			if (pw_stream_connect(
			            speaker.get(),
			            PW_DIRECTION_INPUT,
			            PW_ID_ANY,
			            pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
			            params,
			            1) < 0)
				throw std::runtime_error("failed to connect speaker stream");
			U_LOG_I("pipewire speaker stream created (quantum: %u frames, %.2f ms)", quantum_size, (quantum_size * 1000.0) / desc.speaker->sample_rate);
		}

		if (info.microphone)
		{
			desc.microphone = {
			        .num_channels = info.microphone->num_channels,
			        .sample_rate = info.microphone->sample_rate,
			};

			// Calculate quantum size: 5ms buffer for low latency while maintaining stability
			// Smaller buffers (<5ms) risk underruns, larger ones (>10ms) add perceptible latency
			uint32_t quantum_size = (desc.microphone->sample_rate * 5) / 1000;

			std::string rate_str = std::format("1/{}", desc.microphone->sample_rate);
			std::string latency_str = std::format("{}/{}", quantum_size, desc.microphone->sample_rate);
			const std::string priority = std::to_string(source_base_priority + (source_mode == audio_mode_headset ? default_selection_priority_bump : 0));

			microphone.reset(pw_stream_new_simple(
			        pw_main_loop_get_loop(pw_loop.get()),
			        source_name.c_str(),
			        pw_properties_new(
			                PW_KEY_NODE_NAME,
			                source_name.c_str(),
			                PW_KEY_NODE_DESCRIPTION,
			                source_description.c_str(),
			                PW_KEY_MEDIA_TYPE,
			                "Audio",
			                PW_KEY_MEDIA_CATEGORY,
			                "Playback",
			                PW_KEY_MEDIA_CLASS,
			                "Audio/Source",
			                PW_KEY_MEDIA_ROLE,
			                "Game",
			                PW_KEY_PRIORITY_SESSION,
			                priority.c_str(),
			                PW_KEY_NODE_RATE,
			                // Set stream rate to match client, preventing PipeWire from doing
			                // unnecessary resampling which degrades audio quality
			                rate_str.c_str(),
			                // Declare target latency to help PipeWire optimize buffering
			                PW_KEY_NODE_LATENCY,
			                latency_str.c_str(),
			                NULL),
			        &mic_events,
			        this));
			std::vector<uint8_t> buffer(1024);
			spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer.data(), uint32_t(buffer.size()));

			spa_audio_info_raw audio_info{
			        .format = SPA_AUDIO_FORMAT_S16,
			        .rate = desc.microphone->sample_rate,
			        .channels = desc.microphone->num_channels,
			};

			switch (audio_info.channels)
			{
				case 1:
					audio_info.position[0] = SPA_AUDIO_CHANNEL_MONO;
					break;
				case 2:
					audio_info.position[0] = SPA_AUDIO_CHANNEL_FL;
					audio_info.position[1] = SPA_AUDIO_CHANNEL_FR;
					break;
				default:
					U_LOG_W("No known audio mapping for %d channels microphone", audio_info.channels);
			}

			const spa_pod * params[1];
			params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &audio_info);

			if (pw_stream_connect(
			            microphone.get(),
			            PW_DIRECTION_OUTPUT,
			            PW_ID_ANY,
			            pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
			            params,
			            1) < 0)
				throw std::runtime_error("failed to connect microphone stream");
			U_LOG_I("pipewire microphone stream created (quantum: %u frames, %.2f ms)", quantum_size, (quantum_size * 1000.0) / desc.microphone->sample_rate);
		}

		if (desc.speaker or desc.microphone)
		{
			if (desc.speaker)
			{
				speaker_thread = std::jthread([this](std::stop_token stop) {
					speaker_worker(stop);
				});
			}

			thread = std::jthread(
			        [this](std::stop_token) {
				        pw_main_loop_run(pw_loop.get());
				        speaker.reset();
				        microphone.reset();
			        });

			// Capture and override the default audio devices off the session
			// path: wireplumber registers our nodes asynchronously, so this
			// waits briefly and retries instead of blocking session creation.
			override_state = std::make_shared<default_override_state>();
			override_thread = std::jthread(
			        [sink_description, source_description, sink_mode, source_mode, state = override_state](std::stop_token stop) {
				        stop_sleep(stop, 500);
				        apply_default_override(sink_description, source_description, sink_mode, source_mode, state, stop);
			        });
		}
	}
};
} // namespace

void pipewire_device::mic_process(void * self_v)
{
	auto self = (pipewire_device *)self_v;
	auto buffer = pw_stream_dequeue_buffer(self->microphone.get());
	if (not buffer)
	{
		U_LOG_W("Out of buffers: %s", strerror(errno));
		return;
	}

	const auto & data = buffer->buffer->datas[0];
	uint8_t * data_ptr = (uint8_t *)data.data;
	if (not data.data)
	{
		pw_stream_queue_buffer(self->microphone.get(), buffer);
		return;
	}

	const size_t frame_size = self->desc.microphone->num_channels * sizeof(int16_t);

	// Use consistent buffer size based on stream quantum
#if PW_CHECK_VERSION(0, 3, 49)
	size_t num_frames = buffer->requested;
#else
	size_t num_frames = 0;
#endif
	if (num_frames == 0)
	{
		uint32_t quantum_size = (self->desc.microphone->sample_rate * 5) / 1000;
		num_frames = std::min<size_t>(quantum_size, data.maxsize / frame_size);
	}
	data.chunk->offset = 0;
	data.chunk->size = 0;
	data.chunk->stride = frame_size;

	while (num_frames != 0)
	{
		// remaining bytes in existing buffer
		auto & current = self->mic_current;
		ptrdiff_t tmp_remain = current.payload.size_bytes();
		// limit to requested frames
		tmp_remain = std::min<ptrdiff_t>(tmp_remain, num_frames * frame_size);
		if (tmp_remain)
		{
			memcpy(data_ptr, current.payload.data(), tmp_remain);
			current.payload = current.payload.subspan(tmp_remain);
			data_ptr += tmp_remain;
			data.chunk->size += tmp_remain;
			num_frames -= tmp_remain / frame_size;
			self->mic_buffer_size_bytes -= tmp_remain;
		}
		else
		{
			auto tmp = self->mic_samples.read();
			if (not tmp)
				break;
			self->mic_current = std::move(*tmp);
		}
	}
	pw_stream_queue_buffer(self->microphone.get(), buffer);

	// discard excess data, so we don't accumulate latency
	size_t target_buffer_size = frame_size * self->desc.microphone->sample_rate * 0.08;
	while (self->mic_buffer_size_bytes > target_buffer_size and self->mic_samples.size() > 1)
	{
		auto tmp = self->mic_samples.read();
		if (not tmp)
			break;
		self->mic_buffer_size_bytes -= tmp->payload.size_bytes();
		U_LOG_D("Audio sync: discard %zd bytes", tmp->payload.size_bytes());
	}
}

void pipewire_device::mic_state_changed(void * self_v, pw_stream_state old, pw_stream_state state, const char * error)
{
	auto self = (pipewire_device *)self_v;
	self->mic_state = state;
	if (error)
		U_LOG_I("Microphone state changed from %s to %s (error: %s)", magic_enum::enum_name(old).data(), magic_enum::enum_name(state).data(), error);
	else
		U_LOG_I("Microphone state changed from %s to %s", magic_enum::enum_name(old).data(), magic_enum::enum_name(state).data());
	switch (state)
	{
		case PW_STREAM_STATE_ERROR:
			U_LOG_W("Error on microphone stream: %s", error);
			return;
		case PW_STREAM_STATE_UNCONNECTED:
		case PW_STREAM_STATE_CONNECTING:
		case PW_STREAM_STATE_PAUSED:
			try
			{
				self->session.send_control(to_headset::feature_control{to_headset::feature_control::microphone, false});
			}
			catch (std::exception & e)
			{
				U_LOG_W("failed to update microphone state: %s", e.what());
			}
			return;
		case PW_STREAM_STATE_STREAMING:
			try
			{
				self->session.send_control(to_headset::feature_control{to_headset::feature_control::microphone, true});
			}
			catch (std::exception & e)
			{
				U_LOG_W("failed to update microphone state: %s", e.what());
			}
			return;
	}
}

void pipewire_device::speaker_process(void * self_v)
{
	auto self = (pipewire_device *)self_v;
	auto buffer = pw_stream_dequeue_buffer(self->speaker.get());
	if (not buffer)
	{
		U_LOG_W("Out of buffers: %s", strerror(errno));
		return;
	}

	const auto & data = buffer->buffer->datas[0];
	if (not data.data)
	{
		pw_stream_queue_buffer(self->speaker.get(), buffer);
		return;
	}

	if (data.chunk->size > 0)
	{
		const auto * begin = (const uint8_t *)data.data + data.chunk->offset;
		speaker_sample sample{
		        .timestamp = self->session.get_offset().to_headset(os_monotonic_get_ns()),
		        .data = std::vector<uint8_t>(begin, begin + data.chunk->size),
		};
		if (self->speaker_samples.write(std::move(sample)))
		{
			self->speaker_seq.fetch_add(1, std::memory_order_release);
			self->speaker_seq.notify_one();
		}
		else
		{
			U_LOG_D("Speaker ring buffer full, dropping audio frame");
		}
	}
	pw_stream_queue_buffer(self->speaker.get(), buffer);
}

void pipewire_device::process_mic_data(wivrn::audio_data && sample)
{
	auto size = sample.payload.size_bytes();
	if (mic_samples.write(std::move(sample)))
		mic_buffer_size_bytes += size;
}

void pipewire_device::pause()
{
}

void pipewire_device::resume()
{
	session.send_control(to_headset::audio_stream_description{desc});
	session.send_control(to_headset::feature_control{to_headset::feature_control::microphone, mic_state == PW_STREAM_STATE_STREAMING});
}

std::unique_ptr<audio_device> create_pipewire_handle(
        const std::string & source_name,
        const std::string & source_description,
        const std::string & sink_name,
        const std::string & sink_description,
        const wivrn::from_headset::headset_info_packet & info,
        wivrn_session & session)
{
	try
	{
		return std::make_unique<pipewire_device>(
		        source_name, source_description, sink_name, sink_description, info, session);
	}
	catch (std::exception & e)
	{
		U_LOG_I("Pipewire backend creation failed: %s", e.what());
		return nullptr;
	}
}
} // namespace wivrn
