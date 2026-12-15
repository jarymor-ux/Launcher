#ifdef T_DECK_PLUS
#include "tdeck_snapshot.h"

#include "display.h"
#include "sd_functions.h"
#include <SD.h>
#include <cstring>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <globals.h>
#include <memory>
#include <psa/crypto.h>

namespace {
constexpr char kMagic[] = "TDSNAP1";
constexpr uint32_t kFirstDataOffset = 0x1a0000;
constexpr uint32_t kFlashLimit = 0x1000000;
constexpr size_t kBlockSize = LAUNCHER_FLASH_SECTOR_SIZE;

struct Header {
    char magic[8] = {};
    char key[64] = {};
    char label[17] = {};
    uint8_t subtype = 0;
    uint8_t reserved[2] = {};
    uint32_t size = 0;
    uint32_t generation = 0;
    uint8_t digest[32] = {};
};

static_assert(sizeof(Header) == 132);
constexpr size_t kHashPrefix = offsetof(Header, digest);

struct Sha256 {
    psa_hash_operation_t ctx = PSA_HASH_OPERATION_INIT;
    ~Sha256() { psa_hash_abort(&ctx); }
    bool start(const Header &h) {
        return psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&ctx, PSA_ALG_SHA_256) == PSA_SUCCESS &&
               update(reinterpret_cast<const uint8_t *>(&h), kHashPrefix);
    }
    bool update(const uint8_t *bytes, size_t size) {
        return psa_hash_update(&ctx, bytes, size) == PSA_SUCCESS;
    }
    bool finish(uint8_t *digest) {
        size_t length = 0;
        return psa_hash_finish(&ctx, digest, 32, &length) == PSA_SUCCESS && length == 32;
    }
};

using Buffer = std::unique_ptr<uint8_t, decltype(&heap_caps_free)>;
Buffer allocateBuffer() {
    return Buffer(
        static_cast<uint8_t *>(heap_caps_malloc(kBlockSize, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL)),
        heap_caps_free
    );
}

bool validKey(const String &key) {
    if (key.length() != 64) return false;
    for (size_t i = 0; i < key.length(); ++i) {
        const char c = key[i];
        if ((c < '0' || c > '9') && (c < 'a' || c > 'f')) return false;
    }
    return true;
}

bool validKind(const char *label, uint8_t subtype) {
    return label && label[0] && strnlen(label, 17) <= 16 && subtype >= 0x81 && subtype <= 0x83;
}

bool validSize(uint32_t size) {
    return size && size <= kFlashLimit - kFirstDataOffset && size % kBlockSize == 0;
}

// Verify against the flash table, even when called with an entry built from SD metadata.
bool currentDataPartition(const LauncherPartitionEntry &part) {
    if (!part.isData() || part.flags != 0 || !validKind(part.label, part.subtype) || !validSize(part.size) ||
        part.offset < kFirstDataOffset || part.offset > kFlashLimit - part.size ||
        part.offset % kBlockSize != 0) {
        return false;
    }
    LauncherPartitionTable table;
    if (!launcherPartitionReadCurrent(table)) return false;
    for (const auto &entry : table.entries) {
        if (entry.type == part.type && entry.subtype == part.subtype && entry.offset == part.offset &&
            entry.size == part.size && entry.flags == part.flags && strcmp(entry.label, part.label) == 0) {
            return true;
        }
    }
    return false;
}

String pathStem(const String &dir, const char *label, uint8_t subtype) {
    uint8_t sum[32];
    size_t length = 0;
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_compute(
            PSA_ALG_SHA_256,
            reinterpret_cast<const uint8_t *>(label),
            strlen(label),
            sum,
            sizeof(sum),
            &length
        ) != PSA_SUCCESS ||
        length != sizeof(sum))
        return "";
    constexpr char hex[] = "0123456789abcdef";
    char suffix[67];
    for (size_t i = 0; i < sizeof(sum); ++i) {
        suffix[i * 2] = hex[sum[i] >> 4];
        suffix[i * 2 + 1] = hex[sum[i] & 15];
    }
    suffix[64] = hex[subtype >> 4];
    suffix[65] = hex[subtype & 15];
    suffix[66] = '\0';
    return dir + "/" + suffix;
}

String slotPath(const String &stem, int slot) { return stem + (slot == 0 ? ".0.bin" : ".1.bin"); }

bool verifyPayload(File &file, const Header &h, uint8_t *block) {
    Sha256 sha;
    if (!file.seek(sizeof(h)) || !sha.start(h)) return false;
    for (uint32_t pos = 0; pos < h.size; pos += kBlockSize) {
        if (file.read(block, kBlockSize) != kBlockSize || !sha.update(block, kBlockSize)) return false;
    }
    uint8_t actual[32];
    return sha.finish(actual) && memcmp(actual, h.digest, sizeof(actual)) == 0;
}

bool readHeader(File &file, const String &key, const char *label, uint8_t subtype, Header &h) {
    if (!file || file.isDirectory() || file.read(reinterpret_cast<uint8_t *>(&h), sizeof(h)) != sizeof(h)) {
        return false;
    }
    return memcmp(h.magic, kMagic, sizeof(h.magic)) == 0 && memcmp(h.key, key.c_str(), sizeof(h.key)) == 0 &&
           h.label[16] == '\0' && strcmp(h.label, label) == 0 && h.subtype == subtype && h.generation != 0 &&
           validSize(h.size) && file.size() == sizeof(h) + h.size;
}

struct Snapshot {
    int slot = -1;
    Header header;
    File file;
};

SnapshotResult findSnapshot(
    const String &stem, const String &key, const char *label, uint8_t subtype, uint8_t *block,
    Snapshot &newest
) {
    File files[2];
    Header headers[2];
    bool good[2] = {};
    bool seen = false;
    for (int slot = 0; slot < 2; ++slot) {
        const String path = slotPath(stem, slot);
        files[slot] = SDM.open(path, FILE_READ);
        seen = seen || files[slot] || SDM.exists(path);
        good[slot] = readHeader(files[slot], key, label, subtype, headers[slot]);
    }
    const int first = headers[0].generation >= headers[1].generation ? 0 : 1;
    for (int slot : {first, 1 - first}) {
        if (good[slot] && verifyPayload(files[slot], headers[slot], block)) {
            newest.slot = slot;
            newest.header = headers[slot];
            newest.file = files[slot];
            return SnapshotResult::Valid;
        }
    }
    return seen ? SnapshotResult::Invalid : SnapshotResult::Missing;
}

bool copyFromFlash(File &file, Header &h, const LauncherPartitionEntry &part, uint8_t *block) {
    Sha256 sha;
    if (!sha.start(h) || file.write(reinterpret_cast<const uint8_t *>(&h), sizeof(h)) != sizeof(h)) {
        return false;
    }
    progressHandler(0, part.size);
    for (uint32_t pos = 0; pos < part.size; pos += kBlockSize) {
        if (esp_flash_read(nullptr, block, part.offset + pos, kBlockSize) != ESP_OK ||
            !sha.update(block, kBlockSize) || file.write(block, kBlockSize) != kBlockSize) {
            return false;
        }
        progressHandler(pos + kBlockSize, part.size);
    }
    return sha.finish(h.digest) && file.seek(kHashPrefix) &&
           file.write(h.digest, sizeof(h.digest)) == sizeof(h.digest);
}

bool verifyFlash(const Header &h, const LauncherPartitionEntry &part, uint8_t *block) {
    Sha256 sha;
    if (!sha.start(h)) return false;
    for (uint32_t pos = 0; pos < part.size; pos += kBlockSize) {
        if (esp_flash_read(nullptr, block, part.offset + pos, kBlockSize) != ESP_OK ||
            !sha.update(block, kBlockSize))
            return false;
    }
    uint8_t actual[32];
    return sha.finish(actual) && memcmp(actual, h.digest, sizeof(actual)) == 0;
}
} // namespace

SnapshotResult tdeckProbeData(const String &key, const char *label, uint8_t subtype, uint32_t &size) {
    size = 0;
    if (!validKey(key) || !validKind(label, subtype) || !setupSdCard()) return SnapshotResult::Invalid;
    const String stem = pathStem(String("/profiles/") + key, label, subtype);
    Buffer block = allocateBuffer();
    if (stem.isEmpty() || !block) return SnapshotResult::Invalid;
    Snapshot newest;
    const auto result = findSnapshot(stem, key, label, subtype, block.get(), newest);
    if (result == SnapshotResult::Valid) size = newest.header.size;
    return result;
}

bool tdeckSaveData(const String &key, const LauncherPartitionEntry &part) {
    if (!validKey(key) || !currentDataPartition(part) || !setupSdCard()) return false;
    const String dir = String("/profiles/") + key;
    const String stem = pathStem(dir, part.label, part.subtype);
    Buffer block = allocateBuffer();
    if (stem.isEmpty() || !block) return false;

    Snapshot newest;
    const auto result = findSnapshot(stem, key, part.label, part.subtype, block.get(), newest);
    if (result == SnapshotResult::Invalid || newest.header.generation == UINT32_MAX) return false;
    if (newest.file) newest.file.close();

    if (!SDM.exists("/profiles") && !SDM.mkdir("/profiles")) return false;
    if (!SDM.exists(dir) && !SDM.mkdir(dir)) return false;

    Header h;
    memcpy(h.magic, kMagic, sizeof(h.magic));
    memcpy(h.key, key.c_str(), sizeof(h.key));
    memcpy(h.label, part.label, strlen(part.label));
    h.subtype = part.subtype;
    h.size = part.size;
    h.generation = newest.header.generation + 1;

    const String temp = stem + ".tmp";
    if (SDM.exists(temp) && !SDM.remove(temp)) return false;
    File file = SDM.open(temp, FILE_WRITE);
    if (!file) return false;
    displayRedStripe(String("Backing up ") + part.label);
    prog_handler = 1;
    const bool saved = copyFromFlash(file, h, part, block.get());
    if (saved) file.flush();
    file.close();

    file = SDM.open(temp, FILE_READ);
    Header check;
    const bool checked = saved && readHeader(file, key, part.label, part.subtype, check) &&
                         memcmp(&h, &check, sizeof(h)) == 0 && verifyPayload(file, check, block.get());
    file.close();

    // Publish only after verifying the file. The previously selected slot remains valid.
    const String target = slotPath(stem, newest.slot == 0 ? 1 : 0);
    if (!checked || (SDM.exists(target) && !SDM.remove(target)) || !SDM.rename(temp, target)) {
        SDM.remove(temp);
        return false;
    }
    return true;
}

bool tdeckRestoreData(const String &key, const LauncherPartitionEntry &part) {
    if (!validKey(key) || !currentDataPartition(part) || !setupSdCard()) return false;
    const String stem = pathStem(String("/profiles/") + key, part.label, part.subtype);
    Buffer block = allocateBuffer();
    if (stem.isEmpty() || !block) return false;

    Snapshot newest;
    if (findSnapshot(stem, key, part.label, part.subtype, block.get(), newest) != SnapshotResult::Valid ||
        newest.header.size != part.size || !newest.file.seek(sizeof(Header))) {
        return false;
    }

    displayRedStripe(String("Restoring ") + part.label);
    prog_handler = 1;
    progressHandler(0, part.size);
    for (uint32_t pos = 0; pos < part.size; pos += kBlockSize) {
        const uint32_t addr = part.offset + pos;
        if (newest.file.read(block.get(), kBlockSize) != kBlockSize ||
            esp_flash_erase_region(nullptr, addr, kBlockSize) != ESP_OK ||
            esp_flash_write(nullptr, block.get(), addr, kBlockSize) != ESP_OK) {
            return false;
        }
        progressHandler(pos + kBlockSize, part.size);
    }
    return verifyFlash(newest.header, part, block.get());
}
#endif
