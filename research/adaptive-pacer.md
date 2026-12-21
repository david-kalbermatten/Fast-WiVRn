# Closed-Loop Adaptive Pacer

**Status:** Fully implemented (2026-12-17; hysteresis & hardening in `v26.11-fast.8`+)  
**Commits:** [`a463458`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/a4634589af5c5033cffccb937d4cfaecf48a443e), [`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff), [`fb56b26`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/fb56b2605f0183cb6527f4a30c4cb6f72c9b526a), [`f30313e`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/f30313e), [`e2abcf5`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/e2abcf5), [`8a95072`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/8a95072)

## Problem
At `120 Hz` (`8.33 ms` period), head rotation and held-object motion showed subtle edge judder / double-imaging in *TWD: Saints & Sinners – Chapter 2* and Beat Saber. Server logs showed repeated headset frames (`hrep = 1..7` per window) even when median decode latency was well below one frame.

Root causes in `server/compositor/pacer.cpp`:
1. **Tail-spike blindness:** Evicted/late frames (`!feedback.blitted`) returned early before recording `received_from_decoder`, hiding the exact tail frames that caused `hrep`.
2. **History corruption:** A `std::swap` ring-buffer ping-pong bug corrupted historical decode latency samples.
3. **Early-steal oscillation:** Without a refresh-rate- and network-adaptive ceiling (and a hard clamp after EMA), `safe` could stay above the early-steal threshold during slow 4% decay after a transient spike, causing ~10 s repeat/drop storms.

## Closed-Loop Control Flow

```mermaid
flowchart LR
    FB["Headset feedback (all decoded frames, incl. late/evicted)"] --> RB["~2 s ring buffer (240 @ 120 Hz)"]
    RB --> Q["Target = P99.5 + 1.2 ms"]
    RB --> J["Sustained jitter = P95 - P05 + cap-pinned drops"]
    J --> R0["Regime 0 (UL): cap = P05 + T_frame - 1.5 ms, newest frame"]
    J --> R1["Regime 1 (BUF): cap = P05 + 2*T_frame - 1.5 ms, paced display"]
    Q --> EMA["EMA smoothing + instant late-drop bump"]
    EMA --> CL["Hard clamp: safe <= cap"]
    R0 --> CL
    R1 --> CL
    CL --> WAKE["Next frame wake target (app_pacer asymmetric EMA)"]
```

## Two-Regime Wi-Fi Jitter Adaptation

On clean links (USB-Ethernet or clean Wi-Fi 6E, `P95 - P05 ≈ 3–4 ms << T_frame - 1.5 ms`), the pacer stays in **Regime 0 (`UL`)** 100% of the time with zero added latency. Using `P95 - P05` (sustained spread) rather than the 2-frame outlier `P99.5 - P05` avoids false triggers from occasional MediaCodec decode spikes or brief game-load hiccups. On noisy Wi-Fi where sustained failure signals persist for ~1.5-2 s (either cap-pinned late drops (`>= 2` per 30-frame tick) coinciding with `P95 + margin > cap0` or `P95 - P05 > T_frame - 1.5 ms`, or `>= 3` early steals per tick, which the late-drop counters alone cannot see), the server automatically engages **Regime 1 (`BUF`)**, signaling `view_info.paced_display = true` so the headset holds early-arriving frames on their target VSync while lifting `cap` by `+1 frame`. Once `P95 + margin <= cap0`, `P95 - P05 < T_frame - 2.0 ms`, and `0` late drops hold across ~6 s (leaky hysteresis counter), it automatically drops back to Regime 0; a clean exit arms a 75 s post-exit cooldown (`WIVRN_BUF_COOLDOWN_S`, `0` disables, [`e2abcf5`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/e2abcf5)) during which only a genuine storm can re-engage Regime 1. Users can also force **Low Latency** or **Smooth** live in VR via **Streaming → Frame pacing** (`Auto` default).

## Refresh-Rate-Relative Safety Ceiling

The `max_safe_ms` guard was a fixed `25 ms` (clamped to `[4, 50]`), which is only `2.25` frame periods at `90 Hz` and `1.8` at `72 Hz`. On a Quest 3 tester run (RTX 3070, `90 Hz`, 10-bit HEVC) this crushed the Regime-1 cap (`34.7 -> 25.0 ms`) and pinned `safe` at the ceiling while the link jittered, and `Auto` never switched to `BUF` (`0` regime switches across `364` feedback windows despite a single window showing `hrep=84 hdrop=83 hearly=24`). The default ceiling is now `3.5 * T_frame` (~`29 ms` @ `120 Hz`, ~`39 ms` @ `90 Hz`, ~`49 ms` @ `72 Hz`), recomputed on every refresh-rate change; an explicit `WIVRN_PACER_MAX_MS` still wins when set. Fast `120 Hz` setups are unaffected because `cap0`/`cap1` (already frame-relative) bind before the ceiling on clean links.

## Result
- Eliminated persistent `hrep` repeats during steady-state 120 Hz gameplay (`21/25` consecutive song windows at `hrep=0, hdrop=0, hearly=0` at `3072×1536` SBS).
- Hard-clamping `safe <= early_steal_cap` ([`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff)) eliminated `safe > cap` violations (`0/97` and `0/132` windows) and cut settled `hrep` 3.4× (`261 → 77`) at `150%` locked.
- Eliminated double-image judder during simultaneous head rotation and controller movement.
