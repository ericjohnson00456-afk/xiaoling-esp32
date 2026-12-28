#include "../../main/miniapp/miniapp_builtin.cc"
#include <cassert>
#include <map>
#include <string>

namespace {
std::map<std::string,std::string> saved;
bool save_fails=false;
int save_calls=0;
uint8_t seeded_flag=0;
bool nvs_present=true;
}

bool miniapp_store_supported(void) { return true; }
bool miniapp_store_has_app(void) { return !saved.empty(); }
const char *miniapp_store_save(const miniapp_package_t *p, const char *source) {
    ++save_calls;
    if (save_fails) return "flash full";
    assert(p && source && p->id[0] && p->version[0]);
    assert(std::string(p->version) == "2");
    saved[p->id]=source;
    return nullptr;
}
const char *miniapp_store_load(miniapp_package_t *, char **) { return "unused"; }
const char *miniapp_store_load_id(const char *, miniapp_package_t *, char **) { return "unused"; }
int miniapp_store_list(miniapp_store_entry_t *, int) { return 0; }
bool miniapp_store_remove(const char *) { return false; }
bool miniapp_store_clear(void) { return true; }

int nvs_open(const char *, int, nvs_handle_t *h) { *h=1; return nvs_present ? ESP_OK : -1; }
int nvs_get_u8(nvs_handle_t, const char *key, uint8_t *value) {
    if (std::string(key)=="seeded3" && seeded_flag) { *value=seeded_flag; return ESP_OK; }
    return -1;
}
int nvs_set_u8(nvs_handle_t, const char *key, uint8_t value) {
    if (std::string(key)=="seeded3") seeded_flag=value;
    return ESP_OK;
}
int nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

int main() {
    // First install fails midway: neither marker nor complete set is committed.
    save_fails=true;
    miniapp_seed_builtin_apps();
    assert(saved.empty() && seeded_flag==0);
    // Retry succeeds and records both built-in apps once.
    save_fails=false;
    save_calls=0;
    miniapp_seed_builtin_apps();
    assert(saved.size()==2 && seeded_flag==1);
    assert(saved.count("builtin.clock") && saved.count("builtin.snake"));
    assert(save_calls==2);
    // Subsequent boots are idempotent and do not rewrite flash.
    miniapp_seed_builtin_apps();
    assert(save_calls==2);
    // Deleting a built-in app persists across reboots; seeding does not recreate it.
    saved.erase("builtin.snake");
    miniapp_seed_builtin_apps();
    assert(saved.size()==1 && saved.count("builtin.clock") && save_calls==2);
    // NVS unavailable keeps RAM-only board boot safe.
    nvs_present=false;
    miniapp_seed_builtin_apps();
    assert(save_calls==2);
    puts("miniapp builtin seed passed");
    return 0;
}
