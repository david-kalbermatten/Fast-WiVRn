# Headset GPU sRGB Shader, Subsampled FDM & Overlay Cost

**Status:** Fully implemented (2026-12-14)  
**Commits:** [`0397338`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0397338b767695ceb2d542569c33bd44b80a6333), [`35cf7bf`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/35cf7bf9cb8985e433d27c58541af017d1bf3fb3), [`08245a7`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/08245a79faf99e2b982d7742d86d321d13b13339)

## Bit-Exact Branchless sRGB→Linear in `reprojection.glsl` ([`0397338`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/0397338b767695ceb2d542569c33bd44b80a6333))

### Problem
WiVRn creates its OpenXR stream swapchain as `VK_FORMAT_R8G8B8A8_SRGB`. Because the decoded HEVC frame is already sRGB-encoded (and OpenXR swapchains do not expose `VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT` for an `UNORM` view), `client/shaders/reprojection.glsl` had to convert `sRGB → linear` in the fragment shader so the GPU ROP could convert `linear → sRGB` back on write.

On Pico 4 (Adreno 650) at `2160×2160 × 2 eyes × 120 Hz = 1.12 Gpx/s`, running 3 divergent branches + 3 FP32 `pow((x + 0.055)/1.055, 2.4)` SFU calls per pixel saturated Adreno GPU utilization at **`99%` @ 587 MHz** (`FrmGpu = 2.54 ms`).

### Evaluation of Approximations
- **Standard 3-term cubic (`0.305306, 0.682171, 0.012523`) — REJECTED:** Roundtrip testing across all 256 8-bit sRGB codes showed **55/256 mismatches** with up to **`-5 LSB` dark-shadow crush** on codes `8..15` (e.g., `10 → 5`, `2 → 0`).
- **Perceptually weighted degree-4 Horner fit on `[0.04045, 1.0]` + exact linear toe `x / 12.92` — SELECTED:**
  ```glsl
  vec3 lo = x * (1.0 / 12.92);
  vec3 hi = (((-0.10961675 * x + 0.51152318) * x + 0.56989092) * x + 0.02644212) * x + 0.00114497;
  return vec4(mix(hi, lo, lessThanEqual(x, vec3(0.04045))), c.a);
  ```
  - **8-bit roundtrip error:** **`0 / 256` LSB mismatches** (bit-for-bit identical to `pow()`, zero dark crush).
  - **10-bit max error:** **`0.61 LSB`** (10-bit NVENC anti-banding/anti-macroblocking happens during HEVC encode/decode before this pass and is fully preserved).

### Result (`2160×2160` swapchain, `3584×1792` SBS, `120 Hz` on Pico 4)

| Metric | Before (`pow()`) | After (Degree-4 Horner) | Change |
|---|---:|---:|---|
| **`GPU%` @ 587 MHz** | **`99%`** | **`36%`** | **`-63%` GPU load** |
| **`FrmGpu`** | `2.54 ms` | `2.59 ms` | Unchanged |
| **`ATWGPU`** | `1.32 ms` | `1.30 ms` | Unchanged |

**Architectural takeaway:** Dropping shader load from `99%` → `36%` without lowering `FrmGpu` proved that writing `2160×2160 × 2 @ 120 Hz` (`9.33 Mpx/frame`) on Adreno 650 is **memory-bandwidth bound**, not ALU bound. Removing the `pow()` bottleneck still yields a large thermal/power/contention win with zero visual trade-off.

---

## Subsampled Static `XR_FB_foveation` FDM & FP16 Reprojection ([`35cf7bf`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/35cf7bf9cb8985e433d27c58541af017d1bf3fb3), [`08245a7`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/08245a79faf99e2b982d7742d86d321d13b13339))

### Motivation
Pushing `Headset resolution` to `150%` (`3240×3240` per eye, `21.0 Mpx/frame` ≈ `84 MB` RGBA8/frame) at `120 Hz` on Pico 4 pushed Adreno 650 to `99%` GPU utilization (`FrmGpu = 5.77 ms`, `ATWGPU = 2.00 ms`, `7.77 / 8.33 ms`). When stream foveation is already active (`Balanced` or `Performance`), peripheral swapchain pixels carry lower-frequency video stream data than the center anyway — making hardware Fixed Foveated Rendering (`XR_FB_foveation` + `VK_EXT_fragment_density_map`) a natural fit as long as its peripheral tile density stays at or finer than the decoded video stream.

### Critical Finding: Subsampled Layout Is Mandatory on Adreno
An A/B test on Pico 4 exposed a major Qualcomm Adreno pitfall:
- **Without `VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT` (non-subsampled FDM):** Adreno still allocates and resolves full-resolution GMEM tiles while paying FDM binning, map-fetch, and coarse-pixel replication overhead. Because `stream_defoveator` is memory-bandwidth-bound rather than ALU-bound, non-subsampled FDM was **`+1.13 ms` slower** (`FrmGpu = 6.90 ms`, `ATWGPU` unchanged at `1.99 ms`), pushing total GPU over the `8.33 ms` 120 Hz budget and causing `FrmLate` micro-stutters.
- **With `VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT` via `XrVulkanSwapchainCreateInfoMETA` ([`08245a7`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/08245a79faf99e2b982d7742d86d321d13b13339)) + FP16 `mediump` color math ([`35cf7bf`](https://github.com/david-kalbermatten/Fast-WiVRn/commit/35cf7bf9cb8985e433d27c58541af017d1bf3fb3)):** Peripheral tiles are stored compactly in subsampled layout and read natively by the headset compositor (`ATWGPU` dropped **`-29%`** from `2.00 ms` → `1.43 ms`), while `mediump` FP16 runs the Horner sRGB fit and scale/bias at 2× ALU rate with half register pressure (keeping `highp` FP32 UVs; verified `0/256` LSB error in 8-bit sRGB, `0.127 LSB` max float error, `0.622 LSB` max in 10-bit).

### Conservative Selection Rules (`client/scenes/stream.cpp`)
- Enabled **only** when stream foveation is active (`foveation_mode != off`), FOV is uncropped, neither Meta eye-tracked nor eye-gaze foveation is active, and the runtime exposes `VK_EXT_fragment_density_map` + `XR_FB_foveation*` + `XR_FB_swapchain_update_state` + `XR_META_vulkan_swapchain_create_info` (required to request `VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT`).
- Level is chosen conservatively from `ratio = min(stream_eye_w / swapchain_w, stream_eye_h / swapchain_h)`:
  - `ratio > 0.80` → disabled
  - `0.60 <= ratio <= 0.80` → `XR_FOVEATION_LEVEL_LOW_FB`
  - `ratio < 0.60` → `XR_FOVEATION_LEVEL_MEDIUM_FB`
- Automatic clean fallback to a standard non-foveated swapchain if profile or swapchain creation fails; swapchain recreates cleanly when changing modes or shrinking resolution so FDM stays centered.

### 3-Way A/B (`150%` locked = `3240×3240`, `Performance` `2560×1280` SBS, `120 Hz`, `LayerCnt=1`)

```mermaid
xychart-beta
    title "Pico 4 Total GPU Time at 3240x3240 @ 120 Hz (Budget: 8.33 ms)"
    x-axis ["Baseline (no FDM)", "Non-subsampled FDM", "Subsampled FDM + FP16"]
    y-axis "Total GPU: FrmGpu + ATWGPU (ms)" 0 --> 10
    bar [7.77, 8.85, 6.51]
    line [8.33, 8.33, 8.33]
```

| Metric | Baseline (no FDM, FP32) | Non-subsampled FDM (FP32) | **Subsampled FDM + FP16** | vs. Baseline |
|---|---:|---:|---:|---:|
| **`FPS`** | `120.0` (`0` dips) | `120.0` (`6` dips to `113`) | **`120.0 / 120.0` (`min 120.0`, `0/127` dips)** | Locked 120 |
| **`FrmLate` / `FrmEarly`** | `0` | `FrmLate = 5..6` bursts | **`0 / 127` (`sum = 0`)** | 0 late frames |
| **`FrmGpu` (med / max)** | `5.77 / 5.91 ms` | `6.90 / 7.51 ms` | **`5.08 / 5.22 ms`** | **`-0.69 ms` (`-12%`)** |
| **`ATWGPU` (med / max)** | `2.00 ms` | `1.99 / 2.65 ms` | **`1.43 / 1.66 ms`** | **`-0.57 ms` (`-29%`)** |
| **Total GPU (`Frm + ATW`)** | `7.77 ms` (`93%` budget) | `8.85 ms` (`106%`) | **`6.51 ms` (`78%`, max `6.78 ms`)** | **`-1.26 ms` (`-16%`)** |
| **`GPU%` @ 587 MHz** | `99%` | `99%` | **`88%`** (`127/127` windows) | **`-11%` GPU load** |
| **`MTP` (med / max)** | `19.62 ms` | `20.89 ms` | **`18.97 / 19.85 ms`** | **`-0.65 ms`** |
| **`r2d` / `disp` (med)** | `19.77 / 32.53 ms` | `21.22 / 34.17 ms` | **`19.38 / 31.76 ms`** | **`-0.39 / -0.77 ms`** |

---

## In-VR Stats Overlay Composition Cost

### Measurement (`3072×1536` SBS, `2160×2160` swapchain, `120 Hz`)
Toggling the WiVRn stats overlay mid-session moved Pico OpenXR `LayerCnt` from `1` → `2/3`:

| Metric | Overlay OFF (`LayerCnt=1`) | Overlay ON (`LayerCnt=2/3`) | Delta |
|---|---:|---:|---|
| **`FrmCpu`** | `0.20 ms` | `0.73–0.94 ms` | `+0.53–0.74 ms` |
| **`FrmGpu`** | `2.56 ms` | `2.77–2.93 ms` | `+0.21–0.37 ms` |
| **`ATWGPU`** | `1.30 ms` | `1.95–2.65 ms` | **`+0.65–1.35 ms` (2×)** |
| **`r2d` / `disp`** | `16.57 / 30.06 ms` | `17.44 / 31.12 ms` | **`+0.87 / +1.06 ms`** |
| **`hrep`** | Near `0` (21/25 win = `0`) | `124` (`16/26` win) | Measurable stutter |

### Takeaway
The extra OpenXR composition layer doubles ATW GPU time on standalone mobile GPUs. Keep the in-VR overlay off during latency benchmarks and competitive/rhythm gameplay.
