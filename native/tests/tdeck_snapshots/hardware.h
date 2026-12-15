#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <sys/stat.h>

// Arduino String operations used by the snapshot module.
class String : public std::string {
public:
    using std::string::string;
    String(std::string value) : std::string(std::move(value)) {}
    bool isEmpty() const { return empty(); }
};

struct Faults {
    bool noCard = false;
    bool invalidTable = false;
    bool noBuffer = false;
    bool renameFails = false;
    size_t writableBytes = SIZE_MAX;
    uint32_t failedFlashWrite = UINT32_MAX;
    bool corruptFlashWrites = false;
};
extern Faults faults;
extern int prog_handler;

constexpr auto FILE_WRITE = "wb";
constexpr auto FILE_READ = "rb";

class File {
public:
    explicit File(FILE *handle = nullptr) {
        if (handle) file = std::shared_ptr<FILE>(handle, std::fclose);
    }
    explicit operator bool() const { return bool(file); }
    bool isDirectory() const { return S_ISDIR(stat().st_mode); }
    size_t size() const { return static_cast<size_t>(stat().st_size); }
    size_t read(uint8_t *data, size_t n) { return std::fread(data, 1, n, file.get()); }
    size_t write(const uint8_t *data, size_t n) {
        const size_t written = std::fwrite(data, 1, std::min(n, faults.writableBytes), file.get());
        faults.writableBytes -= written;
        return written;
    }
    bool seek(size_t bytes) { return std::fseek(file.get(), static_cast<long>(bytes), SEEK_SET) == 0; }
    size_t position() const { return static_cast<size_t>(std::ftell(file.get())); }
    void flush() { std::fflush(file.get()); }
    void close() { file.reset(); }

private:
    std::shared_ptr<FILE> file;

    struct stat stat() const {
        struct stat info{};
        if (file) fstat(fileno(file.get()), &info);
        return info;
    }
};

namespace fs { using File = ::File; }

struct SDCard {
    File open(const String &path, const char *mode) {
        return File(std::fopen(localPath(path).c_str(), mode));
    }
    bool exists(const String &path) { return std::filesystem::exists(localPath(path)); }
    bool mkdir(const String &path) { return std::filesystem::create_directory(localPath(path)); }
    bool remove(const String &path) { return std::filesystem::remove(localPath(path)); }
    bool rename(const String &from, const String &to) {
        return !faults.renameFails && std::rename(localPath(from).c_str(), localPath(to).c_str()) == 0;
    }
    static String localPath(const String &path) { return "media" + path; }
};
extern SDCard SDM;

inline bool setupSdCard() { return !faults.noCard; }
inline void displayRedStripe(const String &) {}
inline void progressHandler(size_t, size_t) {}

constexpr int MALLOC_CAP_8BIT = 1;
constexpr int MALLOC_CAP_INTERNAL = 2;
inline void *heap_caps_malloc(size_t size, int) { return faults.noBuffer ? nullptr : std::malloc(size); }
inline void heap_caps_free(void *ptr) { std::free(ptr); }

constexpr int ESP_OK = 0;
constexpr int ESP_FAIL = -1;
int esp_flash_read(void *, void *destination, uint32_t address, size_t size);
int esp_flash_erase_region(void *, uint32_t address, size_t size);
int esp_flash_write(void *, const void *source, uint32_t address, size_t size);
