# Notes for OpenVR and Steam

Fast WiVRn provides an OpenXR runtime. For games that use OpenVR, [xrizer](https://github.com/Supreeeme/xrizer) or [OpenComposite](https://gitlab.com/znixian/OpenOVR/) translates OpenVR calls to OpenXR.

## Automatic Steam Setup (Recommended)

By default, Steam's pressure-vessel container does not pass host OpenXR runtimes through to games. Fast WiVRn includes a one-click **Automatic Steam setup** toggle in **Settings** (and the Setup Wizard) that:

- Writes `~/.config/environment.d/90-fast-wivrn.conf` with `PRESSURE_VESSEL_IMPORT_OPENXR_1_RUNTIMES=1` (plus `PRESSURE_VESSEL_FILESYSTEMS_RW` automatically for `--system` Flatpak installs).
- Applies it to the live `systemd --user` and D-Bus activation environment. Most desktops need no logout or reboot, but some only pick the change up after restarting Steam or rebooting once; a one-click **Restart Steam** button is offered when Steam is already running.
- Yields automatically to SteamVR / Steam Link VR whenever Fast WiVRn is not connected (it never sets `VR_OVERRIDE` globally).

## Manual Per-Game Launch Options

If you prefer configuring games individually instead of using Automatic Steam setup, expand **Show manual launch options** in the dashboard and paste the shown command into each game's Steam **Properties → General → Launch options**:

- `PRESSURE_VESSEL_IMPORT_OPENXR_1_RUNTIMES=1` passes the active OpenXR manifest, library paths, and WiVRn socket into pressure-vessel.
- Files under `/usr` are mapped into `/run/host/usr` inside pressure-vessel. If `xrizer` or `OpenComposite` is installed there, make sure `VR_OVERRIDE` or `~/.config/openvr/openvrpaths.vrpath` uses the `/run/host/usr` prefix.

## OpenVR Compatibility (`xrizer` / `OpenComposite`)

By default, Fast WiVRn automatically locates `xrizer` and `OpenComposite`:

- When installed as a Flatpak, Fast WiVRn bundles and uses `xrizer` by default (with `OpenComposite` also included).
- On native installs, Fast WiVRn searches standard locations (see `OVR_COMPAT_SEARCH_PATH` in `CMakeLists.txt`).
- You can override the path manually via `openvr-compat-path` in [configuration.md](configuration.md).

When a headset connects, `wivrn-server` updates `active_runtime.json` and `openvrpaths.vrpath`, and restores the previous configuration once the session disconnects.

## Steam Flatpak

Flatpak applications can only access the Flatpak version of Fast WiVRn.

If you are using Steam as a Flatpak (`com.valvesoftware.Steam`), grant read-only access to Fast WiVRn's runtime and socket paths:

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
