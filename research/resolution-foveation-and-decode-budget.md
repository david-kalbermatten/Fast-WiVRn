# Decoupled Resolution, Foveation Sweep & Decode-Throughput Budget

**Status:** Fully implemented (2026-12-17; defaults refined in [`da5c323`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/da5c323) & [`8311a19`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/8311a19), JNI fallback fixed in [`87a41f4`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/87a41f4))  
**Commit:** [`7c982f6`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/7c982f62f087f8078e8fe01a62a5741c8b665ade)

## Problem
- Exposing an unconstrained `Stream resolution` slider alongside `Render resolution` and server-side `Disable foveation` created conflicting settings and made it easy to either starve visual quality (e.g., `50%` linear stream) or overload the headset's hardware video decoder and GPU memory bandwidth.
- Pushing both an over-budget foveated stream (`3584×1792`–`4096×2048` SBS) and a large headset swapchain simultaneously spiked `vdec` tail latency and GPU/MediaCodec memory-bandwidth contention.
- Hardcoding stream percentages for Pico 4 would not generalize across headsets with different panels, SoCs (XR2 Gen 1 vs Gen 2 / Gen 2+), codecs (HEVC vs AV1), or refresh rates (72 / 90 / 120 Hz).

## Empirical 120 Hz Sweep on Pico 4 (`70 Mbps` HEVC 10-bit)

```mermaid
xychart-beta
    title "Pico 4 120 Hz Decode Tail Latency (vdec p95 vs 8.33 ms Frame Period)"
    x-axis ["4096x2048 Fov", "3584x1792 Fov", "3072x1536 Bal", "2560x1280 Perf", "3584x1792 Lin"]
    y-axis "vdec p95 (ms)" 0 --> 9.5
    bar [8.43, 7.48, 5.50, 5.59, 4.80]
    line [8.33, 8.33, 8.33, 8.33, 8.33]
```

| Configuration | Encoded SBS | Swapchain | `enc` | `vdec` (p50 / p95) | `dec` (p50 / p95) | `FrmGpu` / `ATW` | `disp` / `r2d` | Steady-State Smoothness |
|---|---|---|---:|---:|---:|---:|---:|---|
| `Off` linear (`83%`) | `3584×1792` | `1792×1792` | `1.95 ms` | `~4.1 / 4.8 ms` | `~6.5 / 7.5 ms` | `~0.9 / 1.1 ms` | `25.0 / 15.6 ms` | `hrep ≈ 0`, `VsyncDelay=0` |
| Foveated `95%` + `120%` headset | `4096×2048` | `2592×2592`* | `2.71 ms` | `5.76 / 8.43 ms` | `9.52 / 12.72 ms` | `3.18 / 1.55 ms` | `33.1 / 17.2 ms` | `vdec > 8.33 ms` overruns, heavy `hrep` |
| Foveated `83%` + `120%` headset | `3584×1792` | `2592×2592`* | `2.16 ms` | `4.91 / 6.71 ms` | `8.13 / 10.55 ms` | `3.12 / 1.56 ms` | `31.7 / 17.2 ms` | Over-budget foveated stream + bandwidth contention, `hrep=612` |
| Foveated `83%` + `100%` headset | `3584×1792` | `2160×2160` | `2.16 ms` | `5.07 / 7.48 ms` | `8.15 / 11.20 ms` | `2.59 / 1.30 ms` | `31.3 / 16.6 ms` | `GPU 36%`, `hrep=299` (`50/95` win) |
| **Foveated `70%` (`Balanced`) + `100%` headset** | **`3072×1536`** | **`2160×2160`** | **`1.70 ms`** | **`4.63 / 5.50 ms`** | **`7.21 / 8.74 ms`** | **`2.56 / 1.30 ms`** | **`30.1 / 16.6 ms`** | **`hrep=0` (21/25 steady song windows); sharper than `83%` linear** |
| **Foveated `59%` (`Performance`) + `150%` locked**† | **`2560×1280`** | **`3240×3240`**\* | **`1.32 ms`** | **`4.24 / 5.59 ms`** | **`6.51 / 8.32 ms`** | **`5.08 / 1.43 ms`** | **`31.8 / 19.4 ms`** | **Locked `120/120 FPS`, `0` `FrmLate`, `GPU 88%` (with subsampled FDM + FP16)** |

*\*Logs a warning for exceeding Pico 4's soft `XrViewConfigurationView::maxImageRectWidth/Height` (`2560×2560`), which is **not** a hard OpenXR/Vulkan swapchain cap (Pico accepts up to `16384×16384`). The `hrep=612` at `83% + 120%` was caused by the over-budget `3584×1792` foveated stream + memory-bandwidth contention (and pre-[`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff) pacer clamping), not by crossing `2560×2560` — as confirmed by the `150%` (`3240×3240`) run holding locked `120 FPS` once paired with `Performance` (`2560×1280` SBS) and subsampled `XR_FB_foveation` + FP16 ([Headset GPU sRGB, Subsampled FDM & Overlay Cost](headset-gpu-srgb-and-overlay.md)).*
*†Measured after [`3d62676`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/3d6267622d9b03ce2fcebca155dff11ef1655dff), [`35cf7bf`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/35cf7bf9cb8985e433d27c58541af017d1bf3fb3), and [`08245a7`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/08245a79faf99e2b982d7742d86d321d13b13339) at `150%` Render + `150%` Headset resolution.*

### Key Empirical Findings
1. **The decode limiter is pixel rate (`px/s`), not panel `%`.**
   - Pico 4's `/vendor/etc/media_codecs_performance.xml` reports CTS-measured `measured-frame-rate-3840x2160 = 148–149 fps` (`D_meas = 1.23 Gpx/s`).
   - At `120 Hz`, `4096×2048` (`82%` of `D_meas`) overruns the `8.33 ms` frame budget because VR requires low single-frame decode latency with no multi-frame decoder pipeline.
2. **Foveated frames carry higher spatial entropy than uniform linear frames.**
   - At identical `3584×1792` (`63%` of `D_meas`), linear frames decoded in `~4.1 ms` while foveated frames (`130%` render packed into `3584×1792`) pushed `vdec` p95 to `7.48 ms`.
   - At `3072×1536` (`46%` of `D_meas`), `vdec` p95 dropped to `5.50 ms` (max `6.11 ms`), `enc` dropped to `1.70 ms`, `hrep` hit `0`, bits/pixel increased `+36%`, and perceived visual quality beat the earlier `83%` linear "golden run" thanks to full `100%` native `2160×2160` output + `130%` center density.

## Headset-Agnostic Implementation

```mermaid
flowchart LR
    MC["MediaCodecInfo (D_meas px/s) + Target FPS"] --> B["s_budget(f) = sqrt((D_meas / fps) * f / (2 * W * H))"]
    PR["Foveation Preset (Off / Balanced / Performance)"] --> B
    RR["Render Resolution (PC Supersampling)"] --> ENC["foveation.comp + Optional PC CAS -> SBS Stream"]
    B --> ENC
    ENC --> DEC["Headset MediaCodec Decode"]
    HR["Headset Resolution (Swapchain)"] --> DEF["stream_defoveator + Conservative Subsampled FDM"]
    DEC --> DEF
```

### Hardware Throughput Query (`client/decoder/android/android_decoder.cpp`)
- Queries `MediaCodecList` → `VideoCapabilities.getAchievableFrameRatesFor(3840, 2160)` (actual CTS-benchmarked silicon speed, taking the lower bound of the range) per codec (`HEVC`, `AV1`, `H.264`), falling back to `getSupportedFrameRatesFor * 0.75` or `1.2 Gpx/s`, clamped to `[0.8, 2.5] Gpx/s`.

### Two-Constraint Preset Formula (`client/configuration.cpp`)
For target `fps` and native display per-eye `(W, H)`:
```text
s_budget(f) = sqrt( (D_meas / fps) * f / (2 * W * H) )
```
Each preset takes `min(ratio_cap, s_budget(f))`, snapped to 64-px codec alignment and clamped to the `4096×2160` SBS envelope and `maxImageRect`:

| Preset | Default Headset Output | Decode Budget `f` | Ratio Cap | Pico 4 @ 120 Hz | Pico 4 @ 90 Hz | Quest 3 @ 120 Hz (~`1.9 Gpx/s`) |
|---|---|---:|---:|---|---|---|
| **`Off`** | Auto-fitted to `s_budget(0.63)` (max `4096×2160`) | `63%` | `100%` | `1792×1792` (`83%`) | `2048×2048` (`95%`) | `1984×2112` (`95%`) |
| **`Balanced`** | `100%` native | `46%` | `80%` | `1536×1536` (`71%`, `3072×1536` SBS) | `1728×1728` (`80%`) | `1664×1792` (`80%`) |
| **`Performance`** | `100%` native | `32%` | `60%` (`40%` eye-tracked) | `1280×1280` (`59%`) | `1280×1280` (`60%`) | `1280×1344` (`60%`) |
| **`Custom`** *(Extended config)* | `100%` native | User slider (`30%–max linear`) | — | Custom | Custom | Custom |

### UI & Live PC-Side CAS
- **Video tab:** `Render resolution` (`50–150%`, `350%` ext), `Foveation` dropdown (`Off`, `Balanced`, `Performance`, plus `Custom` when Extended config is enabled), `Lock headset resolution to render` toggle (normal settings, on by default since `Balanced` keeps decode within budget at every refresh rate), and `Headset resolution` slider (capped to `min(Render, mode_cap, maxImageRect)` in standard mode, or up to `150%` under Extended config since runtimes like Pico advertise `2560×2560` as a soft limit while still accepting larger swapchains up to `16384×16384`).
- **Post-processing tab:** `PC sharpening (CAS)` (`0–100%`, default `0%` / Off, live-adjustable in VR via `settings_changed`). Runs 5-tap AMD FidelityFX CAS in `server/compositor/shaders/foveation.comp` in both linear and foveated modes at `0.00 ms` headset GPU cost; skipped completely at `0%`.
- **Dashboard:** Removed the duplicate `Disable foveated encoding` toggle now owned by the headset `Foveation` dropdown.
