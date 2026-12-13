# Contributing to Fast WiVRn

**Fast WiVRn** is a low-latency, high-fluidity fork of [WiVRn](https://github.com/WiVRn/WiVRn), published under the GPL-3.0-or-later license.

## Upstream vs. this fork

Because this repository is a fork, please route contributions to the right place:

- **Submit upstream to [WiVRn/WiVRn](https://github.com/WiVRn/WiVRn):** general bug fixes, new headset/device support, translations, UI features, and anything unrelated to Fast WiVRn's latency, pacing, tracking, or encoding changes. Fixing those upstream benefits everyone and keeps merges clean.
- **Submit to Fast WiVRn:** bugs, regressions, or improvements specifically related to this fork's low-latency pipeline (NVIDIA Monado sync polling, single-stream SBS, dual-NVENC 2-strip encoding, PC-side CAS, closed-loop adaptive pacing, 500 Hz tracking, RT scheduling, or Fast WiVRn packaging/CI).

## Development setup

Instructions on how to build the project are in [docs/building.md](docs/building.md).

## Conventions

- Keep changes concise, measured, and refresh-rate independent (72/80/90/120/144 Hz).
- Use the repository's `.clang-format` for C/C++ formatting.
- Respect OpenXR and Vulkan specifications so changes remain portable across GPUs and runtimes.
