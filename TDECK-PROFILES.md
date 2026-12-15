# T-Deck Plus app backups

This branch builds Launcher 3.1.0 for `lilygo-t-deck-plus`. Turn on **CFG → Auto Backup**. Keep the microSD inserted when switching apps. Regular automatic boot of the selected app skips the backup path.

- **Save active data** in the Apps actions menu snapshots the currently selected app. This also happens before switching to another installed app, deleting an app in Apps or installing from SD. The operation stops if it cannot save a supported active data partition.
- Install the **same executable** again to restore matching data automatically. The key is the SHA-256 of the executable without factory wrapping or slot padding. Renaming a file is fine. A different build has a different key. Keep the original application binary.
- Snapshots live in `/profiles/<key>/` on the microSD. Each data partition has two alternating files. A temporary copy must pass a readback and digest check before publication. Restore requires matching type, label and size in the active partition table. Keep power connected while writing. Flash writes across several partitions are not atomic.
- Supported volumes include the shared `spiffs` partition and associated FAT, SPIFFS and LittleFS data partitions. An app-only binary can recover the standard `spiffs` volume from an earlier snapshot via SD Install. Keep the partition layout compatible when using other installation paths. A fresh app may have access to data left by other apps.
- Shared NVS, external SD files, bootloader, arbitrary raw flash writes, partition manager operations and factory resets are outside this mechanism. Keep an independent full backup before repartitioning.
- **Snapshots can contain secrets.** Files are unencrypted. SHA-256 checks for accidental damage and does not authenticate untrusted media. Do not share the backups or install untrusted firmware. Never flash a snapshot as an app.

Build with `pio run -e lilygo-t-deck-plus`. On macOS, run `./native/tests/tdeck_snapshots/run.sh` for storage and profile tests. The default Launcher image carries its own partition table. Installing the merged binary at address zero on a configured node can replace its partition table. Use a migration plan specific to the device.

## T-Deck Plus SD menu

Selecting a file opens the action list immediately. Wait for the opening touch or trackball press to release, then choose **Install <filename>** or **Back**. **Check update** looks for a matching installed app only on request. The replacement dialog starts on Cancel. Use Install for a different application.

For diagnostics at 115200 baud, the USB console prints the list index, action box and text coordinates after drawing. The active area excludes the touch footer. The `[UI] actions ready` line marks the end of the opening gesture. On a 320×240 Plus with the default font, the nine-row menu fits at (32, 18) with size 256×184 inside 320×220. Navigation alone must never print "Reading firmware". The latter appears only after choosing Install or confirming an update. Profile and backup checks can take several seconds on a large card.
