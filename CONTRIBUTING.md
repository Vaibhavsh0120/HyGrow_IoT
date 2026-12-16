# Contributing to HyGrow IoT

Read the [code of conduct](CODE_OF_CONDUCT.md) and [reuse terms](LICENSE). For changes that require copying or modifying project material, obtain written permission first. You can report a problem or suggest an improvement through GitHub Issues. Report suspected vulnerabilities [privately](SECURITY.md).

Read the [board setup](docs/BOARD_SETUP.md), [working guide](AGENTS.md) and [firmware guide](docs/FIRMWARE.md). Keep network and enrollment details in local configuration. Use an authorized development board for physical tests.

## Check the change

1. Run `python tools/test-all.py` from the repository root with Python, Node.js and a C++17 compiler available.
2. For firmware, build configuration or Web Doctor changes, follow the version steps in the working guide. Regenerate web assets with `python tools/build-web-assets.py` when needed.
3. For firmware and dashboard changes, run `pio run -e esp32-s3-n16r8` and `pio run -e esp32-s3-n16r8 -t buildfs`.
4. Report the board model, firmware version, and what you verified on hardware separately from simulated readings. Check the [telemetry handoff](docs/APP_LOCAL_TELEMETRY_HANDOFF.md) if a payload changes.

## Submit for review

Keep each change focused. Explain the user impact, how to verify it and any checks still pending. Credit sources and confirm that you have permission to contribute the files. Remove SSID names, Wi-Fi passwords, device IDs, enrollment codes, network addresses, and signing or provisioning material before sharing evidence.
