#ifdef T_DECK_PLUS
#include "tdeck_profiles.h"
#include "app_registry.h"
#include "sd_functions.h"
#include "tdeck_snapshot.h"
#include <bootloader_common.h>
#include <esp_app_format.h>
#include <esp_flash.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <globals.h>
#include <memory>
#include <psa/crypto.h>

namespace {
bool eligible(const LauncherPartitionEntry &p) {
    return p.isData() && p.subtype >= 0x81 && p.subtype <= 0x83;
}

// Hash exactly the executable, independent of SD filename, factory wrapper or slot padding.
template <typename Reader> String imageKey(uint32_t limit, Reader read) {
    esp_image_header_t head;
    if (limit < sizeof(head) || !read(0, &head, sizeof(head)) || head.magic != ESP_IMAGE_HEADER_MAGIC ||
        !head.segment_count || head.segment_count > ESP_IMAGE_MAX_SEGMENTS)
        return "";
    uint32_t end = sizeof(head);
    for (unsigned i = 0; i < head.segment_count; ++i) {
        esp_image_segment_header_t seg;
        if (limit - end < sizeof(seg) || !read(end, &seg, sizeof(seg))) return "";
        end += sizeof(seg);
        if (seg.data_len > limit - end) return "";
        end += seg.data_len;
    }
    if (end > UINT32_MAX - 48) return "";
    end = (end + 16) & ~15U; // checksum is the last byte in a 16-byte block
    if (head.hash_appended) end += 32;
    if (end > limit) return "";
    std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[4096]);
    if (!buffer) return "";
    psa_hash_operation_t ctx = PSA_HASH_OPERATION_INIT;
    bool ok = psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&ctx, PSA_ALG_SHA_256) == PSA_SUCCESS;
    for (uint32_t at = 0; ok && at < end; at += 4096) {
        const size_t n = end - at > 4096 ? 4096 : end - at;
        ok = read(at, buffer.get(), n) && psa_hash_update(&ctx, buffer.get(), n) == PSA_SUCCESS;
    }
    uint8_t digest[32];
    size_t length = 0;
    ok = ok && psa_hash_finish(&ctx, digest, sizeof(digest), &length) == PSA_SUCCESS &&
         length == sizeof(digest);
    psa_hash_abort(&ctx);
    if (!ok) return "";
    char hex[65];
    for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return String(hex);
}

String flashKey(const LauncherPartitionEntry &app) {
    if (!app.isOtaApp()) return "";
    return imageKey(app.size, [&](uint32_t at, void *data, size_t n) {
        return esp_flash_read(nullptr, data, app.offset + at, n) == ESP_OK;
    });
}

bool fail(String &error, const char *msg) {
    error = msg;
    return false;
}
} // namespace

static bool saveCurrent(String &error, const char *target, bool &same) {
    LauncherPartitionTable table;
    if (!launcherPartitionReadCurrent(table, &error)) return false;
    const unsigned count = launcherPartitionCountOtaApps(table);
    if (!count) return true;
    const auto *otadata = launcherPartitionFindOtaData(table);
    esp_ota_select_entry_t sel[2];
    if (!otadata || otadata->size < 8192) return fail(error, "No OTA selector");
    for (int i = 0; i < 2; ++i) {
        if (esp_flash_read(nullptr, &sel[i], otadata->offset + i * 4096, sizeof(sel[i])) != ESP_OK)
            return fail(error, "Cannot read boot slot");
    }
    const int active = bootloader_common_get_active_otadata(sel);
    if (active < 0) return true; // no app selected after deletion
    const auto *app = launcherPartitionFindAppBySubtype(table, 0x10 + (sel[active].ota_seq - 1) % count);
    if (!app) return fail(error, "Invalid boot slot");
    same = target && !strcmp(app->label, target);
    if (same) return true;
    const auto fatLabels = launcherAppFatLabelsForLabel(app->label);
    const auto fsLabel = launcherAppSpiffsLabelForLabel(app->label);
    String key;
    for (const auto &part : table.entries) {
        if (!eligible(part)) continue;
        // Don't roll unrelated apps' private volumes back on a later switch.
        if (count > 1 && strcmp(part.label, "spiffs") && fsLabel != part.label) {
            bool owned = false;
            for (const auto &label : fatLabels)
                if (label == part.label) owned = true;
            if (!owned) continue;
        }
        if (!key.length()) key = flashKey(*app);
        if (key.length() != 64 || !tdeckSaveData(key, part)) return fail(error, "Backup failed. Check SD");
    }
    return true;
}

bool profileSaveActive(String &error) {
    bool same = false;
    return saveCurrent(error, nullptr, same);
}

bool profileSwitch(const LauncherPartitionTable &table, const LauncherPartitionEntry &app, String &error) {
    bool same = false;
    if (!saveCurrent(error, app.label, same)) return false;
    return same || profileRestoreApp(table, app, error);
}

bool profileRestoreApp(
    const LauncherPartitionTable &table, const LauncherPartitionEntry &app, String &error
) {
    const String key = flashKey(app);
    if (key.length() != 64) return fail(error, "Invalid app image");
    std::vector<LauncherPartitionEntry> pending;
    for (const auto &p : table.entries) {
        if (!eligible(p)) continue;
        uint32_t bytes = 0;
        auto found = tdeckProbeData(key, p.label, p.subtype, bytes);
        if (found == SnapshotResult::Missing) continue;
        if (found != SnapshotResult::Valid || bytes != p.size) return fail(error, "Invalid backup or size");
        pending.push_back(p);
    }
    for (const auto &p : pending) {
        if (!tdeckRestoreData(key, p)) return fail(error, "Restore failed. Retry");
    }
    return true;
}

bool profilePlanSd(
    fs::File &file, uint32_t offset, uint32_t size, std::vector<LauncherInstallDataPartition> &data,
    String &error
) {
    if (offset > file.size() || size > file.size() - offset) return fail(error, "Invalid app bounds");
    const auto pos = file.position();
    const String key = imageKey(size, [&](uint32_t at, void *dst, size_t n) {
        return file.seek(offset + at) && file.read(static_cast<uint8_t *>(dst), n) == n;
    });
    if (!file.seek(pos) || key.length() != 64) return fail(error, "Cannot identify app");
    // A standalone app binary has no partition table. Recover its standard data volume.
    const bool standalone = data.empty();
    if (standalone) {
        LauncherInstallDataPartition spiffs;
        spiffs.label = "spiffs";
        data.push_back(spiffs);
    }
    for (auto &p : data) {
        uint32_t bytes = 0;
        auto found = tdeckProbeData(key, p.label.c_str(), p.subtype, bytes);
        if (found == SnapshotResult::Invalid) return fail(error, "Backup read failed");
        if (found == SnapshotResult::Valid) {
            p.partitionSize = bytes;
            p.copySize = 0;
            p.profileSize = bytes;
        }
    }
    if (standalone && !data.front().profileSize) data.clear();
    return true;
}
#endif
