#include "tdeck_profiles.h"
#include "esp_image.h"

#include <array>
#include <cassert>
#include <cstring>
#include <fstream>

Faults faults;
int prog_handler = 0;
SDCard SDM;

namespace {
constexpr uint32_t kBlock = LAUNCHER_FLASH_SECTOR_SIZE;
constexpr uint32_t kDataSize = 2 * kBlock;
constexpr uint32_t kTestCrc = 0x11223344;
constexpr uint8_t kDataA = 0xa2;
constexpr uint8_t kDataB = 0xb9;
constexpr uint8_t kOther = 0x56;
const LauncherPartitionEntry otaData{1, 0, 0xe000, 2 * kBlock, 0, "otadata"};
const LauncherPartitionEntry appA{0, 0x10, 0x1a0000, 4 * kBlock, 0, "alpha"};
const LauncherPartitionEntry appB{0, 0x11, 0x1b0000, 5 * kBlock, 0, "bravo"};
const LauncherPartitionEntry shared{1, 0x82, 0xc90000, kDataSize, 0, "spiffs"};
const LauncherPartitionEntry privateA{1, 0x81, 0xca0000, kBlock, 0, "alpha_fat"};
const LauncherPartitionEntry privateB{1, 0x81, 0xcb0000, kBlock, 0, "bravo_fat"};
LauncherPartitionTable current{{otaData, appA, appB, shared, privateA, privateB}, 0x1000000, true};
std::array<uint8_t, 0x1000000> flash;
unsigned erases = 0;

void fill(const LauncherPartitionEntry &p, uint8_t value) {
    std::fill_n(flash.begin() + p.offset, p.size, value);
}

void expect(const LauncherPartitionEntry &p, uint8_t value) {
    const auto start = flash.begin() + p.offset;
    assert(std::all_of(start, start + p.size, [=](uint8_t v) { return v == value; }));
}

std::vector<uint8_t> image(uint8_t fillByte, bool hashAppended) {
    constexpr uint32_t segmentSize = 5000; // crosses the read buffer boundary
    const esp_image_header_t head{ESP_IMAGE_HEADER_MAGIC, 1, {}, static_cast<uint8_t>(hashAppended)};
    const esp_image_segment_header_t segment{0, segmentSize};
    const uint32_t segmentEnd = sizeof(head) + sizeof(segment) + segmentSize;
    const uint32_t imageEnd = ((segmentEnd + 16) & ~15U) + (hashAppended ? 32 : 0);
    std::vector<uint8_t> bytes(imageEnd, fillByte);
    std::memcpy(bytes.data(), &head, sizeof(head));
    std::memcpy(bytes.data() + sizeof(head), &segment, sizeof(segment));
    return bytes;
}

void makeSdImage(const std::vector<uint8_t> &bytes, uint32_t offset) {
    std::ofstream out("wrapped.bin", std::ios::binary);
    std::vector<char> wrapper(offset, 'W');
    out.write(wrapper.data(), wrapper.size());
    out.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    std::array<char, 2048> tail{};
    out.write(tail.data(), tail.size());
    assert(out);
}

void selector(uint32_t first = UINT32_MAX, uint32_t second = UINT32_MAX) {
    const uint32_t sequences[] = {first, second};
    for (unsigned i = 0; i < 2; ++i) {
        const esp_ota_select_entry_t slot{sequences[i], {}, 2, kTestCrc};
        std::memcpy(flash.data() + otaData.offset + i * kBlock, &slot, sizeof(slot));
    }
}

std::vector<LauncherInstallDataPartition> plan(const std::vector<uint8_t> &bytes,
                                               std::vector<LauncherInstallDataPartition> data = {}) {
    constexpr uint32_t offset = 0x10000;
    makeSdImage(bytes, offset);
    File file(std::fopen("wrapped.bin", FILE_READ));
    assert(file.seek(17));
    String error;
    assert(profilePlanSd(file, offset, static_cast<uint32_t>(bytes.size()) + 2048, data, error));
    assert(file.position() == 17);
    return data;
}
} // namespace

bool LauncherPartitionEntry::isData() const { return type == 1; }
bool LauncherPartitionEntry::isOtaApp() const { return type == 0 && subtype >= 0x10 && subtype <= 0x1f; }
bool launcherPartitionReadCurrent(LauncherPartitionTable &table, String *) {
    if (faults.invalidTable) return false;
    table = current;
    return true;
}
uint8_t launcherPartitionCountOtaApps(const LauncherPartitionTable &table) {
    return std::count_if(table.entries.begin(), table.entries.end(), [](const auto &p) { return p.isOtaApp(); });
}
const LauncherPartitionEntry *launcherPartitionFindOtaData(const LauncherPartitionTable &table) {
    for (const auto &p : table.entries)
        if (p.isData() && p.subtype == 0) return &p;
    return nullptr;
}
LauncherPartitionEntry *launcherPartitionFindAppBySubtype(LauncherPartitionTable &table, uint8_t subtype) {
    for (auto &p : table.entries)
        if (p.isOtaApp() && subtype == p.subtype) return &p;
    return nullptr;
}
std::vector<String> launcherAppFatLabelsForLabel(const char *label) {
    return {std::strcmp(label, appA.label) == 0 ? privateA.label : privateB.label};
}
String launcherAppSpiffsLabelForLabel(const char *) { return shared.label; }

// This test unit models the wrapper's selection contract. The ESP-IDF bootloader computes CRCs.
int bootloader_common_get_active_otadata(esp_ota_select_entry_t *slots) {
    int selected = -1;
    for (int i = 0; i < 2; ++i) {
        if (slots[i].ota_seq != UINT32_MAX && slots[i].crc == kTestCrc &&
            (selected < 0 || slots[i].ota_seq > slots[selected].ota_seq)) {
            selected = i;
        }
    }
    return selected;
}

int esp_flash_read(void *, void *destination, uint32_t address, size_t size) {
    assert(address < flash.size() && size <= flash.size() - address);
    std::memcpy(destination, flash.data() + address, size);
    return ESP_OK;
}

void requireDataRange(uint32_t address, size_t size) {
    for (const auto &p : {shared, privateA, privateB}) {
        if (address >= p.offset && address < p.offset + p.size && size <= p.offset + p.size - address) return;
    }
    assert(false && "Operation would overwrite data outside the application volumes");
}
int esp_flash_erase_region(void *, uint32_t address, size_t size) {
    requireDataRange(address, size);
    ++erases;
    std::fill_n(flash.data() + address, size, UINT8_MAX);
    return ESP_OK;
}
int esp_flash_write(void *, const void *source, uint32_t address, size_t size) {
    requireDataRange(address, size);
    std::memcpy(flash.data() + address, source, size);
    return ESP_OK;
}

int main() {
    std::filesystem::create_directory("media");
    const auto bytesA = image(0x33, true);
    const auto bytesB = image(0x99, false);
    std::copy(bytesA.begin(), bytesA.end(), flash.begin() + appA.offset);
    std::copy(bytesB.begin(), bytesB.end(), flash.begin() + appB.offset);

    String error;
    fill(shared, kDataA);
    fill(privateA, kDataA);
    fill(privateB, kOther);
    selector();
    assert(profileSaveActive(error));
    assert(plan(bytesA).empty()); // deleted or unselected app has no backup
    assert(erases == 0);

    selector(3, 2); // wrapped slot index: (3 - 1) % 2 selects alpha
    assert(profileSaveActive(error));
    assert(plan(bytesB).empty()); // different executable
    auto data = plan(bytesA);
    assert(data.size() == 1 && data.front().label == shared.label);
    assert(data.front().profileSize == kDataSize && data.front().partitionSize == kDataSize);
    assert(data.front().copySize == 0);

    auto changed = bytesA;
    changed.back() ^= 1; // optional trailing image SHA is covered by the identity
    assert(plan(changed).empty());

    LauncherInstallDataPartition requested;
    requested.label = shared.label;
    requested.copySize = 2000;
    requested.partitionSize = 8 * kBlock;
    data = plan(bytesA, {requested});
    assert(data.size() == 1 && data.front().partitionSize == kDataSize);
    assert(data.front().profileSize == kDataSize && data.front().copySize == 0);

    const unsigned before = erases;
    faults.noCard = true;
    assert(profileSwitch(current, appA, error)); // same selected app needs no backup or restore
    assert(!profileSwitch(current, appB, error));
    assert(erases == before);
    expect(shared, kDataA);
    faults.noCard = false;

    assert(profileSwitch(current, appB, error)); // no Bravo snapshot yet
    assert(erases == before);
    expect(privateB, kOther);

    selector(3, UINT32_MAX - 1); // highest valid sequence selects Bravo
    fill(shared, kDataB);
    fill(privateB, kDataB);
    fill(privateA, kOther);
    assert(profileSwitch(current, appA, error));
    expect(shared, kDataA);
    expect(privateA, kDataA);
    expect(privateB, kDataB);
    assert(plan(bytesB).front().profileSize == kDataSize);
    assert(erases == before + 3);

    // Refuse to start restoring anything if any eligible saved volume has the wrong size.
    auto mismatched = current;
    mismatched.entries.back().size += kBlock;
    const unsigned beforeMismatch = erases;
    assert(!profileRestoreApp(mismatched, appB, error));
    assert(erases == beforeMismatch);
    expect(shared, kDataA);

    std::puts("PASS T-Deck profiles: identity, OTA selection, backup gate, exact sizes, per-app restore");
}
