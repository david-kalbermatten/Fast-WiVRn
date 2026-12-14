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

#include "pacer.h"

#include "driver/clock_offset.h"
#include "driver/configuration.h"

#include "util/u_var.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>

#include "os/os_time.h"
#include "util/u_debug.h"
#include "util/u_logging.h"
#include "utils/rt_priority.h"

DEBUG_GET_ONCE_FLOAT_OPTION(client_margin_ms, "WIVRN_CLIENT_MARGIN_MS", 1.2f)
DEBUG_GET_ONCE_FLOAT_OPTION(pacer_percentile, "WIVRN_PACER_PERCENTILE", 99.5f)
DEBUG_GET_ONCE_FLOAT_OPTION(pacer_max_ms, "WIVRN_PACER_MAX_MS", 25.0f)

namespace wivrn
{

static const int64_t slop_ns = 500'000;

static bool get_pacer_bypass()
{
	if (const char * env = std::getenv("WIVRN_PACER_BYPASS"))
		return std::string_view(env) != "0" && std::string_view(env) != "false";
	return configuration().pacer_bypass;
}

static float get_pacer_fixed_ms()
{
	if (const char * env = std::getenv("WIVRN_PACER_FIXED_MS"))
		return std::strtof(env, nullptr);
	return configuration().pacer_fixed_ms;
}

static size_t get_pacer_window()
{
	if (const char * env = std::getenv("WIVRN_PACER_WINDOW"))
	{
		long v = std::strtol(env, nullptr, 10);
		if (v >= 30 && v <= 5000)
			return size_t(v);
	}
	return 240; // ~2 second sliding window at 120 Hz for jitter-free closed-loop adaptation
}

pacer::pacer(uint64_t frame_duration) :
        frame_duration_ns(frame_duration),
        client_margin_ms{
                .val = debug_get_float_option_client_margin_ms(),
                .step = 0.1,
                .min = 0,
                .max = 20,
        },
        bypass_pacer(get_pacer_bypass()),
        fixed_pipeline_ms{
                .val = get_pacer_fixed_ms(),
                .step = 0.5,
                .min = 2.0,
                .max = 30.0,
        },
        percentile(std::clamp(debug_get_float_option_pacer_percentile(), 50.0f, 99.5f)),
        max_safe_ms(std::clamp(debug_get_float_option_pacer_max_ms(), 4.0f, 50.0f)),
        wake_margin_ns(1'500'000),
        frame_times(get_pacer_window()),
        frame_times_compute(frame_times),
        worker([this](std::stop_token t) {
	        set_thread_realtime_priority("pacer_worker", /*allow_rt=*/false);
	        std::vector<XrDuration> samples;
	        while (not t.stop_requested())
	        {
		        samples.clear();
		        {
			        std::unique_lock lock(compute_mutex);
			        compute_cv.wait(lock);
			        for (const auto & time: frame_times_compute)
			        {
				        if (time.decoded > time.present)
					        samples.push_back(time.decoded - time.present);
			        }
		        }
		        std::unique_lock lock(mutex);
		        if (bypass_pacer)
		        {
			        safe_present_to_decoded_ns = int64_t(fixed_pipeline_ms.val * U_TIME_1MS_IN_NS);
			        continue;
		        }
		        if (samples.empty())
			        continue;
		        size_t idx = std::min(samples.size() - 1, size_t((samples.size() * percentile) / 100.0f));
		        auto it = samples.begin() + idx;
		        std::ranges::nth_element(samples, it);
		        int64_t p_high = *it;

		        const int64_t min_safe_ns = std::min<int64_t>(int64_t(8.5 * U_TIME_1MS_IN_NS), frame_duration_ns);
		        const int64_t max_safe_ns = int64_t(max_safe_ms * U_TIME_1MS_IN_NS);
		        int64_t cap_ns = max_safe_ns;
		        if (samples.size() >= 30 and idx > 0)
		        {
			        // Refresh-rate- and network-adaptive ceiling: keep safe below
			        // (P05 decode latency + 1 frame period - 1.5 ms guard) so fast frames
			        // never finish before the previous headset VSync and get stolen early
			        // by low_latency_display (which drops the prior frame and repeats this one).
			        size_t idx_low = std::min(idx - 1, (samples.size() * 5) / 100);
			        std::nth_element(samples.begin(), samples.begin() + idx_low, it);
			        int64_t p_low = samples[idx_low];
			        constexpr int64_t early_guard_ns = 1'500'000;
			        cap_ns = std::clamp(p_low + frame_duration_ns - early_guard_ns, min_safe_ns, max_safe_ns);
		        }
		        early_steal_cap_ns = cap_ns;

		        int64_t computed = p_high + int64_t(client_margin_ms.val * U_TIME_1MS_IN_NS);
		        int64_t target = std::clamp(computed, min_safe_ns, cap_ns);
		        // Asymmetric smoothing: rise fast on decode spikes to prevent VSync misses,
		        // decay slowly so transient spikes don't immediately re-trigger headset repeats.
		        double alpha = (target > safe_present_to_decoded_ns) ? 0.50 : 0.04;
		        safe_present_to_decoded_ns = safe_present_to_decoded_ns > 0
		                                             ? int64_t(std::lerp(double(safe_present_to_decoded_ns), double(target), alpha))
		                                             : target;
		        // Hard-clamp to early_steal_cap so a dropping ceiling doesn't leave safe above cap
		        // during slow EMA decay (which otherwise triggers multi-second early-steal repeat storms).
		        safe_present_to_decoded_ns = std::min(safe_present_to_decoded_ns, cap_ns);
	        }
        })
{
	safe_present_to_decoded_ns = int64_t(fixed_pipeline_ms.val * U_TIME_1MS_IN_NS);
	u_var_add_root(this, "Pacer", false);
	u_var_add_bool(this, &bypass_pacer, "Bypass adaptive pacer");
	u_var_add_draggable_f32(this, &fixed_pipeline_ms, "Fixed pipeline time (ms)");
	u_var_add_draggable_f32(this, &client_margin_ms, "headset margin (ms)");
}

pacer::~pacer()
{
	u_var_remove_root(this);
	worker.request_stop();
	compute_cv.notify_all();
}

uint64_t pacer::get_frame_duration() const
{
	std::lock_guard lock(mutex);
	return frame_duration_ns;
}

void pacer::set_frame_duration(uint64_t frame_duration_ns)
{
	std::lock_guard lock(mutex);
	this->frame_duration_ns = frame_duration_ns;
}

void pacer::predict(
        int64_t & frame_id,
        int64_t & out_wake_up_time_ns,
        int64_t & out_desired_present_time_ns,
        int64_t & out_present_slop_ns,
        int64_t & out_predicted_display_time_ns)
{
	std::lock_guard lock(mutex);
	frame_id = this->frame_id++;
	auto now = os_monotonic_get_ns();

	int64_t predicted_client_render = last_ns + frame_duration_ns;

	int64_t effective_safe_ns = bypass_pacer
	                                    ? int64_t(fixed_pipeline_ms.val * U_TIME_1MS_IN_NS)
	                                    : safe_present_to_decoded_ns;

	if (now + mean_wake_up_to_present_ns + effective_safe_ns > predicted_client_render)
		predicted_client_render += frame_duration_ns * ((now + mean_wake_up_to_present_ns + effective_safe_ns - predicted_client_render) / frame_duration_ns);

	out_predicted_display_time_ns = predicted_client_render + mean_render_to_display_ns;
	out_desired_present_time_ns = predicted_client_render - effective_safe_ns;
	out_wake_up_time_ns = out_desired_present_time_ns - mean_wake_up_to_present_ns + wake_margin_ns; // we should be awoken early by the application
	last_wake_up_ns = out_wake_up_time_ns;

	last_ns = predicted_client_render;

	in_flight_frames[frame_id % in_flight_frames.size()] = {
	        .frame_id = frame_id,
	        .present_ns = out_desired_present_time_ns,
	        .predicted_display_time = out_predicted_display_time_ns,
	};

	out_present_slop_ns = slop_ns;
}

void pacer::on_feedback(const wivrn::from_headset::feedback & feedback, const clock_offset & offset)
{
	// Ignore pre-decode feedback sent by shard_accumulator before decoding completes.
	if (not feedback.received_from_decoder)
		return;

	std::lock_guard lock(mutex);
	auto & when = in_flight_frames[feedback.frame_index % in_flight_frames.size()];
	const bool has_when = (when.frame_id == feedback.frame_index);

	// Always record decode completion time (including late frames that were evicted
	// without being blitted) so the adaptive pacer is not blind to tail spikes.
	int64_t decoded_ns = offset.from_headset(feedback.received_from_decoder);
	int64_t dec_latency_ns = 0;
	if (has_when)
	{
		auto & times = frame_times[feedback.frame_index % frame_times.size()];
		if (times.frame_id != feedback.frame_index)
		{
			times.frame_id = feedback.frame_index;
			times.present = when.present_ns;
			times.decoded = 0;
		}
		times.decoded = std::max(times.decoded, decoded_ns);
		if (times.decoded > times.present)
			dec_latency_ns = times.decoded - times.present;
	}

	if (feedback.stream_index == 0)
	{
		if (not feedback.blitted)
		{
			++hmd_dropped;
			if (dec_latency_ns > hmd_drop_max_dec_ns)
				hmd_drop_max_dec_ns = dec_latency_ns;
			// Immediately bump safe margin when a genuinely late decoded frame missed VSync.
			if (not bypass_pacer and dec_latency_ns > safe_present_to_decoded_ns)
			{
				const int64_t min_safe_ns = std::min<int64_t>(int64_t(8.5 * U_TIME_1MS_IN_NS), frame_duration_ns);
				const int64_t max_safe_ns = early_steal_cap_ns > 0
				                                    ? early_steal_cap_ns
				                                    : int64_t(max_safe_ms * U_TIME_1MS_IN_NS);
				int64_t target = std::clamp(
				        dec_latency_ns + int64_t(client_margin_ms.val * U_TIME_1MS_IN_NS),
				        min_safe_ns,
				        max_safe_ns);
				if (target > safe_present_to_decoded_ns)
					safe_present_to_decoded_ns = int64_t(std::lerp(double(safe_present_to_decoded_ns), double(target), 0.50));
			}
			return;
		}
		if (feedback.times_displayed > 1)
		{
			++hmd_repeated;
			return;
		}
	}
	else if (feedback.times_displayed > 1 or not feedback.blitted)
	{
		return;
	}

	if (not has_when)
		return;

	auto & times = frame_times[feedback.frame_index % frame_times.size()];

	if (feedback.stream_index == 0)
	{
		int64_t blit_latency_ns = offset.from_headset(feedback.blitted) - times.present;
		if (blit_latency_ns < safe_present_to_decoded_ns - frame_duration_ns / 2)
			++hmd_early;

		if (++hmd_frames >= 120)
		{
			U_LOG_I("pacer: safe=%.2fms (cap=%.2fms) enc=%.2fms net=%.2fms vdec=%.2fms dec=%.2fms blit=%.2fms disp=%.2fms r2d=%.2fms hrep=%u hdrop=%u hearly=%u drop_max=%.2fms",
			        safe_present_to_decoded_ns * 1e-6,
			        early_steal_cap_ns * 1e-6,
			        (feedback.encode_end - feedback.encode_begin) * 1e-6,
			        // both stamps are in the headset clock domain: timing_info is converted
			        // server-side (video_encoder.cpp clock.to_headset), received_last_packet is
			        // client-stamped. The difference cancels the clock-offset estimate.
			        (feedback.received_last_packet - feedback.send_begin) * 1e-6,
			        (feedback.received_from_decoder - feedback.sent_to_decoder) * 1e-6,
			        (times.decoded - times.present) * 1e-6,
			        blit_latency_ns * 1e-6,
			        feedback.displayed ? (offset.from_headset(feedback.displayed) - times.present) * 1e-6 : 0.0,
			        mean_render_to_display_ns * 1e-6,
			        hmd_repeated,
			        hmd_dropped,
			        hmd_early,
			        hmd_drop_max_dec_ns * 1e-6);
			hmd_frames = 0;
			hmd_repeated = 0;
			hmd_dropped = 0;
			hmd_early = 0;
			hmd_drop_max_dec_ns = 0;
		}
		if (hmd_frames % 30 == 0)
		{
			std::unique_lock compute_lock(compute_mutex);
			frame_times_compute = frame_times;
			compute_cv.notify_all();
		}
		// adjust phase smoothly to avoid frame-boundary jitter
		auto d = (frame_duration_ns / 2 + offset.from_headset(feedback.blitted) - last_ns) % frame_duration_ns;
		if (d < 0)
			d += frame_duration_ns;
		d -= frame_duration_ns / 2;
		last_ns += d / 32;
	}

	if (feedback.displayed and feedback.displayed > feedback.blitted and feedback.displayed < feedback.blitted + 100'000'000)
		mean_render_to_display_ns = std::lerp(mean_render_to_display_ns, feedback.displayed - feedback.blitted, 0.1);
}
void pacer::mark_timing_point(
        comp_target_timing_point point,
        int64_t frame_id,
        int64_t when_ns)
{
	switch (point)
	{
		//! Woke up after sleeping in wait frame.
		case COMP_TARGET_TIMING_POINT_WAKE_UP:
			return;

		//! Began CPU side work for GPU.
		case COMP_TARGET_TIMING_POINT_BEGIN:
			return;

		//! Just before submitting work to the GPU.
		case COMP_TARGET_TIMING_POINT_SUBMIT_BEGIN:
			return;

		//! Just after submitting work to the GPU.
		case COMP_TARGET_TIMING_POINT_SUBMIT_END:
			if (when_ns > last_wake_up_ns and when_ns < last_wake_up_ns + 100'000'000)
			{
				std::lock_guard lock(mutex);
				mean_wake_up_to_present_ns = std::lerp(mean_wake_up_to_present_ns, when_ns - last_wake_up_ns, 0.1);
			}
	}
}

pacer::frame_info pacer::present_to_info(int64_t present)
{
	std::lock_guard lock(mutex);
	for (const auto & info: in_flight_frames)
	{
		if (info.present_ns == present)
			return info;
	}
	assert(false);
	return {};
}

void pacer::reset()
{
	std::lock_guard lock(mutex);
	std::ranges::fill(frame_times, frame_time{});
}
} // namespace wivrn
