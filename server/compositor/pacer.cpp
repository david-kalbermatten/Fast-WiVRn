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
#include <limits>
#include <string_view>

#include "os/os_time.h"
#include "util/u_debug.h"
#include "util/u_logging.h"
#include "utils/rt_priority.h"

DEBUG_GET_ONCE_FLOAT_OPTION(client_margin_ms, "WIVRN_CLIENT_MARGIN_MS", 1.2f)
DEBUG_GET_ONCE_FLOAT_OPTION(pacer_percentile, "WIVRN_PACER_PERCENTILE", 99.5f)
DEBUG_GET_ONCE_FLOAT_OPTION(buf_cooldown_s, "WIVRN_BUF_COOLDOWN_S", 75.0f)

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

static size_t get_pacer_window(uint64_t frame_duration_ns)
{
	if (const char * env = std::getenv("WIVRN_PACER_WINDOW"))
	{
		long v = std::strtol(env, nullptr, 10);
		if (v >= 30 && v <= 5000)
			return size_t(v);
	}
	// ~2 second sliding window across all refresh rates (240 @ 120 Hz, 180 @ 90 Hz, 144 @ 72 Hz)
	if (frame_duration_ns == 0)
		return 240;
	const size_t n = size_t(std::llround(double(2 * U_TIME_1S_IN_NS) / double(frame_duration_ns)));
	return std::clamp<size_t>(n, 90, 360);
}

static float get_pacer_max_ms(uint64_t frame_duration_ns)
{
	// An explicit WIVRN_PACER_MAX_MS override always wins; an empty or
	// garbage value falls through to the refresh-rate-relative default.
	if (const char * env = std::getenv("WIVRN_PACER_MAX_MS"))
	{
		char * end = nullptr;
		const float v = std::strtof(env, &end);
		if (end != env)
			return std::clamp(v, 4.0f, 50.0f);
	}
	if (frame_duration_ns == 0)
		return 25.0f; // legacy fixed ceiling until the refresh rate is known
	// Refresh-rate-relative ceiling: ~3.5 frame periods (~29 ms @ 120 Hz,
	// ~39 ms @ 90 Hz, ~49 ms @ 72 Hz) so low-refresh headsets are not crushed
	// by a fixed 25 ms guard while high-refresh setups keep identical
	// runaway-stall protection.
	const float frame_ms = float(frame_duration_ns) / 1'000'000.0f;
	return std::clamp(3.5f * frame_ms, 4.0f, 50.0f);
}

// The auto-mode regime state machine below evaluates once per
// regime_eval_frames blitted frames (see the hmd_frames % regime_eval_frames
// gate in on_feedback), so wall-time quantities must be converted with this
// tick period, not with the 120-frame feedback log window.
constexpr uint32_t regime_eval_frames = 30;

// Severe-storm thresholds that allow BUF re-engagement while the post-exit
// cooldown is armed (auto mode only). Evidence from the 72-min tester log
// (90 Hz, 2878 x 120-frame windows): steady-state UL noise is median 4 /
// p90 9 early steals or drops per 120-frame window (~2.3 per 30-frame tick),
// while genuine jitter storms (drop_max 40-65 ms) show 32-38 drops per
// window (~8 per tick if spread evenly, far more in bursts). 8 per tick sits
// between the noise floor and real link collapses, so routine cap0
// saturation cannot bypass the cooldown but a collapsing link is absorbed.
constexpr uint32_t severe_early_steals = 8;
constexpr uint32_t severe_cap_drops = 8;

static uint32_t buf_cooldown_ticks_for(float seconds, int64_t frame_duration_ns)
{
	if (seconds <= 0.0f or frame_duration_ns <= 0)
		return 0; // cooldown disabled (also guards the unknown-refresh-rate state)
	const int64_t tick_ns = int64_t(regime_eval_frames) * frame_duration_ns;
	const int64_t ticks = int64_t(std::llround(double(seconds) * double(U_TIME_1S_IN_NS) / double(tick_ns)));
	return std::clamp(ticks, int64_t(1), int64_t(std::numeric_limits<uint32_t>::max()));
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
        max_safe_ms(get_pacer_max_ms(frame_duration)),
        buf_cooldown_s(std::clamp(debug_get_float_option_buf_cooldown_s(), 0.0f, 600.0f)),
        wake_margin_ns(1'500'000),
        frame_times(get_pacer_window(frame_duration)),
        frame_times_compute(frame_times),
        worker([this](std::stop_token t) {
	        set_thread_realtime_priority("pacer_worker", /*allow_rt=*/false);
	        std::vector<XrDuration> samples;
	        while (not t.stop_requested())
	        {
		        samples.clear();
		        {
			        std::unique_lock lock(compute_mutex);
			        compute_cv.wait(lock, [&] { return percentile_dirty || t.stop_requested(); });
			        if (t.stop_requested())
				        break;
			        percentile_dirty = false;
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
		        const int64_t margin_ns = int64_t(client_margin_ms.val * U_TIME_1MS_IN_NS);
		        int64_t cap0_ns = max_safe_ns;
		        int64_t cap1_ns = max_safe_ns;
		        int64_t p95 = p_high;
		        int64_t jitter_ns = 0;
		        if (samples.size() >= 30 and idx > 0)
		        {
			        // Refresh-rate- and network-adaptive ceiling:
			        // Regime 0 (ultra-low latency): keep safe below P05 + 1*T_frame - 1.5 ms so fast
			        // frames never finish before the previous headset VSync and steal it early.
			        // Regime 1 (jitter-buffered): client holds early frames on VSync, allowing safe
			        // up to P05 + 2*T_frame - 1.5 ms to absorb high Wi-Fi jitter smoothly.
			        // Use P95 (not 2-frame outlier P99.5) for sustained jitter measurement so normal
			        // MediaCodec decode outliers on clean links do not false-trigger Regime 1.
			        size_t idx_95 = std::min(idx, (samples.size() * 95) / 100);
			        if (idx_95 < idx)
			        {
				        std::nth_element(samples.begin(), samples.begin() + idx_95, it);
				        p95 = samples[idx_95];
			        }
			        size_t idx_low = idx_95 > 0 ? std::min(idx_95 - 1, (samples.size() * 5) / 100) : 0;
			        if (idx_95 > 0)
				        std::nth_element(samples.begin(), samples.begin() + idx_low, samples.begin() + idx_95);
			        int64_t p_low = samples[idx_low];
			        jitter_ns = std::max<int64_t>(0, p95 - p_low);
			        constexpr int64_t early_guard_ns = 1'500'000;
			        cap0_ns = std::clamp(p_low + frame_duration_ns - early_guard_ns, min_safe_ns, max_safe_ns);
			        cap1_ns = std::clamp(p_low + 2 * frame_duration_ns - early_guard_ns, min_safe_ns, max_safe_ns);
		        }
		        base_early_steal_cap_ns = cap0_ns;
		        last_jitter_ns = jitter_ns;

		        const uint32_t recent_late = tick_late_drops;
		        const uint32_t recent_cap_drops = tick_cap_pin_drops;
		        const uint32_t recent_early = tick_early_steals;
		        tick_late_drops = 0;
		        tick_cap_pin_drops = 0;
		        tick_early_steals = 0;

		        bool buffered = jitter_buffered.load(std::memory_order_relaxed);
		        if (mode == pacing_mode::low_latency)
		        {
			        buffered = false;
			        bad_ticks = 0;
			        clean_ticks = 0;
			        buf_cooldown_ticks = 0;
		        }
		        else if (mode == pacing_mode::smooth)
		        {
			        buffered = true;
			        bad_ticks = 0;
			        clean_ticks = 0;
			        buf_cooldown_ticks = 0;
		        }
		        else if (samples.size() >= 30)
		        {
			        // Automatic 2-regime switching with strict hysteresis:
			        // - Clean links (USB-Ethernet / clean 6E Wi-Fi) stay in Regime 0 100% of the time.
			        // - Enter Regime 1 only on sustained (~1.5 s) cap-pinned drops where P95 exceeds
			        //   single-frame slack (ignoring scene-load hiccups and 1-2 frame MediaCodec spikes).
			        // - Exit Regime 1 once P95+margin fits cleanly inside cap0 with 0 late drops (~6 s).
			        const int64_t enter_jitter_ns = std::max<int64_t>(0, frame_duration_ns - 1'500'000);
			        const int64_t exit_jitter_ns = std::max<int64_t>(0, frame_duration_ns - 2'000'000);
			        if (not buffered)
			        {
				        // Regime 1 entry on sustained visible UL failure: cap-pinned late
				        // drops with the ceiling binding, or a run of early steals (frames
				        // blitted ahead of VSync make the headset repeat them), which the
				        // late-drop counters alone cannot see.
				        const bool tick_bad = (recent_cap_drops >= 2 and
				                               (p95 + margin_ns > cap0_ns or jitter_ns > enter_jitter_ns)) or
				                              recent_early >= 3;
				        if (buf_cooldown_ticks > 0)
				        {
					        // Post-exit hysteresis: block automatic re-engagement while armed.
					        // cap0 saturation is structural (target = P99.5 + margin routinely
					        // exceeds cap0 = P05 + T - 1.5 ms), so without the cooldown the pacer
					        // flips back into BUF seconds after a clean exit and pays the +8 ms
					        // jitter-buffer latency repeatedly. Only a genuine storm (thresholds
					        // above) engages early; the cooldown always expires, so engagement is
					        // never blocked indefinitely.
					        --buf_cooldown_ticks;
					        if (recent_early >= severe_early_steals or recent_cap_drops >= severe_cap_drops)
					        {
						        buffered = true;
						        bad_ticks = 0;
						        clean_ticks = 0;
						        buf_cooldown_ticks = 0;
						        U_LOG_I("pacer: severe storm during BUF cooldown (early=%u, cap_drops=%u, p95_jit=%.2fms, p95=%.2fms, cap0=%.2fms), engaging 1-frame jitter buffer",
						                recent_early,
						                recent_cap_drops,
						                jitter_ns * 1e-6,
						                p95 * 1e-6,
						                cap0_ns * 1e-6);
					        }
				        }
				        else if (tick_bad)
				        {
					        if (++bad_ticks >= 6)
					        {
						        buffered = true;
						        bad_ticks = 0;
						        clean_ticks = 0;
						        U_LOG_I("pacer: sustained jitter detected (p95_jit=%.2fms, p95=%.2fms, cap0=%.2fms), engaging 1-frame jitter buffer",
						                jitter_ns * 1e-6,
						                p95 * 1e-6,
						                cap0_ns * 1e-6);
					        }
				        }
				        else if (bad_ticks > 0)
				        {
					        --bad_ticks;
				        }
			        }
			        else
			        {
				        const bool fits_ul = (p95 + margin_ns <= cap0_ns) and
				                             (jitter_ns < exit_jitter_ns) and
				                             (recent_late == 0);
				        if (fits_ul)
				        {
					        if (++clean_ticks >= 24)
					        {
						        buffered = false;
						        bad_ticks = 0;
						        clean_ticks = 0;
						        // Arm re-engagement hysteresis; see buf_cooldown_ticks_for().
						        buf_cooldown_ticks = buf_cooldown_ticks_for(buf_cooldown_s, frame_duration_ns);
						        U_LOG_I("pacer: link clean (p95_jit=%.2fms, p95=%.2fms, cap0=%.2fms), returning to ultra-low-latency mode",
						                jitter_ns * 1e-6,
						                p95 * 1e-6,
						                cap0_ns * 1e-6);
					        }
				        }
				        else if (recent_late > 0)
				        {
					        clean_ticks = 0;
				        }
				        else if (clean_ticks > 0)
				        {
					        clean_ticks = clean_ticks >= 2 ? clean_ticks - 2 : 0;
				        }
			        }
		        }
		        jitter_buffered.store(buffered, std::memory_order_relaxed);

		        const int64_t cap_ns = buffered ? cap1_ns : cap0_ns;
		        early_steal_cap_ns = cap_ns;

		        int64_t computed = p_high + margin_ns;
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
	{
		std::lock_guard lock(compute_mutex);
		worker.request_stop();
		compute_cv.notify_all();
	}
}

uint64_t pacer::get_frame_duration() const
{
	std::lock_guard lock(mutex);
	return frame_duration_ns;
}

void pacer::set_frame_duration(uint64_t frame_duration_ns)
{
	if (frame_duration_ns == 0 or frame_duration_ns > uint64_t(std::numeric_limits<int64_t>::max()))
		return;
	std::lock_guard lock(mutex);
	this->frame_duration_ns = frame_duration_ns;
	const size_t new_window = get_pacer_window(frame_duration_ns);
	if (new_window != frame_times.size())
		frame_times.assign(new_window, frame_time{});
	max_safe_ms = get_pacer_max_ms(frame_duration_ns);
}

void pacer::set_pacing_mode(pacing_mode m)
{
	std::lock_guard lock(mutex);
	if (mode == m)
		return;
	mode = m;
	bad_ticks = 0;
	clean_ticks = 0;
	buf_cooldown_ticks = 0;
	if (mode == pacing_mode::low_latency)
		jitter_buffered.store(false, std::memory_order_relaxed);
	else if (mode == pacing_mode::smooth)
		jitter_buffered.store(true, std::memory_order_relaxed);
	U_LOG_I("pacer: pacing mode set to %d", int(mode));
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

	if (frame_duration_ns > 0 and now + mean_wake_up_to_present_ns + effective_safe_ns > predicted_client_render)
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
				++tick_late_drops;
				if (base_early_steal_cap_ns > 0 and safe_present_to_decoded_ns >= base_early_steal_cap_ns - 500'000)
					++tick_cap_pin_drops;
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
		{
			++hmd_early;
			++tick_early_steals;
		}

		if (++hmd_frames >= 120)
		{
			U_LOG_I("pacer: [%s jit=%.2fms] safe=%.2fms (cap=%.2fms) enc=%.2fms net=%.2fms vdec=%.2fms dec=%.2fms blit=%.2fms disp=%.2fms r2d=%.2fms hrep=%u hdrop=%u hearly=%u drop_max=%.2fms",
			        jitter_buffered.load(std::memory_order_relaxed) ? "BUF" : "UL",
			        last_jitter_ns * 1e-6,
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
		if (hmd_frames % regime_eval_frames == 0)
		{
			std::unique_lock compute_lock(compute_mutex);
			frame_times_compute = frame_times;
			percentile_dirty = true;
			compute_cv.notify_all();
		}
		if (frame_duration_ns > 0)
		{
			// adjust phase smoothly to avoid frame-boundary jitter
			auto d = (frame_duration_ns / 2 + offset.from_headset(feedback.blitted) - last_ns) % frame_duration_ns;
			if (d < 0)
				d += frame_duration_ns;
			d -= frame_duration_ns / 2;
			last_ns += d / 32;
		}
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
		case COMP_TARGET_TIMING_POINT_SUBMIT_END: {
			std::lock_guard lock(mutex);
			if (when_ns > last_wake_up_ns and when_ns < last_wake_up_ns + 100'000'000)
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
	tick_late_drops = 0;
	tick_cap_pin_drops = 0;
	tick_early_steals = 0;
	bad_ticks = 0;
	clean_ticks = 0;
	buf_cooldown_ticks = 0;
	if (mode == pacing_mode::automatic)
		jitter_buffered.store(false, std::memory_order_relaxed);
}
} // namespace wivrn
