# HyGrow IoT guide

Start with the [documentation index](README.md#documentation). The app handoff
describes the current firmware contract. The 3.1.4 audit and October 2026 reports
record earlier code and bench evidence.

## Firmware versioning

- Bump the firmware version before pushing any change to the firmware, its build configuration, or the bundled Web Doctor. Use the next patch version for routine fixes. Documentation and test-only changes keep the current version.
- Use `VERSION` as the source of truth. Match `HYGROW_FIRMWARE_VERSION` in `src/core/telemetry.h` and every asset `?v=` in `data/index.html`. Update the firmware version in the local telemetry handoff when it changes.
- Regenerate the checked-in Web Doctor gzip files with `python tools/build-web-assets.py`. Run `python tools/test-web-assets.py` to verify the version, gzip copies, and embedded bundle. PlatformIO generates the embedded assets automatically.
- Run `python tools/test-all.py`, build the firmware with `pio run -e esp32-s3-n16r8`, and validate the first-setup LittleFS image with `pio run -e esp32-s3-n16r8 -t buildfs` before pushing firmware or Web Doctor changes. Report physical board checks separately.
