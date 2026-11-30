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
// Use the same 32-byte key as the backend enrollment. Leave the Device ID
// empty to use the board's stable esp32-<eFuse MAC> identity. Keep an explicit
// ID for a board previously enrolled under that ID. Set the backend's HTTPS
// origin (https://hygrow-india.duckdns.org for the Coolify API). Leave all
// three empty for a local-only build.
#define HYGROW_SETUP_DEVICE_ID ""
#define HYGROW_SETUP_BOOTSTRAP_KEY_HEX ""
#define HYGROW_SETUP_API_URL ""

// --- Web Doctor Admin Password (single-owner login) ---
// Used when the board has no saved password. An empty value uses the default
// pairing password on enrolled boards and opens setup on unenrolled boards.
// A 30-second BOOT ownership reset restores the pairing password.
#define FALLBACK_ADMIN_PASS ""

// --- Legacy paired device authentication ---
// Direct Coolify credentials need no Firebase key. Set this public API key
// only for a backend that issues a Firebase custom token.
#define FALLBACK_FIREBASE_API_KEY ""

// --- Device Identity ---
// Used to separate data if you have multiple ESP32s running this firmware
#define FALLBACK_DEVICE_ID "hygrow-node-alpha"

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
