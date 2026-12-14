# Fast WiVRn — Technical Research & Benchmark Index

Root causes, designs, and before/after measurements behind the Fast WiVRn fork.

## End-to-End Pipeline

```mermaid
flowchart LR
    T["500 Hz Raw Tracking (04)"] --> G["Game + Monado NVIDIA Poll Wait (01)"]
    G --> E["SBS Pack + PC CAS + Dual-NVENC P1 (02)"]
    E --> N["Network + RT Scheduling (01)"]
    N --> D["MediaCodec Decode Budgeted (06)"]
    D --> R["FP16 Horner Defoveate + Subsampled FDM (05)"]
    R --> A["Headset ATW Compositor"]
    D -. "All frame timings (incl. late)" .-> P["Closed-Loop Adaptive Pacer (03)"]
    P -. "Wake time (hard-clamped)" .-> G
```

## Test Baseline

- **Host:** Nobara Linux 44, RTX 4090, NVENC HEVC 10-bit (`P1`, single-pass, dual-NVENC 2-strip split).
- **Headset:** Pico 4 (XR2 Gen 1, Adreno 650, `2160×2160`/eye, soft `maxImageRect = 2560×2560`, Vulkan max `16384×16384`), `120 Hz` (`8.33 ms`), Gigabit USB-Ethernet.
- **Workloads:** Beat Saber and *TWD: Saints & Sinners – Chapter 2*.
- **Gate:** Only steady-state `XR_SESSION_STATE_FOCUSED` gameplay windows with `LayerCnt=1` (in-VR stats overlay off) are counted; overlay overhead is measured separately in [05](05-headset-gpu-srgb-and-overlay.md).

## Topics

| Document | Commits | Summary / Measured Result |
|---|---|---|
| [01 — NVIDIA Vulkan Wait & RT Scheduling](01-nvidia-vulkan-wait-and-rt-scheduling.md) | `2abcbb0`, `0566d97`, `693d75a` | Eliminated ~10 ms NVIDIA fence/semaphore stalls; enabled `SCHED_RR` prio 20 via `rtkit` + Flatpak Realtime Portal and `VK_KHR_global_priority`. |
| [02 — Single-Stream SBS & NVENC Pipeline](02-single-stream-sbs-and-nvenc.md) | `0747a74`, `cf8e90a`, `29a9a85`, `967adae` | Eliminated left/right eye micro-asynchrony, dropped NVENC encode to `1.70–2.16 ms`, fixed 271× redundant NVENC reconfigs on live slider drags. |
| [03 — Closed-Loop Adaptive Pacer](03-adaptive-pacer.md) | `a463458`, `3d62676` | Fixed evicted-frame blindness & ring-buffer `std::swap` corruption; P99.5 + hard-clamped `early_steal_cap` eliminated early-steal storms and cut steady-state 120 Hz `hrep` to `0`. |
| [04 — 500 Hz Tracking Fast Path](04-tracking-500hz.md) | `c57f6c8` | Direct 500 Hz pose/IMU ingestion with velocity smoothing and bounded extrapolation (`ctrl_pred eff ≈ 22.9 ms` at 120 Hz). |
| [05 — Headset GPU sRGB, Subsampled FDM & Overlay Cost](05-headset-gpu-srgb-and-overlay.md) | `0397338`, `35cf7bf`, `08245a7` | Bit-exact FP16 degree-4 Horner sRGB→linear (`99% → 36%` GPU at `2160×2160`) + conservative subsampled `XR_FB_foveation` FDM (`7.77 → 6.51 ms` total GPU, `-29%` `ATWGPU`, locked `120 FPS` at `3240×3240`); measured `+1.06 ms` / 2× `ATWGPU` cost of stats overlay. |
| [06 — Resolution, Foveation & Decode Budget](06-resolution-foveation-and-decode-budget.md) | `7c982f6` | Empirical 120 Hz sweep (`4096×2048` → `3072×1536`), `MediaCodecInfo` pixel-rate budget for headset-agnostic presets, live PC CAS (`0 ms` headset GPU). |

### Minor Quality-of-Life & Packaging Fixes

- `f958d63` — Steam app discovery fallback (`AutoLogin` / newest `Timestamp`) when `loginusers.vdf` omits `"MostRecent" "1"`.
- `3c4748d` — Isolated XDG config/cache/state paths via `WIVRN_CONFIG_SUFFIX` (`-fast`).
- `4381453` — Added `±1` step buttons (with hold-to-repeat) to all headset UI sliders.
