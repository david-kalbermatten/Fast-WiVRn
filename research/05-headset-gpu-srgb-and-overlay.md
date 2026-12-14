# Headset GPU sRGB Shader Optimization & Overlay Cost

**Commit:** `0397338`

## 1. Bit-Exact Branchless sRGB→Linear in `reprojection.glsl` (`0397338`)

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

## 2. In-VR Stats Overlay Composition Cost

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
