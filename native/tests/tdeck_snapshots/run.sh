#!/bin/sh
set -eu

tests=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$tests/../../.." && pwd)
scratch=$(mktemp -d)
trap 'rm -r "$scratch"' EXIT

# Keep the firmware source verbatim. Give its quoted hardware includes test doubles.
cp "$root/src/tdeck_snapshot.cpp" "$root/src/tdeck_profiles.cpp" "$scratch/"
for header in Arduino.h display.h sd_functions.h SD.h esp_flash.h esp_heap_caps.h globals.h FS.h; do
    printf '#include "hardware.h"\n' > "$scratch/$header"
done
for header in bootloader_common.h esp_app_format.h esp_image_format.h esp_ota_ops.h; do
    printf '#include "esp_image.h"\n' > "$scratch/$header"
done
mkdir "$scratch/psa"
printf '#include "psa_sha256.h"\n' > "$scratch/psa/crypto.h"

"${CXX:-clang++}" -std=c++17 -Wall -Wextra -Werror -DT_DECK_PLUS -DDEVICE_NAME='"T-Deck Plus (host test)"' \
    -I "$scratch" -I "$tests" -I "$root/src" \
    "$scratch/tdeck_snapshot.cpp" "$tests/snapshots.cpp" -o "$scratch/snapshots"

"${CXX:-clang++}" -std=c++17 -Wall -Wextra -Werror -DT_DECK_PLUS -DDEVICE_NAME='"T-Deck Plus (host test)"' \
    -I "$scratch" -I "$tests" -I "$root/src" -I "$root/include" \
    "$scratch/tdeck_snapshot.cpp" "$scratch/tdeck_profiles.cpp" "$tests/profiles.cpp" -o "$scratch/profiles"

cd "$scratch"
./snapshots
./profiles
