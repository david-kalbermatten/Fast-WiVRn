# Fast WiVRn — Technical Research & Benchmark Index

Root causes, designs, and before/after measurements behind the Fast WiVRn fork.

## End-to-End Pipeline

```mermaid
flowchart LR
    T["500 Hz Raw Tracking"] --> G["Game + Monado NVIDIA Poll Wait"]
    G --> E["SBS Pack + PC CAS + Dual-NVENC P1"]
    E --> N["Network + RT Scheduling"]
    N --> D["MediaCodec Decode (Budgeted)"]
    D --> R["FP16 Horner Defoveate + Subsampled FDM"]
    R --> A["Headset ATW Compositor"]
    D -. "All frame timings (incl. late)" .-> P["Closed-Loop Adaptive Pacer"]
    P -. "Wake time (hard-clamped)" .-> G
```

## Test Baseline

- **Host:** Nobara Linux 44, RTX 4090, NVENC HEVC 10-bit (`P1`, single-pass, dual-NVENC 2-strip split).
- **Headset:** Pico 4 (XR2 Gen 1, Adreno 650, `2160×2160`/eye, soft `maxImageRect = 2560×2560`, Vulkan max `16384×16384`), `120 Hz` (`8.33 ms`), Gigabit USB-Ethernet.
- **Workloads:** Beat Saber and *TWD: Saints & Sinners – Chapter 2*.
- **Gate:** Only steady-state `XR_SESSION_STATE_FOCUSED` gameplay windows with `LayerCnt=1` (in-VR stats overlay off) are counted; overlay overhead is measured separately in [Headset GPU sRGB, Subsampled FDM & Overlay Cost](headset-gpu-srgb-and-overlay.md).

## Topics

| Document | Status | Commits | Summary / Measured Result |
|---|---|---|---|
| [NVIDIA Vulkan Wait & RT Scheduling](nvidia-vulkan-wait-and-rt-scheduling.md) | Implemented | [`2abcbb0`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/2abcbb0ac12f7a3e690ddc4fa6fc9517a2c87423), [`0566d97`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0566d9726b260db128d2221380f244b2c407c597), [`693d75a`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/693d75a19dd154bfb57dd7c35296763f85114a85) | Eliminated ~10 ms NVIDIA fence/semaphore stalls; enabled `SCHED_RR` prio 20 via `rtkit` + Flatpak Realtime Portal and `VK_KHR_global_priority`. |
| [Single-Stream SBS & NVENC Pipeline](single-stream-sbs-and-nvenc.md) | Implemented | [`0747a74`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0747a74f2560c75fcfe56faed3aad89b23966f8e), [`cf8e90a`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/cf8e90a939bfb7db4c8b55f1a5acfb361d4e9a17), [`29a9a85`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/29a9a85ac669e1f5e530aa801c7f3908861b7062), [`967adae`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/967adae448655b909c78e247756d3e46be48ad49), [`2859ec2`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/2859ec2) | Eliminated left/right eye micro-asynchrony, dropped NVENC encode to `1.70–2.16 ms`, fixed 271× redundant NVENC reconfigs on live slider drags. |
| [Closed-Loop Adaptive Pacer](adaptive-pacer.md) | Implemented | [`a463458`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/a4634589af5c5033cffccb937d4cfaecf48a443e), [`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff), [`fb56b26`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/fb56b2605f0183cb6527f4a30c4cb6f72c9b526a), [`f30313e`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/f30313e), [`e2abcf5`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/e2abcf5), [`8a95072`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/8a95072) | Fixed evicted-frame blindness & ring-buffer `std::swap` corruption; P99.5 + hard-clamped `early_steal_cap` cut steady-state 120 Hz `hrep` to `0`, with P95-gated automatic 2-regime Wi-Fi jitter buffering and 75 s exit hysteresis. |
| [500 Hz Tracking Fast Path](tracking-500hz.md) | Implemented | [`c57f6c8`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/c57f6c8796123e91249a06ceb5b8d4183e3ec203) | Direct 500 Hz pose/IMU ingestion with velocity smoothing and bounded extrapolation (`ctrl_pred eff ≈ 22.9 ms` at 120 Hz). |
| [Headset GPU sRGB, Subsampled FDM & Overlay Cost](headset-gpu-srgb-and-overlay.md) | Implemented | [`0397338`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0397338b767695ceb2d542569c33bd44b80a6333), [`35cf7bf`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/35cf7bf9cb8985e433d27c58541af017d1bf3fb3), [`08245a7`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/08245a79faf99e2b982d7742d86d321d13b13339) | Bit-exact FP16 degree-4 Horner sRGB→linear (`99% → 36%` GPU at `2160×2160`) + conservative subsampled `XR_FB_foveation` FDM (`7.77 → 6.51 ms` total GPU, `-29%` `ATWGPU`, locked `120 FPS` at `3240×3240`); measured `+1.06 ms` / 2× `ATWGPU` cost of stats overlay. |
| [Resolution, Foveation & Decode Budget](resolution-foveation-and-decode-budget.md) | Implemented | [`7c982f6`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/7c982f62f087f8078e8fe01a62a5741c8b665ade), [`da5c323`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/da5c323), [`8311a19`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/8311a19), [`87a41f4`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/87a41f4) | Empirical 120 Hz sweep (`4096×2048` → `3072×1536`), `MediaCodecInfo` pixel-rate budget for headset-agnostic presets (`Balanced` default), live PC CAS (`0 ms` headset GPU). |

### Minor Quality-of-Life & Packaging Fixes

- [`f958d63`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/f958d63ce7c6d871c224846ba474069641861b7f) — Steam app discovery fallback (`AutoLogin` / newest `Timestamp`) when `loginusers.vdf` omits `"MostRecent" "1"`.
- [`3c4748d`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3c4748deb111dfa196477e5ed45bf7418b1d7d1d) — Isolated XDG config/cache/state paths via `WIVRN_CONFIG_SUFFIX` (`-fast`).
- [`4381453`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/4381453af71f65f06be57480f5220975ed4d205f) — Added `±1` step buttons (with hold-to-repeat) to all headset UI sliders.
- [`8e619f0895ae936e5f9a2e890abca57a96a57b55`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/8e619f0895ae936e5f9a2e890abca57a96a57b55) — Multi-DE tray autostart (`--minimized`, XDG Background Portal / autostart `.desktop`, tray menu, single-instance D-Bus raise) and one-click zero-launch-args Steam OpenXR setup (`environment.d` + live `systemctl --user`).
