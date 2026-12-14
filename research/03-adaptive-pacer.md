# Closed-Loop Adaptive Pacer

**Commit:** `a463458`

## Problem
At `120 Hz` (`8.33 ms` frame period), head rotation and held-object motion exhibited subtle edge judder / double-imaging in *TWD: Saints & Sinners – Chapter 2* and Beat Saber. Server logs showed repeated headset frames (`hrep = 1..7` per window) even when median decode latency was well below one frame.

Investigation of `server/compositor/pacer.cpp` and `app_pacer` revealed three root causes:
1. **Tail-spike blindness:** Evicted / late frames (`!feedback.blitted`) returned early in `pacer::on_feedback()` before recording `received_from_decoder`, so the pacer never observed the late frames that actually caused `hrep`.
2. **History corruption:** A `std::swap` ring-buffer ping-pong bug corrupted historical decode latency samples.
3. **Unbounded margin / early-steal oscillation:** Without a refresh-rate- and network-adaptive ceiling, `safe` could drift too high and cause frames to arrive early enough to steal the previous VSync slot, creating an oscillating repeat/drop cycle.

## Implementation
- **Record all decoded frames:** Always record `received_from_decoder` (including evicted late frames) and immediately bump `safe` toward `dec_latency + client_margin` on genuinely late drops.
- **Clean percentile tracking:** Fixed ring-buffer storage and raised the target quantile to **`P99.5`** over a **240-frame** window + **`1.2 ms`** safety margin.
- **Adaptive early-steal ceiling:** Bound `safe` with:
  ```text
  early_steal_cap = clamp(P05 + frame_duration - 1.5 ms, min_safe, max_safe)
  ```
  Hard-clamp `safe <= early_steal_cap` immediately after EMA smoothing so a dropping ceiling after a transient spike cannot leave `safe` above `cap` during slow 4% decay (which otherwise triggered ~10 s early-steal repeat storms). This scales automatically with any refresh rate (`72 / 90 / 120 Hz`) and any network floor (`P05`).
- **Asymmetric `app_pacer` EMA:** Fast attack on CPU/GPU spikes, slow decay when load drops, preventing repeated frame misses during scene complexity spikes.

## Result
- Eliminated persistent `hrep` repeats during steady-state 120 Hz gameplay (21/25 consecutive song windows at `hrep=0, hdrop=0, hearly=0` when paired with a decode-safe stream size).
- Eliminated perceived double-image judder during simultaneous head rotation and controller movement, reaching subjective motion smoothness on par with Virtual Desktop.
