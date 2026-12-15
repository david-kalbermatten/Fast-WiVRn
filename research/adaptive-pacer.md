# Closed-Loop Adaptive Pacer

**Commits:** [`a463458`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/a4634589af5c5033cffccb937d4cfaecf48a443e), [`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff), [`fb56b26`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/fb56b2605f0183cb6527f4a30c4cb6f72c9b526a)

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

On clean links (USB-Ethernet or clean Wi-Fi 6E, `P95 - P05 ≈ 3–4 ms << T_frame - 1.5 ms`), the pacer stays in **Regime 0 (`UL`)** 100% of the time with zero added latency. Using `P95 - P05` (sustained spread) rather than the 2-frame outlier `P99.5 - P05` avoids false triggers from occasional MediaCodec decode spikes or brief game-load hiccups. On noisy Wi-Fi where sustained cap-pinned late drops (`>= 2` per 30-frame tick for ~1.5 s) coincide with `P95 + margin > cap0` or `P95 - P05 > T_frame - 1.5 ms`, the server automatically engages **Regime 1 (`BUF`)**, signaling `view_info.paced_display = true` so the headset holds early-arriving frames on their target VSync while lifting `cap` by `+1 frame`. Once `P95 + margin <= cap0`, `P95 - P05 < T_frame - 2.0 ms`, and `0` late drops hold across ~6 s (leaky hysteresis counter), it automatically drops back to Regime 0. Users can also force **Low Latency** or **Smooth** live in VR via **Streaming → Frame pacing** (`Auto` default).

## Result
- Eliminated persistent `hrep` repeats during steady-state 120 Hz gameplay (`21/25` consecutive song windows at `hrep=0, hdrop=0, hearly=0` at `3072×1536` SBS).
- Hard-clamping `safe <= early_steal_cap` ([`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff)) eliminated `safe > cap` violations (`0/97` and `0/132` windows) and cut settled `hrep` 3.4× (`261 → 77`) at `150%` locked.
- Eliminated double-image judder during simultaneous head rotation and controller movement.
