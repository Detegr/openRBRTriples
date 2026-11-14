# openRBRTriples

Open source true triple screen plugin for Richard Burns Rally. Based on
[openRBRVR](https://github.com/Detegr/openRBRVR). Designed to be used with the
[RSF plugin](https://rallysimfans.hu).

## Configuration

Settings are stored in `Plugins/openRBRTriples.toml`:

- `[screen_setup] monitor_width`: physical width of one monitor (mm)
- `[screen_setup] eye_distance`: distance from the eye to the center screen (mm)
- `[screen_setup] side_angle`: angle of the side screens relative to the center
  screen (degrees)
- `[screen.left]`/`[screen.right]` `bezel_x`/`bezel_y`: per-screen bezel
  compensation (mm)

Most of these can be adjusted live from the in-game menu (F6).

## License

Licensed under Mozilla Public License 2.0 (MPL-2.0). Source code for all
derived work must be disclosed.
