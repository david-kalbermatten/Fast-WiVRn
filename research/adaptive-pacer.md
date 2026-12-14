# Closed-Loop Adaptive Pacer

**Commits:** [`a463458`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/a4634589af5c5033cffccb937d4cfaecf48a443e), [`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff)

## Problem
At `120 Hz` (`8.33 ms` period), head rotation and held-object motion showed subtle edge judder / double-imaging in *TWD: Saints & Sinners – Chapter 2* and Beat Saber. Server logs showed repeated headset frames (`hrep = 1..7` per window) even when median decode latency was well below one frame.

Root causes in `server/compositor/pacer.cpp`:
1. **Tail-spike blindness:** Evicted/late frames (`!feedback.blitted`) returned early before recording `received_from_decoder`, hiding the exact tail frames that caused `hrep`.
2. **History corruption:** A `std::swap` ring-buffer ping-pong bug corrupted historical decode latency samples.
3. **Early-steal oscillation:** Without a refresh-rate- and network-adaptive ceiling (and a hard clamp after EMA), `safe` could stay above the early-steal threshold during slow 4% decay after a transient spike, causing ~10 s repeat/drop storms.

## Closed-Loop Control Flow

```mermaid
flowchart LR
    FB["Headset feedback (all decoded frames, incl. late/evicted)"] --> RB["240-frame ring buffer"]
    RB --> Q["Target = P99.5 + 1.2 ms"]
    RB --> C["early_steal_cap = clamp(P05 + T_frame - 1.5 ms)"]
    Q --> EMA["EMA smoothing + instant late-drop bump"]
    EMA --> CL["Hard clamp: safe <= early_steal_cap"]
    C --> CL
    CL --> WAKE["Next frame wake target (app_pacer asymmetric EMA)"]
```

## Result
- Eliminated persistent `hrep` repeats during steady-state 120 Hz gameplay (`21/25` consecutive song windows at `hrep=0, hdrop=0, hearly=0` at `3072×1536` SBS).
- Hard-clamping `safe <= early_steal_cap` ([`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff)) eliminated `safe > cap` violations (`0/97` and `0/132` windows) and cut settled `hrep` 3.4× (`261 → 77`) at `150%` locked.
- Eliminated double-image judder during simultaneous head rotation and controller movement.
