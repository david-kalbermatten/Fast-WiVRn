# 500 Hz Tracking Fast Path & Extrapolation Tuning

**Status:** Fully implemented (2026-12-14)  
**Commit:** [`c57f6c8`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/c57f6c8796123e91249a06ceb5b8d4183e3ec203)

## Problem
Controllers felt slightly sluggish and exhibited micro-oscillation during fast Beat Saber swings and simultaneous head + hand motion. Buffered tracking paths added extra sample age before prediction, and unconstrained linear/angular extrapolation amplified noise when predicting further ahead.

## Implementation
- **Raw 500 Hz tracking fast path (`raw-tracking = true` by default):** Feeds freshly captured headset and controller poses and IMU samples directly into prediction rather than waiting on the buffered tracking path.
- **Velocity smoothing & bounded extrapolation:** Smooths high-frequency velocity noise while clamping extrapolation horizons so rapid direction changes (e.g., Beat Saber wrist flicks) do not overshoot.
- **Prediction diagnostics:** Added `ctrl_pred` / `head_pred` logging (`dt`, `eff`, `prod_age`, `sample_pred`, `lin_v`, `ang_v`) to verify tracking age and prediction horizon during live runs.

## Result
- Fresh controller sample age stays at `prod_age ≈ 0.8–1.8 ms` during active 120 Hz gameplay.
- Effective controller prediction horizon stabilizes at `ctrl_pred(L): dt = 24.3 ms (eff = 22.9 ms)` with responsive, overshoot-free swings matching Virtual Desktop feel in Beat Saber and *TWD: Saints & Sinners – Chapter 2*.
