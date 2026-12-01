# HyGrow IoT guide

## Firmware versioning

- Bump the firmware version before pushing any change to the firmware, its build configuration, or the bundled Web Doctor. Use the next patch version for routine fixes. Documentation and test-only changes keep the current version.
- Use `VERSION` as the source of truth. Match `HYGROW_FIRMWARE_VERSION` in `src/core/telemetry.h` and every asset `?v=` in `data/index.html`. Update the firmware version in the local telemetry handoff when it changes.
- Regenerate the compressed Web Doctor files with `python tools/build-web-assets.py`. Run `python tools/test-web-assets.py` to verify the version and gzip copies.
- Run `python tools/test-all.py`, build the firmware with `pio run -e esp32-s3-n16r8`, and build the Web Doctor filesystem with `pio run -e esp32-s3-n16r8 -t buildfs` before pushing firmware or Web Doctor changes. Report physical board checks separately.
