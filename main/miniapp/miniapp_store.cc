#include "miniapp_store.h"

#include <esp_crc.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include "system/md5.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace {
constexpr uint32_t kMagic = 0x4d415032;
constexpr size_t kSector = 4096;
constexpr size_t kMaximumSource = 262144;
constexpr size_t kLibraryMinimumPartition = 0x88000;
constexpr int kLibrarySlots = 8;
struct Header {
    uint32_t magic;
    uint32_t format;
    uint32_t sequence;
    miniapp_package_t package;
    uint32_t checksum;
};
static_assert(sizeof(Header) <= kSector);
std::mutex mutex;
bool sealed = false;

const esp_partition_t *Partition() {
    const auto *partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                     ESP_PARTITION_SUBTYPE_ANY, "miniapp_src");
    if (!partition) return nullptr;
    const size_t slots = partition->size >= kLibraryMinimumPartition ? kLibrarySlots : 2;
    const size_t slot_size = (partition->size / slots) & ~(kSector - 1);
    if (slot_size < kSector + 4096) return nullptr;
    return partition;
}

bool LibraryMode(const esp_partition_t *partition) {
    return partition && partition->size >= kLibraryMinimumPartition;
}

size_t SlotSize(const esp_partition_t *partition) {
    const size_t slots = LibraryMode(partition) ? kLibrarySlots : 2;
    return (partition->size / slots) & ~(kSector - 1);
}

size_t SlotCapacity(const esp_partition_t *partition) {
    const size_t slot = SlotSize(partition);
    return slot > kSector ? slot - kSector : 0;
}

size_t MaxSource(const esp_partition_t *partition) {
    size_t limit = std::min(kMaximumSource, SlotCapacity(partition));
    if (LibraryMode(partition)) limit = std::min(limit, size_t(MINIAPP_SOURCE_MAX));
    return limit;
}

bool ValidHeader(const Header &header, size_t max_source = kMaximumSource) {
    const auto &package = header.package;
    return header.magic == kMagic && header.format == 1 &&
           header.checksum == esp_crc32_le(0, reinterpret_cast<const uint8_t *>(&header),
                                           offsetof(Header, checksum)) &&
           package.size > 0 && package.size <= max_source &&
           package.id[0] && memchr(package.id, 0, sizeof(package.id)) &&
           package.version[0] && memchr(package.version, 0, sizeof(package.version)) &&
           memchr(package.name, 0, sizeof(package.name)) && package.hash[32] == 0 &&
           strspn(package.hash, "0123456789abcdef") == 32;
}

bool VerifyFlash(const esp_partition_t *partition, size_t offset,
                 const miniapp_package_t &package) {
    Md5 md5;
    bool ok = true;
    uint8_t buffer[256], digest[16];
    for (size_t done = 0; ok && done < package.size;) {
        const size_t bytes = std::min(sizeof(buffer), size_t(package.size) - done);
        ok = esp_partition_read(partition, offset + done, buffer, bytes) == ESP_OK;
        if (ok) md5.Update(buffer, bytes);
        done += bytes;
    }
    if (ok) md5.Finish(digest);
    char hash[33];
    if (ok) {
        for (unsigned i = 0; i < sizeof(digest); ++i) snprintf(hash + i * 2, 3, "%02x", digest[i]);
        ok = strcmp(hash, package.hash) == 0;
    }
    return ok;
}

bool ReadSlot(const esp_partition_t *partition, int slot, Header &header, bool verify = true) {
    const size_t offset = SlotSize(partition) * slot;
    if (esp_partition_read(partition, offset, &header, sizeof(header)) != ESP_OK ||
        !ValidHeader(header, MaxSource(partition))) return false;
    return !verify || VerifyFlash(partition, offset + kSector, header.package);
}

int Latest(const esp_partition_t *partition, Header &latest) {
    int selected = -1;
    const int slots = LibraryMode(partition) ? kLibrarySlots : 2;
    for (int slot = 0; slot < slots; ++slot) {
        Header header;
        if (!ReadSlot(partition, slot, header)) continue;
        if (selected < 0 || int32_t(header.sequence - latest.sequence) > 0) {
            latest = header;
            selected = slot;
        }
    }
    return selected;
}

const char *ReadSource(const esp_partition_t *partition, int slot, const Header &header,
                       char **source) {
    *source = nullptr;
    if (header.package.size > MINIAPP_SOURCE_MAX) return "saved source exceeds runtime budget";
    auto *data = static_cast<char *>(heap_caps_malloc(header.package.size + 1,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!data) return "not enough memory for Lua source";
    if (esp_partition_read(partition, slot * SlotSize(partition) + kSector,
                           data, header.package.size) != ESP_OK) {
        free(data);
        return "failed to read Lua source";
    }
    data[header.package.size] = 0;
    *source = data;
    return nullptr;
}

const char *WriteSlot(const esp_partition_t *partition, int slot, uint32_t sequence,
                      const miniapp_package_t &package, const char *source) {
    const size_t offset = slot * SlotSize(partition);
    Header header{};
    header.magic = kMagic;
    header.format = 1;
    header.sequence = sequence;
    header.package = package;
    header.checksum = esp_crc32_le(0, reinterpret_cast<const uint8_t *>(&header),
                                  offsetof(Header, checksum));
    if (!ValidHeader(header, MaxSource(partition))) return "invalid source package";
    const size_t erase_size = kSector + ((package.size + kSector - 1) & ~(kSector - 1));
    if (esp_partition_erase_range(partition, offset, erase_size) != ESP_OK ||
        esp_partition_write(partition, offset + kSector, source, package.size) != ESP_OK ||
        !VerifyFlash(partition, offset + kSector, package)) return "failed to save Lua source";
    // Publish last. Until the complete checked header exists, the old slot wins.
    if (esp_partition_write(partition, offset, &header, sizeof(header)) != ESP_OK)
        return "failed to commit Lua source";
    Header check;
    if (esp_partition_read(partition, offset, &check, sizeof(check)) != ESP_OK ||
        memcmp(&check, &header, sizeof(header)) != 0) return "failed to verify Lua source header";
    return nullptr;
}

const char *SaveLibrary(const esp_partition_t *partition, const miniapp_package_t *package,
                        const char *source) {
    if (package->size > MaxSource(partition)) return "invalid source package";
    int same_slot = -1;
    uint32_t same_sequence = 0;
    uint32_t max_sequence = 0;
    static bool used[kLibrarySlots];
    static Header headers[kLibrarySlots];
    memset(used, 0, sizeof(used));
    memset(headers, 0, sizeof(headers));
    for (int slot = 0; slot < kLibrarySlots; ++slot) {
        used[slot] = ReadSlot(partition, slot, headers[slot]);
        if (!used[slot]) continue;
        if (headers[slot].sequence > max_sequence) max_sequence = headers[slot].sequence;
        if (strcmp(headers[slot].package.id, package->id) == 0 &&
            (same_slot < 0 || int32_t(headers[slot].sequence - same_sequence) > 0)) {
            same_slot = slot;
            same_sequence = headers[slot].sequence;
        }
    }
    int used_count = 0;
    for (bool slot_used : used) used_count += slot_used ? 1 : 0;
    int target = -1;
    if (same_slot >= 0 || used_count < kLibrarySlots - 1) {
        for (int slot = 0; slot < kLibrarySlots; ++slot) {
            if (!used[slot]) {
                target = slot;
                break;
            }
        }
    }
    if (target < 0) {
        uint32_t oldest_sequence = 0;
        for (int slot = 0; slot < kLibrarySlots; ++slot) {
            if (!used[slot] || slot == same_slot) continue;
            if (target < 0 || int32_t(headers[slot].sequence - oldest_sequence) < 0) {
                target = slot;
                oldest_sequence = headers[slot].sequence;
            }
        }
        if (target < 0) target = same_slot;
    }
    if (target < 0) return "no storage slot available";
    const uint32_t sequence = max_sequence + 1;
    const char *error = WriteSlot(partition, target, sequence, *package, source);
    if (error) return error;
    // After commit, retire older copies of the same app. A failed erase leaves a
    // valid duplicate; listing still selects the highest sequence.
    for (int slot = 0; slot < kLibrarySlots; ++slot) {
        if (slot == target || !used[slot]) continue;
        if (strcmp(headers[slot].package.id, package->id) == 0) {
            esp_partition_erase_range(partition, slot * SlotSize(partition), kSector);
        }
    }
    return nullptr;
}
} // namespace

extern "C" bool miniapp_store_supported(void) {
    return Partition() != nullptr;
}

extern "C" bool miniapp_store_has_app(void) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto *partition = Partition();
    Header header{};
    return !sealed && partition && Latest(partition, header) >= 0 &&
           header.package.size <= MINIAPP_SOURCE_MAX;
}

extern "C" const char *miniapp_store_save(const miniapp_package_t *package, const char *source) {
    std::lock_guard<std::mutex> lock(mutex);
    if (sealed) return "device is resetting";
    const auto *partition = Partition();
    if (!partition) return nullptr;
    if (!package || !source || !package->size || package->size > kMaximumSource)
        return "invalid source package";
    if (LibraryMode(partition)) return SaveLibrary(partition, package, source);
    Header previous{};
    const int current = Latest(partition, previous);
    const size_t offset = (current == 0 ? 1 : 0) * SlotSize(partition);
    const uint32_t sequence = current < 0 ? 1 : previous.sequence + 1;
    // Legacy two-slot path keeps the previous image intact until the new one is verified.
    const char *error = WriteSlot(partition, current == 0 ? 1 : 0, sequence, *package, source);
    (void)offset;
    return error;
}

extern "C" const char *miniapp_store_load(miniapp_package_t *package, char **source) {
    if (!package || !source) return "invalid source request";
    *source = nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    if (sealed) return "device is resetting";
    const auto *partition = Partition();
    if (!partition) return "source partition unavailable";
    Header header{};
    const int slot = Latest(partition, header);
    if (slot < 0) return "no saved miniapp";
    const char *error = ReadSource(partition, slot, header, source);
    if (error) return error;
    *package = header.package;
    return nullptr;
}

extern "C" const char *miniapp_store_load_id(const char *id, miniapp_package_t *package,
                                               char **source) {
    if (!id || !*id || !package || !source) return "invalid source request";
    *source = nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    if (sealed) return "device is resetting";
    const auto *partition = Partition();
    if (!partition) return "source partition unavailable";
    Header best{}, candidate{};
    int selected = -1;
    const int slots = LibraryMode(partition) ? kLibrarySlots : 2;
    for (int slot = 0; slot < slots; ++slot) {
        if (!ReadSlot(partition, slot, candidate) || strcmp(candidate.package.id, id) != 0) continue;
        if (selected < 0 || int32_t(candidate.sequence - best.sequence) > 0) {
            best = candidate;
            selected = slot;
        }
    }
    if (selected < 0) return "no saved miniapp";
    const char *error = ReadSource(partition, selected, best, source);
    if (error) return error;
    *package = best.package;
    return nullptr;
}

extern "C" int miniapp_store_list(miniapp_store_entry_t *entries, int max_entries) {
    if (!entries || max_entries <= 0) return 0;
    std::lock_guard<std::mutex> lock(mutex);
    const auto *partition = Partition();
    if (sealed || !partition) return 0;
    int count = 0;
    const int slots = LibraryMode(partition) ? kLibrarySlots : 2;
    for (int slot = 0; slot < slots && count < max_entries; ++slot) {
        Header candidate{};
        if (!ReadSlot(partition, slot, candidate)) continue;
        bool merged = false;
        for (int i = 0; i < count; ++i) {
            if (strcmp(entries[i].package.id, candidate.package.id) != 0) continue;
            if (int32_t(candidate.sequence - entries[i].sequence) > 0) {
                entries[i].package = candidate.package;
                entries[i].sequence = candidate.sequence;
            }
            merged = true;
            break;
        }
        if (!merged) {
            entries[count].package = candidate.package;
            entries[count].sequence = candidate.sequence;
            ++count;
        }
    }
    std::sort(entries, entries + count, [](const miniapp_store_entry_t &a,
                                           const miniapp_store_entry_t &b) {
        return int32_t(b.sequence - a.sequence) < 0;
    });
    return count;
}

extern "C" bool miniapp_store_remove(const char *id) {
    if (!id || !*id) return false;
    std::lock_guard<std::mutex> lock(mutex);
    if (sealed) return false;
    const auto *partition = Partition();
    if (!partition) return false;
    bool removed = false;
    const int slots = LibraryMode(partition) ? kLibrarySlots : 2;
    for (int slot = 0; slot < slots; ++slot) {
        Header header{};
        if (!ReadSlot(partition, slot, header, false) || strcmp(header.package.id, id) != 0) continue;
        if (esp_partition_erase_range(partition, slot * SlotSize(partition), kSector) == ESP_OK)
            removed = true;
    }
    return removed;
}

extern "C" bool miniapp_store_clear(void) {
    std::lock_guard<std::mutex> lock(mutex);
    sealed = true;
    const auto *partition = Partition();
    if (!partition) return true;
    const int slots = LibraryMode(partition) ? kLibrarySlots : 2;
    for (int slot = 0; slot < slots; ++slot) {
        if (esp_partition_erase_range(partition, slot * SlotSize(partition), kSector) != ESP_OK)
            return false;
    }
    return true;
}
