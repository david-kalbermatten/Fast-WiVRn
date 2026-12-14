# Single-Stream SBS & Low-Latency NVENC Pipeline

**Commits:** `0747a74`, `cf8e90a`, `29a9a85`, `967adae`

## 1. Single-Stream Side-by-Side (SBS) + Dual-NVENC 2-Strip P1 (`0747a74`, `cf8e90a`, `29a9a85`)

### Problem
1. Encoding left and right eyes as two independent video streams caused subtle inter-eye micro-asynchrony (one eye could finish decoding slightly before the other) and doubled NVENC/MediaCodec submission overhead.
2. On NVIDIA GPUs, `encoder_settings.cpp` selected Vulkan Video encode ahead of NVENC by default, bypassing NVENC's low-latency P1 / single-pass / dual-NVENC 2-strip split path.
3. On Android, default MediaCodec buffering and server-paced frame holding added avoidable presentation delay.

### Implementation
- **Server (`server/encoder/encoder_settings.cpp`, `video_encoder_nvenc.cpp`, `foveation.comp`):**
  - Packs both eyes side-by-side into stream 0 and signals SBS mode to the client via `codec[1] == video_codec::raw` (zero protocol breakage).
  - Enables dual-NVENC 2-strip split encoding (`P1`, ultra-low-latency single-pass) on GPUs with dual NVENC engines, and prefers `nvenc` over `vulkan` on NVIDIA when encoder is set to `auto`.
- **Client (`client/scenes/stream.cpp`, `stream_defoveator.cpp`, `android_decoder.cpp`):**
  - Decodes the single SBS stream and clamps per-eye UV bounds (`rgb_u_bounds`) to prevent bilinear bleed across the center seam.
  - Enables low-latency MediaCodec operating flags and immediate presentation of the newest decoded frame (`low_latency_display = true` by default).

### Result
- Eliminated inter-eye decode desync completely (immediate subjective clarity improvement).

```mermaid
xychart-beta
    title "RTX 4090 Dual-NVENC 2-Strip P1 Encode Time (HEVC 10-bit, median ms)"
    x-axis ["2560x1280 Perf", "3072x1536 Bal", "3584x1792 Off", "4096x2048 Max"]
    y-axis "Encode time (ms)" 0 --> 3.2
    bar [1.32, 1.70, 2.05, 2.71]
```

| SBS Stream | Encode (median) |
|---|---:|
| `2560×1280` (`Performance`) | **`1.32 ms`** |
| `3072×1536` (`Balanced`) | **`1.70 ms`** |
| `3584×1792` (`Off` / linear) | **`1.95–2.16 ms`** |
| `4096×2048` | **`2.71 ms`** |

---

## 2. Redundant NVENC Bitrate/Framerate Reconfiguration Fix (`967adae`)

### Problem
In `server/driver/wivrn_session.cpp`, `operator()(const from_headset::settings_changed &)` unconditionally called `compositor.set_bitrate(settings.bitrate_bps)` and `compositor.set_framerate(...)` on every incoming `settings_changed` packet—even when bitrate and refresh rate had not changed.

Dragging any other live setting (such as PC Sharpening CAS) sent `settings_changed` with the unchanged bitrate, triggering **271 NVENC bitrate reconfigurations** in a single test session and causing frame hitches.

### Implementation
Snapshot the previous `settings_changed` struct under lock and only call `compositor.set_bitrate()` or `compositor.set_framerate()` when the effective bitrate or `preferred_refresh_rate / fps_divider` actually changed.

### Result
NVENC bitrate reconfigurations during live slider adjustments dropped from **271 → 1** (initial connection only).
