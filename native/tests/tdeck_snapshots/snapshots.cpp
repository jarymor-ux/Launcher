#include "tdeck_snapshot.h"

#include <array>
#include <cassert>
#include <cstring>
#include <fstream>

Faults faults;
int prog_handler = 0;
SDCard SDM;

namespace {
constexpr uint32_t kDataOffset = 0xc90000;
constexpr uint32_t kDataSize = 2 * LAUNCHER_FLASH_SECTOR_SIZE;
constexpr uint8_t kOldData = 0x31;
constexpr uint8_t kNewData = 0x9d;
constexpr uint8_t kOtherData = 0xfa;
constexpr char kSpiffsSha256[] = "b122c4ca27bb4a0243b3008286fd7fe9d314fbe3da8f52421d260c5737025057";

LauncherPartitionEntry partition{1, 0x82, kDataOffset, kDataSize, 0, "spiffs"};
std::array<uint8_t, kDataSize * 2> flash;
unsigned erases = 0;

size_t mappedOffset(uint32_t address, size_t size) {
    assert(address >= kDataOffset);
    size_t offset = address - kDataOffset;
    assert(offset < kDataSize && size <= kDataSize - offset);
    return offset;
}

void expectRestored(uint8_t expected) {
    assert(std::all_of(flash.begin(), flash.begin() + kDataSize,
                       [=](uint8_t octet) { return octet == expected; }));
    assert(std::all_of(flash.begin() + kDataSize, flash.end(),
                       [](uint8_t octet) { return octet == kOtherData; }));
}

void fillPartition(uint8_t value) {
    flash.fill(kOtherData);
    std::fill_n(flash.begin(), kDataSize, value);
}

String snapshotPath(const String &key, int slot) {
    return "media/profiles/" + key + "/" + kSpiffsSha256 + "82." + std::to_string(slot) + ".bin";
}

void corruptByte(const String &path, std::streamoff at) {
    std::fstream f(path.c_str(), std::ios::in | std::ios::out | std::ios::binary);
    assert(f.seekg(at));
    const int original = f.get();
    assert(original != EOF);
    assert(f.seekp(at));
    assert(f.put(static_cast<char>(original ^ 0x01)));
}

void rejectPartition(const String &key, const LauncherPartitionEntry &candidate) {
    const unsigned before = erases;
    assert(!tdeckSaveData(key, candidate));
    assert(!tdeckRestoreData(key, candidate));
    assert(erases == before);
}

void testBounds(const String &key) {
    auto entry = partition;
    entry.offset = 0x9000; // NVS
    rejectPartition(key, entry);
    entry.offset = 0x10000; // Launcher executable
    rejectPartition(key, entry);
    entry.offset = 0x1000000; // outside S3 flash
    rejectPartition(key, entry);
    entry.offset = 0xfffff000; // wrapped end address
    rejectPartition(key, entry);
    entry = partition;
    ++entry.offset;
    rejectPartition(key, entry);
    entry = partition;
    entry.size += LAUNCHER_FLASH_SECTOR_SIZE; // aligned, but not the advertised size
    rejectPartition(key, entry);
    entry = partition;
    entry.size = 0;
    rejectPartition(key, entry);
    entry.size = 0xfffff000;
    rejectPartition(key, entry);
    entry = partition;
    entry.flags = 1;
    rejectPartition(key, entry);
    entry = partition;
    entry.subtype = 0x81; // valid subtype, wrong live entry
    rejectPartition(key, entry);
    entry.subtype = 0x02; // NVS subtype
    rejectPartition(key, entry);
    entry = partition;
    entry.type = 0;
    rejectPartition(key, entry);
    entry = partition;
    std::memset(entry.label, 'x', sizeof(entry.label)); // no terminator
    rejectPartition(key, entry);
    entry = partition;
    std::strcpy(entry.label, "another");
    rejectPartition(key, entry);

    faults.invalidTable = true;
    rejectPartition(key, partition);
    faults.invalidTable = false;

    const auto normal = partition;
    partition.size += LAUNCHER_FLASH_SECTOR_SIZE;
    const unsigned before = erases;
    assert(!tdeckRestoreData(key, partition)); // valid live entry, incompatible backup size
    assert(erases == before);
    partition = normal;
}
} // namespace

bool LauncherPartitionEntry::isData() const { return type == 1; }

bool launcherPartitionReadCurrent(LauncherPartitionTable &table, String *) {
    if (faults.invalidTable) return false;
    table.entries = {partition};
    return true;
}

int esp_flash_read(void *, void *destination, uint32_t address, size_t size) {
    std::memcpy(destination, flash.data() + mappedOffset(address, size), size);
    return ESP_OK;
}

int esp_flash_erase_region(void *, uint32_t address, size_t size) {
    const size_t offset = mappedOffset(address, size);
    ++erases;
    std::fill_n(flash.begin() + offset, size, 0xff);
    return ESP_OK;
}

int esp_flash_write(void *, const void *source, uint32_t address, size_t size) {
    const size_t offset = mappedOffset(address, size);
    if (faults.failedFlashWrite == address) return ESP_FAIL;
    std::memcpy(flash.data() + offset, source, size);
    if (faults.corruptFlashWrites) flash[offset] ^= 0x01;
    return ESP_OK;
}

int main() {
    std::filesystem::create_directory("media");
    const String key(64, 'a');
    const String other(64, 'b');
    uint32_t size = 1234;
    assert(tdeckProbeData(key, partition.label, partition.subtype, size) == SnapshotResult::Missing);
    assert(size == 0);
    assert(!tdeckSaveData("../unsafe", partition));
    assert(tdeckProbeData(String(64, 'A'), partition.label, partition.subtype, size) == SnapshotResult::Invalid);
    assert(tdeckProbeData(key, nullptr, partition.subtype, size) == SnapshotResult::Invalid);

    fillPartition(kOldData);
    assert(tdeckSaveData(key, partition));
    assert(std::filesystem::exists(snapshotPath(key, 0))); // Real SHA-256 label digest.
    assert(tdeckProbeData(key, partition.label, partition.subtype, size) == SnapshotResult::Valid);
    assert(size == kDataSize);
    assert(tdeckProbeData(other, partition.label, partition.subtype, size) == SnapshotResult::Missing);
    testBounds(key);

    fillPartition(kNewData);
    faults.writableBytes = 512; // card fills in the middle of the first data sector
    assert(!tdeckSaveData(key, partition));
    faults.writableBytes = SIZE_MAX;
    assert(!std::filesystem::exists(snapshotPath(key, 1)));
    assert(tdeckRestoreData(key, partition));
    expectRestored(kOldData);

    fillPartition(kNewData);
    faults.renameFails = true;
    assert(!tdeckSaveData(key, partition)); // valid staging file, publication fails
    faults.renameFails = false;
    assert(tdeckRestoreData(key, partition));
    expectRestored(kOldData);

    fillPartition(kNewData);
    assert(tdeckSaveData(key, partition));
    assert(std::filesystem::exists(snapshotPath(key, 1)));

    fillPartition(kOtherData);
    faults.failedFlashWrite = kDataOffset + LAUNCHER_FLASH_SECTOR_SIZE;
    assert(!tdeckRestoreData(key, partition));
    faults.failedFlashWrite = UINT32_MAX;
    assert(tdeckProbeData(key, partition.label, partition.subtype, size) == SnapshotResult::Valid);
    assert(tdeckRestoreData(key, partition));
    expectRestored(kNewData);

    faults.corruptFlashWrites = true; // flash reports success but changes a byte
    assert(!tdeckRestoreData(key, partition));
    faults.corruptFlashWrites = false;
    assert(tdeckRestoreData(key, partition));
    expectRestored(kNewData);

    corruptByte(snapshotPath(key, 1), 132 + 10); // payload damaged
    assert(tdeckRestoreData(key, partition));
    expectRestored(kOldData);

    assert(tdeckSaveData(key, partition));
    std::filesystem::resize_file(snapshotPath(key, 1), 200); // torn write published on the card
    assert(tdeckRestoreData(key, partition));
    expectRestored(kOldData);

    corruptByte(snapshotPath(key, 0), 96); // header generation covered by SHA-256
    assert(tdeckProbeData(key, partition.label, partition.subtype, size) == SnapshotResult::Invalid);
    assert(size == 0);
    const unsigned before = erases;
    assert(!tdeckRestoreData(key, partition));
    assert(erases == before);

    faults.noCard = true;
    assert(tdeckProbeData(other, partition.label, partition.subtype, size) == SnapshotResult::Invalid);
    assert(!tdeckSaveData(other, partition));
    faults.noCard = false;
    faults.noBuffer = true;
    assert(tdeckProbeData(other, partition.label, partition.subtype, size) == SnapshotResult::Invalid);
    assert(!tdeckSaveData(other, partition));
    faults.noBuffer = false;

    // FAT and LittleFS are supported alongside SPIFFS.
    for (uint8_t subtype : {0x81, 0x83}) {
        partition.subtype = subtype;
        fillPartition(kNewData);
        assert(tdeckSaveData(key, partition));
        fillPartition(kOtherData);
        assert(tdeckRestoreData(key, partition));
        expectRestored(kNewData);
    }

    std::puts("PASS T-Deck snapshots: round-trip, isolated keys, partition bounds, damaged SD copies and flash failures");
}
