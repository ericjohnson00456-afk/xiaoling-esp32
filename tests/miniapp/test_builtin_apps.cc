#include "miniapp_builtin_lua.h"
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#include <cassert>
#include <cstdio>
#include <cstring>

static int presents, texts, rects;
static int l_begin(lua_State*) { return 0; }
static int l_present(lua_State*) { ++presents; return 0; }
static int l_rect(lua_State* L) {
    int x=(int)luaL_checkinteger(L,1), y=(int)luaL_checkinteger(L,2);
    int w=(int)luaL_checkinteger(L,3), h=(int)luaL_checkinteger(L,4);
    (void)luaL_checkinteger(L,5);
    assert(x>=0 && y>=0 && w>0 && h>0 && x+w<=160 && y+h<=128);
    ++rects; return 0;
}
static int l_text(lua_State* L) {
    size_t len=0; luaL_checklstring(L,1,&len); assert(len<=63);
    int x=(int)luaL_checkinteger(L,2), y=(int)luaL_checkinteger(L,3);
    (void)luaL_checkinteger(L,4);
    assert(x>=0 && x<160 && y>=0 && y<=112);
    if (lua_istable(L,5)) {
        lua_getfield(L,5,"width");
        if (!lua_isnil(L,-1)) { int w=(int)luaL_checkinteger(L,-1); assert(w>=0 && x+w<=160); }
        lua_pop(L,1);
    }
    ++texts; return 0;
}
static int l_clock_now(lua_State* L) { lua_pushnil(L); return 1; }

static bool call0(lua_State* L, const char* name) {
    lua_getglobal(L,name); if (!lua_isfunction(L,-1)) { lua_pop(L,1); return true; }
    if (lua_pcall(L,0,0,0)!=0) { fprintf(stderr,"%s: %s\n",name,lua_tostring(L,-1)); return false; }
    return true;
}
static void setup(lua_State* L) {
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop(L, 1);
    lua_newtable(L); lua_pushcfunction(L,l_begin); lua_setfield(L,-2,"begin");
    lua_pushcfunction(L,l_present); lua_setfield(L,-2,"present");
    lua_pushcfunction(L,l_rect); lua_setfield(L,-2,"rect");
    lua_pushcfunction(L,l_text); lua_setfield(L,-2,"text");
    lua_setglobal(L,"screen");
    lua_newtable(L); lua_pushcfunction(L,l_clock_now); lua_setfield(L,-2,"now");
    lua_setglobal(L,"clock");
}
static lua_State* load(const char* source) {
    lua_State* L=luaL_newstate(); setup(L);
    assert(luaL_loadbuffer(L,source,strlen(source),"builtin")==0);
    assert(lua_pcall(L,0,0,0)==0);
    return L;
}
static void tick(lua_State* L, int count) {
    for (int i=0;i<count;++i) {
        lua_getglobal(L,"on_tick"); lua_pushinteger(L,20);
        assert(lua_pcall(L,1,0,0)==0);
    }
}
static void click(lua_State* L, const char* id) {
    lua_getglobal(L,"on_button_click"); lua_pushstring(L,id);
    assert(lua_pcall(L,1,0,0)==0);
}
int main() {
    presents=texts=rects=0;
    lua_State* clock=load(kBuiltinClockSource);
    assert(call0(clock,"on_start"));
    int p=presents, t=texts;
    tick(clock,50); assert(presents==p); // stopped stopwatch does not redraw
    click(clock,"function"); tick(clock,100);
    assert(presents>p && texts>t);
    click(clock,"function"); click(clock,"up"); tick(clock,20);
    lua_close(clock);

    presents=texts=rects=0;
    lua_State* snake=load(kBuiltinSnakeSource);
    assert(call0(snake,"on_start"));
    assert(presents>=1 && rects>=176 && texts>=1);
    p=presents;
    tick(snake,300);
    assert(presents>p);
    click(snake,"down"); click(snake,"right"); click(snake,"up"); click(snake,"left");
    tick(snake,100);
    click(snake,"function");
    lua_close(snake);
    puts("miniapp builtin apps passed");
    return 0;
}
