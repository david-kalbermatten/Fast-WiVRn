# NVIDIA Vulkan Fence/Semaphore Stalls & Real-Time Scheduling

**Status:** Fully implemented (2026-12-14)  
**Commits:** [`2abcbb0`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/2abcbb0ac12f7a3e690ddc4fa6fc9517a2c87423), [`0566d97`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0566d9726b260db128d2221380f244b2c407c597), [`693d75a`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/693d75a19dd154bfb57dd7c35296763f85114a85)

## NVIDIA Vulkan Wait Stalls ([`2abcbb0`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/2abcbb0ac12f7a3e690ddc4fa6fc9517a2c87423))

### Problem
On NVIDIA Linux drivers, Monado's blocking `vkWaitForFences` / `vkWaitSemaphores` calls periodically stalled for ~10 ms after GPU work had already completed, causing missed 120 Hz frame deadlines (`8.33 ms` period) and erratic `app_pacer` timing.

### Implementation
Added a Monado patch (`patches/monado/0014-...`) that uses a short-interval polling wait loop for Vulkan fences and timeline semaphores on NVIDIA GPUs instead of relying on kernel blocking wakeups.

### Result
Eliminated periodic 10 ms compositor/waiter wakeup stalls and stabilized frame-to-frame GPU completion timestamps (`g2l ≈ 0.01 ms`).

---

## Real-Time CPU & GPU Scheduling ([`0566d97`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0566d9726b260db128d2221380f244b2c407c597), [`693d75a`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/693d75a19dd154bfb57dd7c35296763f85114a85))

### Problem
WiVRn is a real-time streaming pipeline, but desktop background workloads (e.g., OBS, desktop compositors, launchers) could preempt compositor, encoder, and network threads and introduce frame-time spikes.

Inside Flatpak, direct `rtkit` D-Bus calls (`org.freedesktop.RealtimeKit1`) failed with `ENOENT` because container PIDs do not match host-namespace PIDs.

### Implementation
- **`server/utils/rt_priority.h`:** Requests `SCHED_RR` priority 20 for latency-critical threads (`compositor`, `encoder_work`, `video_sender`, `session_net`, `app_gpu_waiter`) and `nice -15` for `pacer_worker`.
- **Flatpak Realtime Portal ([`693d75a`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/693d75a19dd154bfb57dd7c35296763f85114a85)):** Detects `/.flatpak-info` and routes real-time requests through the session bus `org.freedesktop.portal.Realtime.MakeThreadRealtimeWithPID` / `MakeThreadHighPriorityWithPID`, allowing Flatpak builds to obtain `SCHED_RR` without host privileges.
- **Vulkan Queue Priority:** Requests `VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR` / `HIGH_KHR` via `VK_KHR_global_priority` when the process has `cap_sys_nice`, gracefully falling back to `MEDIUM`.

### Result
Confirmed in server logs both natively and inside Flatpak:
```text
rt_priority: 'compositor'    -> rtkit SCHED_RR prio 20
rt_priority: 'encoder_work'  -> rtkit SCHED_RR prio 20
rt_priority: 'video_sender'  -> rtkit SCHED_RR prio 20
rt_priority: 'session_net'   -> rtkit SCHED_RR prio 20
rt_priority: 'app_gpu_waiter'-> rtkit SCHED_RR prio 20
rt_priority: 'pacer_worker'  -> rtkit nice -15
```
Background desktop apps (such as OBS) no longer induce compositor or network jitter.
