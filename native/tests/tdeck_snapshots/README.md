# T-Deck Plus snapshot tests

Run `./native/tests/tdeck_snapshots/run.sh` from the repository root on macOS with the Command Line Tools installed. The script compiles the firmware's snapshot source with Clang and exercises it in a temporary directory. The PSA Crypto test double uses CommonCrypto SHA-256. The test substitutes local files and a bounded byte array for microSD and flash.

The cases cover FAT, SPIFFS, and LittleFS round trips, app and partition matching, and failures during save, publication, and restore. When a copy is corrupt or truncated, the test checks that restore tries the surviving slot and refuses to erase flash once both copies are invalid. The test also checks that a failed flash write leaves the SD copy available for another restore.

The second test compiles the profile code and uses the same snapshot implementation to test switching between two applications. It verifies executable identity across a wrapped SD image and a padded flash slot, OTA slot selection, shared and app-owned data, exact-size planning, and the backup requirement before switching. The native selector models the ESP-IDF bootloader's selection contract. These tests do not exercise the hardware bootloader or write a real partition table.
