#ifndef SECRETS_H
#define SECRETS_H

// ============================================================================
// HyGrow IoT - Required Secrets / First-Boot Credentials
// ============================================================================
// REQUIRED — the firmware will not compile without this file. Copy this
// file, rename the copy to 'secrets.h', and place it in the project root
// (same folder as HyGrow_IoT.ino). 'secrets.h' is in .gitignore so your real
// copy is never committed; config.h will fail the build with a clear #error
// if it's missing, or if any FALLBACK_* macro below isn't defined in it —
// there is no fallback-of-the-fallback baked into the firmware itself.
//
// This file contains board enrollment and first-boot defaults. Wi-Fi
// credentials are entered during Bluetooth setup and are stored on the board.
// ============================================================================

// --- Bluetooth setup on an enrolled board ---
// Use the same 32-byte key as the board's backend enrollment. Firmware derives
// the enrollment ID as esp32-<eFuse MAC> from the ESP32. The first successful
// pairing adds that UID to the user account. Set the backend HTTPS origin
// (https://hygrow-india.duckdns.org for Coolify), or leave both values empty
// for a local-only build.
#define HYGROW_SETUP_BOOTSTRAP_KEY_HEX ""
#define HYGROW_SETUP_API_URL ""

// Set by tools/provision-ota-bootloader.py after reading the installed
// bootloader over USB. An empty fingerprint keeps OTA disabled for this board.
#define HYGROW_OTA_BOOTLOADER_BYTES 0
#define HYGROW_OTA_BOOTLOADER_SHA256_HEX ""

// --- Web Doctor Admin Password (single-owner login) ---
// Used when the board has no saved password. An empty value uses the default
// pairing password on enrolled boards and opens setup on unenrolled boards.
// A 30-second BOOT ownership reset restores the pairing password.
#define FALLBACK_ADMIN_PASS ""

// --- Demo Mode (first-boot default) ---
// true  = every sensor ships ON and generates simulated data immediately,
//         with no hardware wired up — useful for trying the dashboard, or
//         for a device that's still waiting on its sensors to arrive.
// false = normal behavior; sensors read real hardware on their configured
//         pins. This only matters on first boot / after a factory reset —
//         once Demo Mode is toggled via the Web UI, that saved value lives
//         in NVS and this compiled default is ignored, same as every other
//         FALLBACK_* value in this file.
#define FALLBACK_DEMO_MODE true

#endif // SECRETS_H
