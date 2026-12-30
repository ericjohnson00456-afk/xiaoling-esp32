#!/bin/bash
set -eu
cd "$(dirname "$0")"
umask 077
mkdir -p .build private
cd .build
lua=../../../components/lua/src
graphics=../../../main/miniapp
json=../../../managed_components/espressif__cjson/cJSON
test -f "$json/cJSON.c" || { echo '请先构建板端固件以安装 cJSON'; exit 1; }
touch sdkconfig.h
cc -O2 -I. -I"$lua" -I"$graphics" -I"$json" -c "$lua/"*.c "$graphics/miniapp_lua_screen.c" "$graphics/miniapp_actions.c" "$json/cJSON.c"
cc -O2 -I. -I"$lua" -I"$graphics" -I"$json" -fobjc-arc -framework Cocoa ../runtime.m ./*.o -o MacMiniapp
