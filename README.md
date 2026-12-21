<h1 align="center"> Fast WiVRn </h1>

<div align="center">
  
[![License: GPL v3](images/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0) ![CI](https://github.com/david-kalbermatten/Fast-WiVRn/workflows/Build/badge.svg) ![Format](https://github.com/david-kalbermatten/Fast-WiVRn/workflows/Format/badge.svg)
  
</div>
<p align="center"><img src="images/wivrn.svg" width="180"></p>
<h3 align="center">Low-latency, high-fluidity fork of WiVRn</h3>

> [!IMPORTANT]
> **Disclaimer:** Fast WiVRn is an independent, unofficial fork of [WiVRn](https://github.com/WiVRn/WiVRn) provided **as-is**, without warranty of any kind. It is not affiliated with or supported by the upstream WiVRn team.
>
> These changes were developed and tuned on a **rooted Pico 4 at 120 Hz** (RTX 4090 over USB-Ethernet), where they brought latency, frame pacing, and controller tracking responsiveness to a level comparable to **Virtual Desktop**. All pacing and tracking optimizations are designed to adapt across refresh rates and networks, though results may vary depending on your GPU, headset, and network setup.

# What's different in Fast WiVRn

> [!TIP]
> **Compared to upstream WiVRn:** eliminates 120 Hz micro-judder and inter-eye desync, delivers snappier and smoother controller tracking, cuts headset GPU load by nearly two-thirds at native resolution, and makes **150% supersampled 120 Hz** smooth and lag-free, bringing Linux PCVR streaming on par with **Virtual Desktop**.

Fast WiVRn ships with a low-latency pipeline enabled out of the box: single-stream SBS video, 500 Hz raw tracking, closed-loop adaptive pacing, real-time scheduling, `50 Mbps` 10-bit HEVC, and NVENC preferred by default on NVIDIA GPUs (Vulkan Video / VAAPI on AMD & Intel).

- **Fixes NVIDIA Linux 10 ms Vulkan stalls:** polls Vulkan fences/semaphores in Monado to eliminate periodic 10 ms wakeups that previously caused frame drops and judder at 120 Hz.
- **Single-stream side-by-side (SBS) + 2-strip split P1 encoding:** removes left/right eye micro-asynchrony and halves encode/decode overhead (`1.7–2.2 ms` encode on RTX 4090).
- **Closed-loop adaptive pacer:** tracks tail decode latencies (including late/evicted frames), bounds margin with a refresh-rate- and network-adaptive early-steal ceiling, stays zero-buffer ultra-low-latency on clean links while automatically engaging a 1-frame jitter buffer during sustained Wi-Fi spikes (`Auto` / `Low Latency` / `Smooth`), and uses an asymmetric `app_pacer` EMA to eliminate headset frame repeats (`hrep = 0` at 120 Hz).
- **500 Hz head & controller tracking:** direct raw tracking fast path with velocity smoothing and bounded extrapolation for responsive, overshoot-free controller movement.
- **Streamlined resolution & decoder-budgeted foveation:** decouples **Render resolution** (PC supersampling), **Foveation** (`Off`, `Balanced`, `Performance`, plus `Custom` under Extended config), and **Headset resolution** (swapchain output). Automatically sizes the video stream from the headset's measured `MediaCodec` throughput and refresh rate so every headset stays inside its low-latency decode envelope.
- **Live PC-side sharpening (CAS) & faster headset GPU path:** optional 5-tap AMD FidelityFX CAS in **Post-processing** (`0%` default, live-adjustable in VR, `0 ms` headset GPU cost), a bit-exact FP16 branchless sRGB→linear shader (`99% → 36%` Adreno GPU load at `2160×2160 @ 120 Hz`), and automatic conservative subsampled hardware foveation (`XR_FB_foveation` + `VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT`, cutting `ATWGPU` by `29%` and keeping `150%` `3240×3240 @ 120 Hz` locked at `88%` GPU with `0` late frames on Pico 4).
- **Real-time CPU & GPU scheduling:** `SCHED_RR` priority via `rtkit` (including XDG Desktop Portal support inside Flatpak) and `VK_KHR_global_priority`, protecting VR streaming from background desktop load.
- **VR-friendly UI, tray autostart & zero-launch-args Steam setup:** `±1` step buttons on all VR sliders, multi-DE tray autostart (`--minimized` + XDG Background Portal), one-click Steam OpenXR auto-setup (no per-game launch options, usually no logout/reboot, yields automatically to SteamVR / Steam Link VR), separate Flatpak App ID (`io.github.david_kalbermatten.fastwivrn`), Android package (`org.meumeu.wivrn.fast`), and isolated XDG config dir (`wivrn-fast`).
- **Tabbed dashboard, automatic audio switching & network ADB:** unified tab shell (`Home`, `Wizard`, `Install the app`, `Settings`, `About`, `Troubleshoot`, plus `--dashboard-tab=N`), optional window **Transparency** (**Settings → Dashboard**), automatic PipeWire/WirePlumber audio output & microphone switching on connect/disconnect (configurable per side under **Settings → Audio devices**), wireless **Connect (ADB)** and APK install/update over the network, and on-launch update notifications.

> [!NOTE]
> For root causes, design rationale, and benchmark measurements behind each change, see the [Technical Research & Benchmark Notes](research/README.md).

# About

Fast WiVRn is an application that streams PC VR games from a **Linux** computer to a standalone Android VR headset, consisting of the **Fast WiVRn** PC host application and a matching **Fast WiVRn** headset client app.

Fast WiVRn supports a wide range of standalone VR devices:

| Headset | Supported | Notes |
|:--------:|:--------:|:--------:|
| Quest 1 | ✓ |  |
| Quest 2 | ✓ |  |
| Quest 3 | ✓ |  |
| Quest 3s | ✓ |  |
| Quest Pro | ✓ |  |
| Pico Neo 3 | ✓ |  |
| Pico 4 | ✓ |  |
| HTC Vive Focus 3 | ✓ | Laggy | 
| HTC Vive XR Elite | ✓ | Laggy |
| Samsung Galaxy XR | ✓ |  |
| Other Android VR | ? | Cannot know |
| Play for Dream | ✖ | https://github.com/WiVRn/WiVRn/issues/465 |
| Non-Android VR | ✖ | Not Android |
| Non-VR Android | ✖ | VR required |

<sup>A Linux client does exist, only for debugging. It has no audio or hardware decoding.</sup>

# Getting started


## PC Host App

Download the standalone Flatpak bundle (`fast-wivrn.flatpak`) or Ubuntu `.deb` from the [GitHub Releases](https://github.com/david-kalbermatten/Fast-WiVRn/releases) page:

```bash
flatpak install --user fast-wivrn.flatpak
```

The Flatpak installs side-by-side with upstream WiVRn as **Fast WiVRn** (`io.github.david_kalbermatten.fastwivrn`, isolated config in `wivrn-fast`) and includes both [xrizer](https://github.com/Supreeeme/xrizer/) and [OpenComposite](https://gitlab.com/znixian/OpenOVR/).

Note that due to Flatpak sandboxing, some features such as support for SteamVR tracked (Lighthouse) devices, or virtual gamepad/keyboard/input devices forwarded from the headset, may not be available.

## Headset Client App

Follow the wizard in **Fast WiVRn** on your PC or download `FastWiVRn-*-release.apk` from [GitHub Releases](https://github.com/david-kalbermatten/Fast-WiVRn/releases) and sideload it via `adb install`. It installs side-by-side next to stock WiVRn as **Fast WiVRn** (`org.meumeu.wivrn.fast`).

> [!WARNING]
> Use the **Fast WiVRn** client APK together with the **Fast WiVRn** PC app: single-stream SBS mode and the adaptive 2-regime pacer require the matching client.

> [!TIP]
> If the headset fails to connect to the computer, see [troubleshooting](#troubleshooting).



# Usage

## Running

### Prerequisites
Avahi must be running:
```bash
systemctl enable --now avahi-daemon
```

- If a firewall is installed, open port `5353/UDP` for Avahi and ports `9757/UDP+TCP` for Fast WiVRn.
- For example, with UFW run `ufw allow 5353/udp` and `ufw allow 9757`.

> [!NOTE]
> **For SteamOS:** the Avahi configuration needs to be modified to allow user services such as Fast WiVRn to publish services on the network; see [these instructions](https://github.com/WiVRn/WiVRn/issues/1001#issuecomment-4940906113).

### Start Fast WiVRn on PC
The desktop application is listed as **Fast WiVRn** in your application launcher (`wivrn-dashboard` on the command line, with `-m` / `--minimized` to start in the system tray and `--dashboard-tab=N` to open a specific tab). The dashboard is organized into six tabs (**Home**, **Wizard**, **Install the app**, **Settings**, **About**, and **Troubleshoot**); on first start, the **Wizard** guides you through the initial steps. In **Settings**, you can enable **Start in system tray at login**, **Minimize to system tray when closing window**, and **Dashboard → Transparency** for a translucent, compositor-blurred window background.

For headless usage, the server binary is `wivrn-server`. When installed through a native package manager, a systemd user service named `wivrn` is also installed (`systemctl --user enable --now wivrn`).

For Steam games, enable **Automatic Steam setup** in **Settings** (or the setup wizard) so VR games launch directly from Steam with no per-game launch options and usually no logout/reboot required; if a game still does not launch through Fast WiVRn, restart Steam once or reboot so the desktop session picks up the new environment. It yields automatically to SteamVR / Steam Link VR whenever Fast WiVRn is not connected. For manual per-game launch options, OpenVR (`xrizer`/`OpenComposite`), and Steam Flatpak overrides, see [Notes for OpenVR and Steam](docs/steamvr.md).

### Start the headset application
On the headset, start **Fast WiVRn** (if installed via the PC wizard or manually via `adb`, it appears in your headset's Unknown Sources / Sideloaded apps section).

On first start, it will ask if you want to enable some features such as microphone, hand tracking, eye tracking, etc., as they will require permissions to be granted. It is possible to grant those later from the Settings tab.

It is highly recommended to use default settings and only tweak them if you experience issues.

### Connect to the server
The headset application will start on a server list. Your computer should be visible and have a connect button. Simply click it to start streaming.

When the headset is connected, wivrn-server sets the OpenXR and OpenVR configuration to use WiVRn. Thus, applications will only be able to run in VR once the headset connection is established. The configuration is reverted once the connection ends and all running VR applications are closed. 

The headset connection also triggers the creation of a virtual speaker and, if enabled in the headset app settings, a microphone. By default, Fast WiVRn automatically switches your default playback and recording devices to **Headset** (WiVRn) on connect and restores your previous defaults on disconnect. You can configure or disable this per side under **Settings → Audio devices**.

Once your headset has connected over Wi-Fi at least once, the dashboard remembers its IP address so you can also connect ADB wirelessly (**Connect (ADB)** on the headset card) and install or update the headset APK from the **Install the app** tab without a USB cable.

### Start an application
When the headset is connected and no XR application is running, it will show an application launcher. Applications in that list are sourced from:
- Steam games that are flagged as VR. Steam may need to be restarted for the list to be updated when new games are installed.
- .desktop files that contain `X-WiVRn-VR` in the `Categories` section. Files are searched in [standard locations](https://specifications.freedesktop.org/desktop-entry/latest/file-naming.html#desktop-file-id) which usually include `~/.local/share/applications` and `/usr/share/applications/`.

You can set an application to be started automatically when your headset is connected, in the dashboard settings or [manually](docs/configuration.md#application).

## Steam Flatpak
Flatpak applications are only able to access the Flatpak version of Fast WiVRn.

If you're using the Steam Flatpak (`com.valvesoftware.Steam`), grant read-only access to the following paths:

```bash
flatpak override \
  --filesystem=xdg-run/wivrn:ro \
  --filesystem=xdg-data/flatpak/app/io.github.david_kalbermatten.fastwivrn:ro \
  --filesystem=/var/lib/flatpak/app/io.github.david_kalbermatten.fastwivrn:ro \
  --filesystem=xdg-config/openxr:ro \
  --filesystem=xdg-config/openvr:ro \
  com.valvesoftware.Steam
```

When using a `--user` installation of Flatpak Steam, use `flatpak override --user` instead of `flatpak override`. The same overrides work for other VR applications distributed as Flatpaks.

# Building

See [building](docs/building.md) for building the [dashboard](docs/building.md#dashboard), [server (PC)](docs/building.md#server-pc), and [client (headset)](docs/building.md#client-headset)


# Configuration
Most settings are controlled through the headset app, while the server has configuration for items that are specific to the server. Use the dashboard to edit the latter, or see [configuration](docs/configuration.md) for editing it manually.

# Troubleshooting
<details><summary>My computer is not seen by the headset</summary>

If the server list is empty in the headset app:
- Make sure your computer is connected on the same network as your headset
- Check that avahi is running with `systemctl status avahi-daemon`, if it is not, enable it with `systemctl enable --now avahi-daemon`
- If you have a firewall, check that port 5353 (UDP) is open</details>

<details><summary>My headset does not connect to my computer</summary>
  
- If you have a firewall, check that port 9757 (UDP and TCP) is open
- If the app reports an incompatible server protocol, compare the full version shown in the headset app's About screen with the server's startup log. Package metadata may show only the release prefix. For development builds, use client and server built from the same source revision. If multiple builds are installed, make sure you start the intended server.</details>

<details><summary>How do I use a wired connection manually?</summary>

- Make sure **Fast WiVRn** is installed and running on your computer
- Make sure you have the **Fast WiVRn** app installed on your headset
- After starting **Fast WiVRn** on your computer and ensuring your device is connected to your PC via cable, run the following in your terminal (Note: using `adb` on some devices may require developer mode to be enabled):
   - ```bash
      adb reverse tcp:9757 tcp:9757
      adb shell am start -a android.intent.action.VIEW -d "wivrn+tcp://localhost" org.meumeu.wivrn.fast
      ```
   - Depending on your install type, you may need to replace `org.meumeu.wivrn.fast` (GitHub releases) with:
      - `org.meumeu.wivrn.fast.nightly` for CI/branch builds
      - `org.meumeu.wivrn.local` for local developer builds
- You can now continue the pairing process as documented in the running section.</details>

<details><summary>How do I see server logs when using the dashboard?</summary>

- Click **Troubleshoot > Open server logs**
- Or, navigate to `${XDG_STATE_HOME}/wivrn-fast/wivrn-dashboard`
  - In other words, on common setups, the dashboard writes logs to `~/.local/state/wivrn-fast/wivrn-dashboard`
  - For Fast WiVRn Flatpak, the dashboard writes logs to `~/.var/app/io.github.david_kalbermatten.fastwivrn/.local/state/wivrn-fast/wivrn-dashboard`</details>

<details><summary>My NVIDIA GPU P-State is limited to P2 instead of reaching the highest P0 while using the NVIDIA NVENC encoder</summary>
    
- See [nvenc](docs/nvenc.md) for troubleshooting.</details>

<details><summary>I have high motion latency, black borders following my view, hear corrupted audio or see a corrupted, pixelated image</summary>

- When connecting through USB, make sure the headset isn't connected through WiFi (switch off WiFi)
- Reset the settings using the button at the bottom of the settings tab
- Try switching to software encoding
- Decrease the bitrate
- Decrease the resolution in the Fast WiVRn app
- Connect through USB or use a better WiFi router.</details>

# Contributing

Fast WiVRn is an opinionated fork focused on low-latency streaming and pacing. Bug fixes, features, and translations unrelated to this fork's changes should be submitted upstream to [WiVRn/WiVRn](https://github.com/WiVRn/WiVRn). See [CONTRIBUTING.md](CONTRIBUTING.md) for details.

# License & Assets

- **Source code:** [GPL-3.0-or-later](COPYING) — forked from [WiVRn](https://github.com/WiVRn/WiVRn) (© 2022–2026 Guillaume Meunier, Patrick Nicolas, and WiVRn contributors).
- **App icon (`images/wivrn.svg`):** [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) by Yaya (`y.a.y.a` on Discord); recolored in Fast WiVRn (dark grey, white, and red) and shared under CC BY-SA 4.0.
- **Bundled assets:** Font Awesome 6 ([SIL OFL 1.1](LICENSE-OFL-1.1)), WebXR controller models (W3C Software and Document License), and `WoodFloor051` texture (CC0, Lennart Demes). See [debian/copyright](debian/copyright) for full details.

# Credits
Fast WiVRn is based on [WiVRn](https://github.com/WiVRn/WiVRn) and uses the following software:
- [ambientCG](https://ambientcg.com/)
- [Avahi](https://www.avahi.org/)
- [Boost.Locale](https://github.com/boostorg/locale)
- [Boost.PFR](https://github.com/boostorg/pfr)
- [CLI11](https://github.com/CLIUtils/CLI11)
- [Dear ImGui](https://github.com/ocornut/imgui)
- [fastgltf](https://github.com/spnda/fastgltf)
- [ffmpeg](https://ffmpeg.org/) optional, for hardware encoding on AMD/Intel
- [FreeType](https://freetype.org/)
- [glm](http://glm.g-truc.net/)
- [HarfBuzz](https://harfbuzz.github.io/)
- [librsvg](https://wiki.gnome.org/Projects/LibRsvg)
- [Monado](https://monado.freedesktop.org/)
- [nvenc](https://developer.nvidia.com/nvidia-video-codec-sdk) optional, for hardware encoding on NVIDIA
- [qCoro](https://qcoro.dev/)
- [Qt 6](https://www.qt.io/) optional, for the dashboard
- [spdlog](https://github.com/gabime/spdlog)
- [VulkanMemoryAllocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator)
- [WebXR input profiles](https://www.npmjs.com/package/@webxr-input-profiles/motion-controllers)
- [x264](https://www.videolan.org/developers/x264.html) optional, for software encoding
