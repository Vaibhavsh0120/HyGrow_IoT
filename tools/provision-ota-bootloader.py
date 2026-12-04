"""Verify an ESP32-S3 bootloader readback and print its provisioning fields."""
import argparse
import hashlib
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("readback", type=Path, help="Board flash readback beginning at ESP32-S3 offset 0x0")
    args = parser.parse_args()
    expected_path = Path(__file__).resolve().parents[1] / ".pio/build/esp32-s3-n16r8/bootloader.bin"
    if not expected_path.is_file():
        parser.exit(1, "Build the supported esp32-s3-n16r8 bootloader with PlatformIO first.\n")
    expected = expected_path.read_bytes()
    if not 4096 <= len(expected) <= 0x8000 or expected[0] != 0xE9 or expected[12:14] != b"\x09\x00":
        parser.exit(1, "The built bootloader is not a supported ESP32-S3 image.\n")
    with args.readback.open("rb") as readback:
        if readback.read(len(expected)) != expected:
            parser.exit(1, "Readback differs from the supported bootloader. Leave OTA disabled until it matches.\n")
    print(f'#define HYGROW_OTA_BOOTLOADER_BYTES {len(expected)}')
    print(f'#define HYGROW_OTA_BOOTLOADER_SHA256_HEX "{hashlib.sha256(expected).hexdigest()}"')


if __name__ == "__main__":
    main()
