#!/bin/sh
set -eu
repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work_dir=$(mktemp -d)
trap 'rm -rf "$work_dir"' EXIT HUP INT TERM
cjson_dir="${CJSON_DIR:-$repo_dir/managed_components/espressif__cjson/cJSON}"
if [ ! -f "$cjson_dir/cJSON.c" ]; then
    cjson_dir="${IDF_PATH:?请先配置固件依赖或设置 CJSON_DIR}/components/json/cJSON"
fi
cc -std=c11 -Wall -Wextra -Werror -I"$repo_dir/main/miniapp" -I"$cjson_dir" \
    "$repo_dir/tests/miniapp/test_actions.c" "$repo_dir/main/miniapp/miniapp_actions.c" \
    "$cjson_dir/cJSON.c" -lm -o "$work_dir/actions"
cc -std=c11 -Wall -Wextra -Werror -I"$repo_dir/main/miniapp" \
    "$repo_dir/tests/miniapp/test_synth.c" "$repo_dir/main/miniapp/miniapp_synth.c" \
    -lm -o "$work_dir/synth"
c++ -std=c++17 -Wall -Wextra -Werror -I"$repo_dir/main/miniapp" \
    "$repo_dir/tests/miniapp/test_hls_playlist.cc" -o "$work_dir/hls"
"$work_dir/actions"
"$work_dir/synth"
"$work_dir/hls"

# Compile the production runtime against the embedded Lua sources. These stubs
# stop at the RTOS/network boundary; they do not validate scheduling or hardware.
mkdir -p "$work_dir/include/freertos"
for header in sdkconfig.h esp_heap_caps.h esp_log.h esp_http_client.h esp_crt_bundle.h \
    freertos/FreeRTOS.h freertos/queue.h freertos/semphr.h freertos/task.h freertos/idf_additions.h; do
    printf '#include "runtime_host.h"\n' > "$work_dir/include/$header"
done
cc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
    -I"$work_dir/include" -I"$repo_dir/tests/miniapp" -I"$repo_dir/main/miniapp" \
    -I"$repo_dir/components/lua/src" -I"$cjson_dir" \
    "$repo_dir/tests/miniapp/test_runtime.c" "$repo_dir/components/lua/src/"*.c \
    "$repo_dir/main/miniapp/miniapp_lua_screen.c" \
    "$repo_dir/main/miniapp/miniapp_actions.c" "$cjson_dir/cJSON.c" \
    -lm -o "$work_dir/runtime"
"$work_dir/runtime"

mkdir -p "$work_dir/luaobj"
for src in "$repo_dir/components/lua/src/"*.c; do
    cc -std=c11 -O1 -I"$repo_dir/components/lua/src" -c "$src" -o "$work_dir/luaobj/$(basename "$src" .c).o"
done
c++ -std=c++17 -Wall -Wextra -Werror -I"$repo_dir/main/miniapp" -I"$repo_dir/components/lua/src" \
    "$repo_dir/tests/miniapp/test_builtin_apps.cc" "$work_dir/luaobj/"*.o -lm -o "$work_dir/builtin_apps"
"$work_dir/builtin_apps"

# Run the production flash store against a NOR-flash model, with the actual MD5 implementation.
mkdir -p "$work_dir/store_include"
printf '#define CONFIG_MINIAPP 1\n#define CONFIG_MINIAPP_SOURCE_MAX_BYTES 65536\n' > "$work_dir/store_include/sdkconfig.h"
for header in esp_crc.h esp_heap_caps.h esp_partition.h; do
    printf '#include "store_host.h"\n' > "$work_dir/store_include/$header"
done
printf 'typedef int nvs_handle_t;\n#define ESP_OK 0\n#define NVS_READWRITE 1\nint nvs_open(const char*,int,nvs_handle_t*);\nint nvs_get_u8(nvs_handle_t,const char*,uint8_t*);\nint nvs_set_u8(nvs_handle_t,const char*,uint8_t);\nint nvs_commit(nvs_handle_t);\nvoid nvs_close(nvs_handle_t);\n' > "$work_dir/store_include/nvs.h"
# OpenSSL only implements the host ROM boundary; production uses esp_rom_md5.
c++ -std=c++17 -Wall -Wextra -Werror \
    -I"$work_dir/store_include" -I"$repo_dir/tests/host" -I"$repo_dir/tests/miniapp" \
    -I"$repo_dir/main" $(pkg-config --cflags openssl) \
    "$repo_dir/tests/miniapp/test_store.cc" $(pkg-config --libs openssl) -o "$work_dir/store"
"$work_dir/store"
c++ -std=c++17 -Wall -Wextra -Werror \
    -I"$work_dir/store_include" -I"$repo_dir/tests/host" -I"$repo_dir/tests/miniapp" \
    -I"$repo_dir/main" $(pkg-config --cflags openssl) \
    "$repo_dir/tests/miniapp/test_terminal_store.cc" $(pkg-config --libs openssl) -o "$work_dir/terminal_store"
"$work_dir/terminal_store"
c++ -std=c++17 -Wall -Wextra -Werror \
    -I"$work_dir/store_include" -I"$repo_dir/tests/host" -I"$repo_dir/tests/miniapp" \
    -I"$repo_dir/main" $(pkg-config --cflags openssl) \
    "$repo_dir/tests/miniapp/test_builtin_seed.cc" $(pkg-config --libs openssl) -o "$work_dir/builtin_seed"
"$work_dir/builtin_seed"
c++ -std=c++17 -Wall -Wextra -Werror -I"$repo_dir/main" \
    "$repo_dir/tests/miniapp/test_terminal_ota_policy.cc" -o "$work_dir/terminal_ota_policy"
"$work_dir/terminal_ota_policy" "$repo_dir/main/application_ota.cc"
python3 -m unittest discover -s "$repo_dir/tests/miniapp" -p 'test_serial.py'
