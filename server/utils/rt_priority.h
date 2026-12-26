/*
 * WiVRn VR streaming
 * Real-time CPU thread scheduling helper (SCHED_FIFO, Flatpak Realtime portal, or rtkit fallback)
 */

#pragma once

#include "util/u_logging.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <dbus/dbus.h>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace wivrn
{

inline bool set_thread_realtime_priority(const char * thread_name, bool allow_rt = true)
{
	// A/B measurement knob: WIVRN_RT=0 disables all RT/nice scheduling (logged once at startup)
	static const bool rt_disabled = []() {
		const char * env = std::getenv("WIVRN_RT");
		if (env and std::atoi(env) == 0)
		{
			U_LOG_I("rt_priority: WIVRN_RT=0, real-time scheduling disabled (A/B mode)");
			return true;
		}
		return false;
	}();
	if (rt_disabled)
		return false;

	const uint64_t pid = static_cast<uint64_t>(getpid());
	const uint64_t tid = static_cast<uint64_t>(syscall(SYS_gettid));

	auto try_direct_nice = [&]() -> bool {
		int target_nice = -15;
		struct rlimit rl{};
		if (getrlimit(RLIMIT_NICE, &rl) == 0 and rl.rlim_cur > 20 and rl.rlim_cur < 40)
		{
			const int allowed_min = 20 - static_cast<int>(rl.rlim_cur);
			target_nice = std::max(target_nice, allowed_min);
		}
		if (setpriority(PRIO_PROCESS, 0, target_nice) == 0)
		{
			U_LOG_I("rt_priority: '%s' (tid %lu) -> direct nice %d", thread_name, (unsigned long)tid, target_nice);
			return true;
		}
		return false;
	};

	// 1. Try direct SCHED_FIFO first (succeeds when cap_sys_nice or RLIMIT_RTPRIO is granted),
	// or direct setpriority() when only nice elevation is requested (succeeds when RLIMIT_NICE is granted).
	if (allow_rt)
	{
		struct sched_param sp{};
		sp.sched_priority = 20;
		if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0)
		{
			U_LOG_I("rt_priority: '%s' (tid %lu) -> SCHED_FIFO prio %d", thread_name, (unsigned long)tid, sp.sched_priority);
			return true;
		}
	}
	else if (try_direct_nice())
	{
		return true;
	}

	// 2. Inside Flatpak, PID/TIDs live in a container namespace so direct rtkit fails with ENOENT;
	// use the session-bus XDG Realtime portal (which translates sandbox PIDs/TIDs to host TIDs).
	// On native hosts, talk to rtkit-daemon directly on the system bus.
	const bool in_flatpak = (access("/.flatpak-info", F_OK) == 0);
	const DBusBusType bus_type = in_flatpak ? DBUS_BUS_SESSION : DBUS_BUS_SYSTEM;
	const char * bus_name = in_flatpak ? "org.freedesktop.portal.Desktop" : "org.freedesktop.RealtimeKit1";
	const char * obj_path = in_flatpak ? "/org/freedesktop/portal/desktop" : "/org/freedesktop/RealtimeKit1";
	const char * iface_name = in_flatpak ? "org.freedesktop.portal.Realtime" : "org.freedesktop.RealtimeKit1";
	const char * backend_label = in_flatpak ? "portal-rt" : "rtkit";

	static std::mutex rtkit_mutex;
	std::lock_guard lock(rtkit_mutex);

	DBusError err;
	dbus_error_init(&err);
	DBusConnection * bus = dbus_bus_get_private(bus_type, &err);
	if (not bus)
	{
		U_LOG_W("rt_priority: '%s' %s D-Bus unavailable: %s", thread_name, backend_label, err.message ? err.message : "unknown");
		dbus_error_free(&err);
		return false;
	}
	dbus_connection_set_exit_on_disconnect(bus, FALSE);

	auto cleanup_bus = [&]() {
		dbus_connection_close(bus);
		dbus_connection_unref(bus);
	};

	auto get_prop = [&](const char * prop_name, int64_t fallback) -> int64_t {
		DBusMessage * msg = dbus_message_new_method_call(
		        bus_name,
		        obj_path,
		        "org.freedesktop.DBus.Properties",
		        "Get");
		if (not msg)
			return fallback;
		dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface_name, DBUS_TYPE_STRING, &prop_name, DBUS_TYPE_INVALID);
		DBusError perr;
		dbus_error_init(&perr);
		DBusMessage * reply = dbus_connection_send_with_reply_and_block(bus, msg, 1000, &perr);
		dbus_message_unref(msg);
		if (not reply)
		{
			dbus_error_free(&perr);
			return fallback;
		}
		int64_t val = fallback;
		DBusMessageIter iter;
		if (dbus_message_iter_init(reply, &iter) and dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT)
		{
			DBusMessageIter sub;
			dbus_message_iter_recurse(&iter, &sub);
			int type = dbus_message_iter_get_arg_type(&sub);
			if (type == DBUS_TYPE_INT32)
			{
				dbus_int32_t v = 0;
				dbus_message_iter_get_basic(&sub, &v);
				val = v;
			}
			else if (type == DBUS_TYPE_INT64)
			{
				dbus_int64_t v = 0;
				dbus_message_iter_get_basic(&sub, &v);
				val = v;
			}
			else if (type == DBUS_TYPE_UINT32)
			{
				dbus_uint32_t v = 0;
				dbus_message_iter_get_basic(&sub, &v);
				val = v;
			}
		}
		dbus_message_unref(reply);
		return val;
	};

	bool ok = false;
	if (allow_rt)
	{
		const int64_t max_rt_prio = std::clamp<int64_t>(get_prop("MaxRealtimePriority", 20), 1, 20);
		const int64_t max_rttime = std::max<int64_t>(get_prop("RTTimeUSecMax", 200000), 10000);

		struct rlimit rl{};
		if (getrlimit(RLIMIT_RTTIME, &rl) == 0)
		{
			const rlim_t target = static_cast<rlim_t>(max_rttime);
			if (rl.rlim_max == RLIM_INFINITY or rl.rlim_max > target or rl.rlim_cur > target)
			{
				struct rlimit nrl{
				        .rlim_cur = std::min(rl.rlim_cur, target),
				        .rlim_max = std::min(rl.rlim_max, target),
				};
				if (nrl.rlim_cur == 0)
					nrl.rlim_cur = target;
				if (nrl.rlim_max == 0)
					nrl.rlim_max = target;
				setrlimit(RLIMIT_RTTIME, &nrl);
			}
		}

		const char * method = in_flatpak ? "MakeThreadRealtimeWithPID" : "MakeThreadRealtime";
		DBusMessage * msg = dbus_message_new_method_call(bus_name, obj_path, iface_name, method);
		if (msg)
		{
			dbus_uint64_t dpid = pid;
			dbus_uint64_t dtid = tid;
			dbus_uint32_t dprio = static_cast<dbus_uint32_t>(max_rt_prio);
			if (in_flatpak)
				dbus_message_append_args(msg, DBUS_TYPE_UINT64, &dpid, DBUS_TYPE_UINT64, &dtid, DBUS_TYPE_UINT32, &dprio, DBUS_TYPE_INVALID);
			else
				dbus_message_append_args(msg, DBUS_TYPE_UINT64, &dtid, DBUS_TYPE_UINT32, &dprio, DBUS_TYPE_INVALID);
			DBusError cerr;
			dbus_error_init(&cerr);
			DBusMessage * reply = dbus_connection_send_with_reply_and_block(bus, msg, 1000, &cerr);
			dbus_message_unref(msg);
			if (reply)
			{
				dbus_message_unref(reply);
				U_LOG_I("rt_priority: '%s' (tid %lu) -> %s SCHED_RR prio %u", thread_name, (unsigned long)tid, backend_label, dprio);
				ok = true;
			}
			else
			{
				U_LOG_W("rt_priority: '%s' %s failed: %s", thread_name, method, cerr.message ? cerr.message : "unknown");
				dbus_error_free(&cerr);
			}
		}
	}

	if (not ok)
	{
		const dbus_int32_t min_nice = static_cast<dbus_int32_t>(std::clamp<int64_t>(get_prop("MinNiceLevel", -15), -20, 0));
		const char * method = in_flatpak ? "MakeThreadHighPriorityWithPID" : "MakeThreadHighPriority";
		DBusMessage * msg = dbus_message_new_method_call(bus_name, obj_path, iface_name, method);
		if (msg)
		{
			dbus_uint64_t dpid = pid;
			dbus_uint64_t dtid = tid;
			if (in_flatpak)
				dbus_message_append_args(msg, DBUS_TYPE_UINT64, &dpid, DBUS_TYPE_UINT64, &dtid, DBUS_TYPE_INT32, &min_nice, DBUS_TYPE_INVALID);
			else
				dbus_message_append_args(msg, DBUS_TYPE_UINT64, &dtid, DBUS_TYPE_INT32, &min_nice, DBUS_TYPE_INVALID);
			DBusError cerr;
			dbus_error_init(&cerr);
			DBusMessage * reply = dbus_connection_send_with_reply_and_block(bus, msg, 1000, &cerr);
			dbus_message_unref(msg);
			if (reply)
			{
				dbus_message_unref(reply);
				U_LOG_I("rt_priority: '%s' (tid %lu) -> %s nice %d", thread_name, (unsigned long)tid, backend_label, min_nice);
				ok = true;
			}
			else
			{
				U_LOG_W("rt_priority: '%s' %s failed: %s", thread_name, method, cerr.message ? cerr.message : "unknown");
				dbus_error_free(&cerr);
			}
		}
	}

	cleanup_bus();
	if (not ok)
		ok = try_direct_nice();
	return ok;
}

} // namespace wivrn
