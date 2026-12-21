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
#include "utils/flatpak.h"
#include "utils/ring_buffer.h"
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <magic_enum.hpp>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>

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
// On top of the bump, the PipeWire metadata helpers below capture any
// manually configured default from the "default" PipeWire metadata object
// (default.configured.audio.sink / default.configured.audio.source), override
// it once on connect, and restore or clear it on disconnect. Native installs
// write directly via pw_metadata_set_property; inside Flatpak, PipeWire's
// module-access strips write permission from the "default" metadata object,
// so writes go through flatpak-spawn --host pw-metadata (with wpctl fallback).
// See todo/01-audio-auto-switch.md.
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

constexpr const char * metadata_key_configured_sink = "default.configured.audio.sink";
constexpr const char * metadata_key_configured_source = "default.configured.audio.source";
constexpr const char * metadata_key_active_sink = "default.audio.sink";
constexpr const char * metadata_key_active_source = "default.audio.source";

struct default_override_state
{
	std::mutex mutex;
	// node.name of the manually configured defaults to restore;
	// empty on a side that had no manual default before the override
	std::string previous_sink_name;
	std::string previous_source_name;
	// true once an override was written to default.configured.audio.* on that side
	bool sink_overridden = false;
	bool source_overridden = false;
};

// Extracts "name" from a PipeWire metadata JSON payload such as
// {"name":"alsa_output..."}. Returns empty on null or invalid JSON.
std::string extract_metadata_node_name(const char * value)
{
	if (value == nullptr or *value == '\0')
		return {};
	try
	{
		const auto json = nlohmann::json::parse(value);
		if (json.is_object())
		{
			if (const auto it = json.find("name"); it != json.end() and it->is_string())
				return it->get<std::string>();
		}
	}
	catch (const nlohmann::json::exception &)
	{
	}
	return {};
}

// Runs a command directly without a shell, redirecting stdio to /dev/null.
bool run_command_argv(const std::vector<std::string> & args)
{
	if (args.empty())
		return false;

	std::vector<char *> argv;
	argv.reserve(args.size() + 1);
	for (const auto & arg: args)
		argv.push_back(const_cast<char *>(arg.c_str()));
	argv.push_back(nullptr);

	const pid_t pid = fork();
	if (pid < 0)
		return false;
	if (pid == 0)
	{
		if (const int devnull = open("/dev/null", O_RDWR); devnull >= 0)
		{
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO)
				close(devnull);
		}
		execvp(argv[0], argv.data());
		_exit(127);
	}

	int status = 0;
	while (waitpid(pid, &status, 0) < 0)
	{
		if (errno != EINTR)
			return false;
	}
	return WIFEXITED(status) and WEXITSTATUS(status) == 0;
}

// Short-lived PipeWire client that snapshots Audio/Sink and Audio/Source nodes
// plus the "default" metadata object, and updates default.configured.audio.*.
class pw_default_metadata
{
	pw_main_loop * loop = nullptr;
	pw_context * context = nullptr;
	pw_core * core = nullptr;
	pw_registry * registry = nullptr;
	pw_metadata * metadata = nullptr;
	spa_source * timer = nullptr;

	spa_hook core_listener{};
	spa_hook registry_listener{};
	spa_hook metadata_listener{};

	uint32_t metadata_proxy_id = SPA_ID_INVALID;
	int pending_seq = 0;
	int last_error = 0;
	bool timed_out = false;
	bool can_write_metadata = false;

	static void on_timeout(void * data, uint64_t)
	{
		auto * self = static_cast<pw_default_metadata *>(data);
		self->timed_out = true;
		pw_main_loop_quit(self->loop);
	}

	static void on_core_done(void * data, uint32_t id, int seq)
	{
		auto * self = static_cast<pw_default_metadata *>(data);
		if (id == PW_ID_CORE and seq == self->pending_seq)
			pw_main_loop_quit(self->loop);
	}

	static void on_core_error(void * data, uint32_t id, int, int res, const char * message)
	{
		auto * self = static_cast<pw_default_metadata *>(data);
		if (id == PW_ID_CORE or id == self->metadata_proxy_id)
		{
			self->last_error = res;
			U_LOG_D("audio: PipeWire metadata error on id %u: %d (%s)", id, res, message ? message : "");
			if (id == PW_ID_CORE)
				pw_main_loop_quit(self->loop);
		}
	}

	static int on_metadata_property(void * data, uint32_t subject, const char * key, const char *, const char * value)
	{
		auto * self = static_cast<pw_default_metadata *>(data);
		if (subject != PW_ID_CORE or key == nullptr)
			return 0;

		const std::string_view key_sv(key);
		if (key_sv == metadata_key_configured_sink)
			self->configured_sink = extract_metadata_node_name(value);
		else if (key_sv == metadata_key_configured_source)
			self->configured_source = extract_metadata_node_name(value);
		else if (key_sv == metadata_key_active_sink)
			self->active_sink = extract_metadata_node_name(value);
		else if (key_sv == metadata_key_active_source)
			self->active_source = extract_metadata_node_name(value);
		return 0;
	}

	static void on_registry_global(void * data, uint32_t id, uint32_t permissions, const char * type, uint32_t, const spa_dict * props)
	{
		auto * self = static_cast<pw_default_metadata *>(data);
		if (type == nullptr or props == nullptr)
			return;

		if (std::strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0)
		{
			const char * name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
			if (self->metadata == nullptr and name != nullptr and std::strcmp(name, "default") == 0)
			{
				self->can_write_metadata = (permissions & (PW_PERM_W | PW_PERM_X)) == (PW_PERM_W | PW_PERM_X);
				self->metadata = static_cast<pw_metadata *>(pw_registry_bind(self->registry, id, type, PW_VERSION_METADATA, 0));
				if (self->metadata != nullptr)
				{
					self->metadata_proxy_id = pw_proxy_get_id(reinterpret_cast<pw_proxy *>(self->metadata));
					pw_metadata_add_listener(self->metadata, &self->metadata_listener, &metadata_events, self);
					if (const int seq = pw_core_sync(self->core, PW_ID_CORE, self->pending_seq); seq >= 0)
						self->pending_seq = seq;
				}
			}
		}
		else if (std::strcmp(type, PW_TYPE_INTERFACE_Node) == 0)
		{
			const char * media_class = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
			const char * node_name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
			if (media_class == nullptr or node_name == nullptr)
				return;
			if (std::strcmp(media_class, "Audio/Sink") == 0)
				self->sinks[node_name] = id;
			else if (std::strcmp(media_class, "Audio/Source") == 0)
				self->sources[node_name] = id;
		}
	}

	static constexpr pw_core_events core_events{
	        .version = PW_VERSION_CORE_EVENTS,
	        .done = &pw_default_metadata::on_core_done,
	        .error = &pw_default_metadata::on_core_error,
	};
	static constexpr pw_registry_events registry_events{
	        .version = PW_VERSION_REGISTRY_EVENTS,
	        .global = &pw_default_metadata::on_registry_global,
	};
	static constexpr pw_metadata_events metadata_events{
	        .version = PW_VERSION_METADATA_EVENTS,
	        .property = &pw_default_metadata::on_metadata_property,
	};

	bool roundtrip()
	{
		last_error = 0;
		timed_out = false;
		const int seq = pw_core_sync(core, PW_ID_CORE, pending_seq);
		if (seq < 0)
			return false;
		pending_seq = seq;

		timespec timeout{.tv_sec = 2, .tv_nsec = 0};
		pw_loop_update_timer(pw_main_loop_get_loop(loop), timer, &timeout, nullptr, false);
		pw_main_loop_run(loop);
		timespec disarm{.tv_sec = 0, .tv_nsec = 0};
		pw_loop_update_timer(pw_main_loop_get_loop(loop), timer, &disarm, nullptr, false);
		return not timed_out and last_error == 0;
	}

public:
	std::string configured_sink;
	std::string configured_source;
	std::string active_sink;
	std::string active_source;
	std::unordered_map<std::string, uint32_t> sinks;
	std::unordered_map<std::string, uint32_t> sources;

	pw_default_metadata() = default;
	pw_default_metadata(const pw_default_metadata &) = delete;
	pw_default_metadata & operator=(const pw_default_metadata &) = delete;

	~pw_default_metadata()
	{
		if (timer != nullptr)
			pw_loop_destroy_source(pw_main_loop_get_loop(loop), timer);
		if (metadata != nullptr)
		{
			spa_hook_remove(&metadata_listener);
			pw_proxy_destroy(reinterpret_cast<pw_proxy *>(metadata));
		}
		if (registry != nullptr)
		{
			spa_hook_remove(&registry_listener);
			pw_proxy_destroy(reinterpret_cast<pw_proxy *>(registry));
		}
		if (core != nullptr)
		{
			spa_hook_remove(&core_listener);
			pw_core_disconnect(core);
		}
		if (context != nullptr)
			pw_context_destroy(context);
		if (loop != nullptr)
			pw_main_loop_destroy(loop);
	}

	bool connect()
	{
		loop = pw_main_loop_new(nullptr);
		if (loop == nullptr)
			return false;
		timer = pw_loop_add_timer(pw_main_loop_get_loop(loop), &pw_default_metadata::on_timeout, this);
		if (timer == nullptr)
			return false;
		context = pw_context_new(pw_main_loop_get_loop(loop), nullptr, 0);
		if (context == nullptr)
			return false;
		core = pw_context_connect(context, nullptr, 0);
		if (core == nullptr)
			return false;
		pw_core_add_listener(core, &core_listener, &core_events, this);
		registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
		if (registry == nullptr)
			return false;
		pw_registry_add_listener(registry, &registry_listener, &registry_events, this);
		return roundtrip() and metadata != nullptr;
	}

	bool set_configured_default(const char * key, const std::string & node_name, std::optional<uint32_t> fallback_node_id)
	{
		const std::string json_value = nlohmann::json{{"name", node_name}}.dump();
		if (metadata != nullptr and can_write_metadata)
		{
			if (pw_metadata_set_property(metadata, PW_ID_CORE, key, "Spa:String:JSON", json_value.c_str()) >= 0 and roundtrip())
				return true;
		}
		if (wivrn::is_flatpak())
		{
			if (run_command_argv({"flatpak-spawn", "--host", "pw-metadata", "-n", "default", "0", key, json_value, "Spa:String:JSON"}))
				return true;
			if (fallback_node_id and run_command_argv({"flatpak-spawn", "--host", "wpctl", "set-default", std::to_string(*fallback_node_id)}))
				return true;
		}
		return false;
	}

	bool clear_configured_default(const char * key)
	{
		if (metadata != nullptr and can_write_metadata)
		{
			if (pw_metadata_set_property(metadata, PW_ID_CORE, key, nullptr, nullptr) >= 0 and roundtrip())
				return true;
		}
		if (wivrn::is_flatpak())
		{
			if (run_command_argv({"flatpak-spawn", "--host", "pw-metadata", "-n", "default", "-d", "0", key}))
				return true;
		}
		return false;
	}
};

// Sleeps up to the given time in small steps, waking early on stop.
void stop_sleep(std::stop_token stop, int milliseconds)
{
	for (int i = 0; i < milliseconds and not stop.stop_requested(); i += 10)
		std::this_thread::sleep_for(std::chrono::milliseconds(std::min(10, milliseconds - i)));
}

// Runs on a helper thread started with the device: waits for PipeWire to
// register the audio nodes (device detection is asynchronous), captures any
// manually configured defaults once, then overrides them to the configured
// target: the WiVRn nodes in headset mode, the configured node name otherwise,
// and nothing at all in disabled mode. Retries briefly so a late registration
// does not lose the override; any failure leaves the priority bump as the only
// mechanism.
void apply_default_override(
        const std::string & sink_name,
        const std::string & source_name,
        const std::string & headset_sink_name,
        const std::string & headset_source_name,
        std::string_view sink_mode,
        std::string_view source_mode,
        const std::shared_ptr<default_override_state> & state,
        std::stop_token stop)
{
	std::string sink_target;
	std::string source_target;
	if (sink_mode != audio_mode_disabled)
		sink_target = sink_mode == audio_mode_headset ? sink_name : std::string(sink_mode);
	if (source_mode != audio_mode_disabled)
		source_target = source_mode == audio_mode_headset ? source_name : std::string(source_mode);

	if (sink_target.empty() and source_target.empty())
		return;

	stop_sleep(stop, 500);

	bool sink_done = sink_target.empty();
	bool source_done = source_target.empty();
	bool captured = false;

	for (int attempt = 0; attempt < 6 and not stop.stop_requested(); ++attempt)
	{
		pw_default_metadata client;
		if (not client.connect())
		{
			U_LOG_D("audio: PipeWire metadata unavailable, keeping priority-based default selection only");
			return;
		}

		if (not captured)
		{
			// Capture the configured defaults once, on the first query, so
			// later retries cannot overwrite what the user had set. Ignore
			// stale entries pointing at our own WiVRn nodes from an earlier crash.
			std::scoped_lock lock(state->mutex);
			if (client.configured_sink != sink_name and client.configured_sink != headset_sink_name)
				state->previous_sink_name = client.configured_sink;
			if (client.configured_source != source_name and client.configured_source != headset_source_name)
				state->previous_source_name = client.configured_source;
			captured = true;
		}

		if (not sink_done)
		{
			if (const auto it = client.sinks.find(sink_target); it != client.sinks.end())
			{
				if (sink_mode == audio_mode_headset and client.configured_sink.empty() and client.active_sink == sink_target)
				{
					sink_done = true;
					U_LOG_I("audio: default audio output already switched to \"%s\" via priority", sink_target.c_str());
				}
				else if (sink_mode != audio_mode_headset and client.configured_sink == sink_target)
				{
					sink_done = true;
				}
				else if (client.set_configured_default(metadata_key_configured_sink, sink_target, it->second))
				{
					std::scoped_lock lock(state->mutex);
					state->sink_overridden = true;
					sink_done = true;
					U_LOG_I("audio: set the default audio output to \"%s\"", sink_target.c_str());
				}
				else
				{
					U_LOG_W("audio: could not override the default audio output to \"%s\"", sink_target.c_str());
					sink_done = true;
				}
			}
		}

		if (not source_done)
		{
			if (const auto it = client.sources.find(source_target); it != client.sources.end())
			{
				if (source_mode == audio_mode_headset and client.configured_source.empty() and client.active_source == source_target)
				{
					source_done = true;
					U_LOG_I("audio: default audio input already switched to \"%s\" via priority", source_target.c_str());
				}
				else if (source_mode != audio_mode_headset and client.configured_source == source_target)
				{
					source_done = true;
				}
				else if (client.set_configured_default(metadata_key_configured_source, source_target, it->second))
				{
					std::scoped_lock lock(state->mutex);
					state->source_overridden = true;
					source_done = true;
					U_LOG_I("audio: set the default audio input to \"%s\"", source_target.c_str());
				}
				else
				{
					U_LOG_W("audio: could not override the default audio input to \"%s\"", source_target.c_str());
					source_done = true;
				}
			}
		}

		if (sink_done and source_done)
			break;

		if (stop.stop_requested())
			return;
		stop_sleep(stop, 400);
	}

	// A configured device that never appeared leaves the override off and the
	// policy selection stands, so this is worth one warning, not a retry loop.
	if (not stop.stop_requested())
	{
		if (sink_mode != audio_mode_disabled and sink_mode != audio_mode_headset and not sink_done)
			U_LOG_W("audio: the configured default audio output \"%s\" was not found", sink_target.c_str());
		if (source_mode != audio_mode_disabled and source_mode != audio_mode_headset and not source_done)
			U_LOG_W("audio: the configured default audio input \"%s\" was not found", source_target.c_str());
	}
}

// Undoes the override: clears the configured default on any overridden side
// that had none before (the policy then re-selects a device), and restores
// the previous node name on sides that had a manual default. Runs from the
// destructor, before the nodes are destroyed, so WirePlumber never sees the
// default node vanish mid-restore.
void restore_default_overrides(const std::shared_ptr<default_override_state> & state)
{
	if (not state)
		return;

	std::string previous_sink_name;
	std::string previous_source_name;
	bool sink_overridden = false;
	bool source_overridden = false;
	{
		std::scoped_lock lock(state->mutex);
		previous_sink_name = state->previous_sink_name;
		previous_source_name = state->previous_source_name;
		sink_overridden = state->sink_overridden;
		source_overridden = state->source_overridden;
	}

	if (not(sink_overridden or source_overridden))
		return;

	pw_default_metadata client;
	if (not client.connect())
	{
		U_LOG_W("audio: PipeWire metadata unavailable, could not restore the default audio devices");
		return;
	}

	if (sink_overridden)
	{
		if (not previous_sink_name.empty())
		{
			std::optional<uint32_t> fallback_id;
			if (const auto it = client.sinks.find(previous_sink_name); it != client.sinks.end())
				fallback_id = it->second;
			if (client.set_configured_default(metadata_key_configured_sink, previous_sink_name, fallback_id))
				U_LOG_I("audio: restored the default audio sink to \"%s\"", previous_sink_name.c_str());
			else
				U_LOG_W("audio: could not restore the default audio sink to \"%s\"", previous_sink_name.c_str());
		}
		else if (client.clear_configured_default(metadata_key_configured_sink))
		{
			U_LOG_I("audio: cleared the default audio sink override, the policy re-selects a device");
		}
		else
		{
			U_LOG_W("audio: could not clear the default audio sink override");
		}
	}

	if (source_overridden)
	{
		if (not previous_source_name.empty())
		{
			std::optional<uint32_t> fallback_id;
			if (const auto it = client.sources.find(previous_source_name); it != client.sources.end())
				fallback_id = it->second;
			if (client.set_configured_default(metadata_key_configured_source, previous_source_name, fallback_id))
				U_LOG_I("audio: restored the default audio source to \"%s\"", previous_source_name.c_str());
			else
				U_LOG_W("audio: could not restore the default audio source to \"%s\"", previous_source_name.c_str());
		}
		else if (client.clear_configured_default(metadata_key_configured_source))
		{
			U_LOG_I("audio: cleared the default audio source override, the policy re-selects a device");
		}
		else
		{
			U_LOG_W("audio: could not clear the default audio source override");
		}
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
	// configured defaults and overrides them once our nodes are registered;
	// the destructor restores them. See the metadata helpers above.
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
			// selected explicitly through the metadata override instead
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
			// path: PipeWire registers our nodes asynchronously, so this waits
			// briefly and retries instead of blocking session creation.
			if (sink_mode != audio_mode_disabled or source_mode != audio_mode_disabled)
			{
				const std::string active_sink_name = desc.speaker ? sink_name : std::string();
				const std::string active_source_name = desc.microphone ? source_name : std::string();
				override_state = std::make_shared<default_override_state>();
				override_thread = std::jthread(
				        [active_sink_name, active_source_name, sink_name, source_name, sink_mode, source_mode, state = override_state](std::stop_token stop) {
					        apply_default_override(active_sink_name, active_source_name, sink_name, source_name, sink_mode, source_mode, state, stop);
				        });
			}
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
