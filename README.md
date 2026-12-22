# ViceDrive for PengVIn

The ViceDrive digital dash and car radio, ported from the Windows ASI build (1.2.2) to a native
Linux mod for PengVIn, using the pengvin mod ABI 1.4 (`include/pengvin_mod.h`).

Original ViceDrive by PEVsufferer (https://github.com/PEVsufferer/ViceDrive). The port is licensed GPL-3.0-or-later, as set in `mod.toml`.

## Install

1. Build, or use the prebuilt `mod/vicedrive/vicedrive.so`.
2. Copy the `vicedrive` folder (its `mod.toml` and `vicedrive.so`) into the title's mods folder.
3. Install the helpers on the `PATH` that the game runs with:
   - `ffmpeg`: decodes the radio streams and playlist files.
   - `playerctl` (optional): steers Spotify over MPRIS. Without it the Spotify source shows
     `SPOTIFY NOT RUNNING`; the rest works.
4. Start the game. The dash appears bottom-left.

The mod's data lives in `<title.mods>/.pengvin/data/vicedrive/`:

- `stations.json`: created with the six synthwave presets on first run. Edit it to add stations.
- `playlists/`: each subfolder is one playlist; loose audio files form `Local Files`.

Source order in the radio: stations, then playlists, then Spotify last.

## Keys

| Key | Action |
| :--- | :--- |
| `F8` | Open or close the radio panel |
| `Shift+F8` | Show or hide the dash |
| `[` / `]` or mouse wheel | Previous / next source (panel open) |
| `[` / `]` on Spotify | Previous / next Spotify track; `Shift+[` / `Shift+]` or the wheel change source |
| `,` / `.` | Volume down / up (panel open) |
| `\` | Mute (panel open) |
| `'` | Radio power on / off (panel open) |

Keys are only consumed while the panel is open, except `F8` and `Shift+F8`. Ctrl and Alt
combinations are never taken.

## Settings

Settings are in the host's config store (`units`, `show_dash`, `opacity`, `volume`, `muted`,
`station`, `autoplay`, `pause_on_focus_loss`, `spotify_car_sync`, `demo_mode`), not an INI file.
The radio remembers its volume, mute and source.

## What was ported

- Digital dash: speed, gear, RPM bar, G meter, 0-100 km/h (0-60 mph) timer with best time.
- Live vehicle data from the title's natives (in vehicle, speed, forward speed, lateral G). Gear
  and RPM are estimated from speed, as in the Windows build.
- Demo drive, `demo_mode` `on` / `off` / `auto`.
- Car radio: HTTP(S) streams and local playlists through ffmpeg into the host's audio stream, with
  a spectrum, volume, mute, power and now-playing banner. Streams reconnect when they drop.
- Spotify source through MPRIS (`playerctl`): track info, next and previous, and car sync
  (`spotify_car_sync`): resume when in a vehicle, pause on foot.
- Pause on focus loss.

## What changed or was left out

- **Not ported:** the Windows DirectX 12 hook, the VISE bridge, the `ViceDrive.ini` file, and the
  pointer-chain and signature telemetry. Those rely on Windows memory layout and per-build offsets;
  the live values come from the natives instead.
- **Not ported:** Spotify cabin EQ (it used Windows process loopback). It has no Linux equivalent in
  this build.
- **Not ported:** gamepad controls. Keyboard and mouse only.
- **Changed:** track titles come from file names, not tags. ICY stream titles are still not read.
- **Changed:** the radio key is fixed at `F8`; the Windows `radio_key` setting is gone.
- **Changed:** Spotify volume mute as a fallback is gone; `playerctl` pause is the only car-sync path.

## Verification status

Checked here, on Linux:

- Builds cleanly with `-Wall -Wextra -Werror` (`make`), and exports `pengvin_mod_entry`.
- `make test` runs the pure logic checks (timer, gear, lateral G, car sync, stations, spectrum,
  demo drive, feed) and a host test against a stub pengvin host. The stub host decodes a real test
  tone with ffmpeg, checks the audio stream, volume, mute, focus pause, mouse wheel, key handling,
  the Spotify-absent path and shutdown.
- AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer runs are clean.
- The overlay is rendered to SVG (`tests/render_svg.cpp`) and checked visually against the layout.

Not checked, because no PengVIn host or game was available:

- The real natives: the vehicle hashes, and the packing of float and vector results. The packing
  follows the VISE convention (floats in the low 32 bits of a cell; a vector is two cells).
- The `mod.toml` schema. Only `abi` and `network` are known from the SDK; the other fields are
  informational.
- Real audio timing: `stream_write` is assumed to accept part of a buffer and return 0 when full.
- `stream_open` is assumed to return 0 on failure.
- Overlay text scale: scale 1.0 is assumed to be the host's default 16 px font.
- `programs.run` from a worker thread, and whether `waitpid` works on the helper's children.
- Config change callbacks and the host's persistence of config values.

## Build

```sh
make          # builds vicedrive.so
make test     # runs the checks above (needs ffmpeg on PATH)
```

Layout: `src/` mod sources; `tests/host_test.cpp` stub-host test; `tests/render_svg.cpp` overlay
renderer for visual checks; `third_party/pengvin/pengvin_mod.h` the SDK header, unchanged.
