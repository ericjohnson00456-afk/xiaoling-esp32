#include "../../main/miniapp/miniapp_store.cc"
#include <cassert>
#include <vector>

namespace {
esp_partition_t partition{0x88000};
std::vector<uint8_t> flash(partition.size, 0xff);
int64_t remaining = -1;
bool present = true;
}

const esp_partition_t *esp_partition_find_first(int, int, const char *) {
    return present ? &partition : nullptr;
}
esp_err_t esp_partition_read(const esp_partition_t *, size_t offset, void *data, size_t size) {
    assert(offset + size <= flash.size());
    memcpy(data, flash.data() + offset, size);
    return ESP_OK;
}
esp_err_t esp_partition_write(const esp_partition_t *, size_t offset, const void *data, size_t size) {
    assert(offset + size <= flash.size());
    const auto *bytes = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < size; ++i) {
        if (remaining == 0) return ESP_FAIL;
        if (remaining > 0) --remaining;
        assert((flash[offset + i] & bytes[i]) == bytes[i]);
        flash[offset + i] &= bytes[i];
    }
    return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *, size_t offset, size_t size) {
    assert(offset % kSector == 0 && size % kSector == 0 && offset + size <= flash.size());
    for (size_t i = 0; i < size; ++i) {
        if (remaining == 0) return ESP_FAIL;
        if (remaining > 0) --remaining;
        flash[offset + i] = 0xff;
    }
    return ESP_OK;
}
void *heap_caps_malloc(size_t size, int) { return malloc(size); }
uint32_t esp_crc32_le(uint32_t crc, const uint8_t *data, uint32_t size) {
    crc = ~crc;
    while (size--) {
        crc ^= *data++;
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
    }
    return ~crc;
}

static miniapp_package_t Package(const char *source, const char *id, const char *version = "1") {
    miniapp_package_t package{};
    snprintf(package.id, sizeof(package.id), "%s", id);
    snprintf(package.name, sizeof(package.name), "%s", id);
    snprintf(package.version, sizeof(package.version), "%s", version);
    package.size = strlen(source);
    uint8_t digest[16];
    Md5::Digest(source, package.size, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i) snprintf(package.hash + 2 * i, 3, "%02x", digest[i]);
    return package;
}

static void ExpectApp(const char *id, const char *source) {
    miniapp_package_t package{};
    char *loaded = nullptr;
    assert(!miniapp_store_load_id(id, &package, &loaded));
    assert(strcmp(package.id, id) == 0 && strcmp(loaded, source) == 0);
    free(loaded);
}

int main() {
    assert(miniapp_store_supported());
    const char *sources[10];
    char source_text[10][48];
    for (int i = 0; i < 10; ++i) {
        snprintf(source_text[i], sizeof(source_text[i]), "function on_start() return %d end", i);
        sources[i] = source_text[i];
    }
    for (int i = 0; i < 7; ++i) {
        char id[16];
        snprintf(id, sizeof(id), "app%d", i);
        auto p = Package(sources[i], id);
        assert(!miniapp_store_save(&p, sources[i]));
    }
    miniapp_store_entry_t entries[16];
    int count = miniapp_store_list(entries, 16);
    assert(count == 7);
    for (int i = 0; i < 7; ++i) {
        char id[16];
        snprintf(id, sizeof(id), "app%d", i);
        ExpectApp(id, sources[i]);
    }
    // Updating one app changes its version without growing the library.
    const char *v2 = "function on_start() return 99 end";
    auto updated = Package(v2, "app3", "2");
    assert(!miniapp_store_save(&updated, v2));
    count = miniapp_store_list(entries, 16);
    assert(count == 7);
    ExpectApp("app3", v2);
    assert(strcmp(entries[0].package.id, "app3") == 0);
    // Filling beyond capacity evicts the oldest app, not the most recently updated one.
    auto p8 = Package(sources[8], "app8");
    assert(!miniapp_store_save(&p8, sources[8]));
    count = miniapp_store_list(entries, 16);
    assert(count == 7);
    ExpectApp("app8", sources[8]);
    ExpectApp("app3", v2);
    char *evicted = nullptr;
    miniapp_package_t package{};
    assert(miniapp_store_load_id("app0", &package, &evicted) != nullptr);
    assert(evicted == nullptr);
    // A browser-style remove only drops the requested app.
    assert(miniapp_store_remove("app5"));
    char *loaded = nullptr;
    assert(miniapp_store_load_id("app5", &package, &loaded) != nullptr);
    assert(loaded == nullptr);
    assert(miniapp_store_list(entries, 16) == 6);
    assert(miniapp_store_save(&p8, sources[8]) == nullptr);
    // Interrupted update keeps the previous committed version.
    const auto baseline = flash;
    const auto p8new = Package(v2, "app8", "2");
    remaining = 4096;
    assert(miniapp_store_save(&p8new, v2));
    remaining = -1;
    flash = baseline;
    ExpectApp("app8", sources[8]);
    puts("miniapp terminal multi-app store passed");
}
