#include "miniapp_builtin.h"
#include "miniapp_builtin_lua.h"

#include "miniapp_store.h"
#include "system/md5.h"
#include <nvs.h>
#include <cstdio>
#include <cstring>

namespace {
bool SaveBuiltin(const char* id, const char* name, const char* source) {
    miniapp_package_t package{};
    std::snprintf(package.id, sizeof(package.id), "%s", id);
    std::snprintf(package.name, sizeof(package.name), "%s", name);
    std::snprintf(package.version, sizeof(package.version), "2");
    package.size = static_cast<uint32_t>(std::strlen(source));
    uint8_t digest[16];
    Md5::Digest(source, package.size, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i)
        std::snprintf(package.hash + i * 2, 3, "%02x", digest[i]);
    return miniapp_store_save(&package, source) == nullptr;
}
} // namespace

void miniapp_seed_builtin_apps() {
    if (!miniapp_store_supported()) return;
    nvs_handle_t handle = 0;
    if (nvs_open("terminal", NVS_READWRITE, &handle) != ESP_OK) return;
    uint8_t seeded = 0;
    if (nvs_get_u8(handle, "seeded3", &seeded) == ESP_OK && seeded) {
        nvs_close(handle);
        return;
    }
    const bool ok = SaveBuiltin("builtin.clock", "计时器", kBuiltinClockSource) &&
                    SaveBuiltin("builtin.snake", "贪吃蛇", kBuiltinSnakeSource);
    if (ok) {
        nvs_set_u8(handle, "seeded3", 1);
        nvs_commit(handle);
    }
    nvs_close(handle);
}
