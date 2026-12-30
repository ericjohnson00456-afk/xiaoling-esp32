// All VM entry points, including RPC, are serialized on the AppKit main thread.
#include "miniapp_actions.h"
static size_t used;
static void *limited(void *ctx, void *ptr, size_t old, size_t n) {
    if (!ptr)
        old = 0;
    if (!n) {
        free(ptr);
        used -= old;
        return NULL;
    }
    if (n > 262144 || used - old > 262144 - n)
        return NULL;
    void *out = realloc(ptr, n);
    if (out)
        used = used - old + n;
    return out;
}
static int nowLua(lua_State *vm) {
    lua_pushinteger(vm, time(NULL));
    return 1;
}
static int dateLua(lua_State *vm) {
    time_t t = time(NULL) + 28800;
    struct tm v;
    gmtime_r(&t, &v);
    const int values[] = {v.tm_year + 1900, v.tm_mon + 1, v.tm_mday, v.tm_hour,
                          v.tm_min,         v.tm_sec,     v.tm_wday, 28800};
    const char *keys[] = {"year", "month", "day", "hour", "min", "sec", "wday", "utc_offset"};
    lua_newtable(vm);
    for (int i = 0; i < 8; i++) {
        lua_pushinteger(vm, values[i]);
        lua_setfield(vm, -2, keys[i]);
    }
    return 1;
}
static char nullValue;
static void pushValue(lua_State *vm, id v, int depth) {
    if (depth > 12 || !lua_checkstack(vm, 5))
        luaL_error(vm, "JSON depth");
    if ([v isKindOfClass:NSDictionary.class]) {
        lua_newtable(vm);
        for (NSString *key in v) {
            pushValue(vm, v[key], depth + 1);
            lua_setfield(vm, -2, key.UTF8String);
        }
    } else if ([v isKindOfClass:NSArray.class]) {
        lua_newtable(vm);
        int i = 0;
        for (id item in v) {
            pushValue(vm, item, depth + 1);
            lua_rawseti(vm, -2, ++i);
        }
    } else if ([v isKindOfClass:NSString.class])
        lua_pushstring(vm, [v UTF8String]);
    else if ([v isKindOfClass:NSNumber.class]) {
        if (CFGetTypeID((__bridge CFTypeRef)v) == CFBooleanGetTypeID())
            lua_pushboolean(vm, [v boolValue]);
        else if ([v doubleValue] == [v longLongValue])
            lua_pushinteger(vm, [v longLongValue]);
        else
            lua_pushnumber(vm, [v doubleValue]);
    } else
        lua_pushlightuserdata(vm, &nullValue);
}
static id readValue(lua_State *vm, int index, int depth, int *budget) {
    if (depth > 12 || --*budget < 0 || !lua_checkstack(vm, 5))
        return nil;
    index = lua_absindex(vm, index);
    switch (lua_type(vm, index)) {
    case LUA_TBOOLEAN:
        return (lua_toboolean(vm, index) ? @YES : @NO);
    case LUA_TNUMBER:
        return isfinite(lua_tonumber(vm, index)) ? @(lua_tonumber(vm, index)) : nil;
    case LUA_TSTRING: {
        size_t n;
        const char *s = lua_tolstring(vm, index, &n);
        if (n > 16384 || (*budget -= (int)n) < 0)
            return nil;
        return [[NSString alloc] initWithBytes:s length:n encoding:NSUTF8StringEncoding];
    }
    case LUA_TTABLE: {
        NSMutableDictionary *dict = [NSMutableDictionary new];
        NSMutableArray *list = [NSMutableArray new];
        size_t length = lua_rawlen(vm, index);
        if (length > 1024)
            return nil;
        lua_pushnil(vm);
        while (lua_next(vm, index)) {
            if (length) {
                if (!lua_isinteger(vm, -2) || lua_tointeger(vm, -2) < 1 ||
                    lua_tointeger(vm, -2) > length)
                    return nil;
            } else {
                if (lua_type(vm, -2) != LUA_TSTRING)
                    return nil;
                id k = readValue(vm, -2, depth + 1, budget),
                   v = readValue(vm, -1, depth + 1, budget);
                if (!k || !v)
                    return nil;
                dict[k] = v;
            }
            lua_pop(vm, 1);
        }
        for (int i = 1; i <= length; i++) {
            lua_rawgeti(vm, index, i);
            id value = readValue(vm, -1, depth + 1, budget);
            lua_pop(vm, 1);
            if (!value)
                return nil;
            [list addObject:value];
        }
        return length ? (id)list : dict;
    }
    case LUA_TNIL:
    case LUA_TLIGHTUSERDATA:
        return NSNull.null;
    default:
        return nil;
    }
}
static NSData *encode(id v) {
    return [NSJSONSerialization dataWithJSONObject:v
                                           options:NSJSONWritingFragmentsAllowed
                                             error:NULL];
}
static int encodeLua(lua_State *vm) {
    int budget = 16384;
    id obj = readValue(vm, 1, 0, &budget);
    NSData *data = obj ? encode(obj) : nil;
    if (!data || data.length > 16384)
        return luaL_error(vm, "invalid JSON");
    lua_pushlstring(vm, data.bytes, data.length);
    return 1;
}
static int decodeLua(lua_State *vm) {
    size_t len;
    const char *s = luaL_checklstring(vm, 1, &len);
    if (len > 16384)
        return luaL_error(vm, "JSON too long");
    id obj = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:s length:len]
                                             options:NSJSONReadingFragmentsAllowed
                                               error:NULL];
    if (!obj)
        return luaL_error(vm, "invalid JSON");
    pushValue(vm, obj, 0);
    return 1;
}
static void libraries(lua_State *vm) {
    lua_newtable(vm);
    lua_pushcfunction(vm, nowLua);
    lua_setfield(vm, -2, "now");
    lua_pushcfunction(vm, dateLua);
    lua_setfield(vm, -2, "localtime");
    lua_setglobal(vm, "clock");
    lua_newtable(vm);
    lua_pushcfunction(vm, encodeLua);
    lua_setfield(vm, -2, "encode");
    lua_pushcfunction(vm, decodeLua);
    lua_setfield(vm, -2, "decode");
    lua_pushlightuserdata(vm, &nullValue);
    lua_setfield(vm, -2, "null");
    lua_setglobal(vm, "json");
}
