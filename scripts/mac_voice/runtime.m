#import <Cocoa/Cocoa.h>
#include "miniapp_lua_screen.h"
#include "lauxlib.h"
#include "lualib.h"

int miniapp_screen_width(void) { return 240; }
int miniapp_screen_height(void) { return 240; }
static miniapp_scene_t back, front;
static lua_State *L;
static NSString *fault;
static BOOL dirty;
#include "helpers.h"
static int present(lua_State *vm) {
    miniapp_scene_copy(&front, &back);
    dirty = YES;
    return 0;
}
static void stopLoop(lua_State *vm, lua_Debug *ar) {
    luaL_error(vm, "Lua instruction limit exceeded");
}
static void check(int rc) {
    if (rc == LUA_OK)
        return;
    const char *message = lua_tostring(L, -1);
    fault = (message ? [NSString stringWithUTF8String:message] : nil) ?: @"Lua 运行出错";

    lua_pop(L, 1);
}
static void invoke(const char *key, int dt) {
    if (fault)
        return;
    lua_getglobal(L, key);
    if (lua_isnil(L, -1) && strcmp(key, "on_tick")) {
        lua_pop(L, 1);
        return;
    }
    if (dt > 0)
        lua_pushinteger(L, dt);
    if (dt < 0)
        lua_pushliteral(L, "function");
    lua_sethook(L, stopLoop, LUA_MASKCOUNT, 250000);
    check(lua_pcall(L, dt != 0, 0, 0));
}
static void loadApp(NSString *file) {
    if (L) {
        invoke("on_exit", 0);
        lua_close(L);
    }
    fault = nil;
    dirty = NO;
    memset(&back, 0, sizeof back);
    memset(&front, 0, sizeof front);
    used = 0;
    L = lua_newstate(limited, NULL);
    luaL_Reg libs[] = {{"_G", luaopen_base},   {"string", luaopen_string}, {"table", luaopen_table},
                       {"math", luaopen_math}, {"utf8", luaopen_utf8},     {NULL, NULL}};
    for (luaL_Reg *r = libs; r->name; r++) {
        luaL_requiref(L, r->name, r->func, 1);
        lua_pop(L, 1);
    }
    for (const char **p = (const char *[]){"dofile", "load", "loadfile", "collectgarbage", "print",
                                           "warn", "pcall", "xpcall", "setmetatable", NULL};
         *p; p++) {
        lua_pushnil(L);
        lua_setglobal(L, *p);
    }
    lua_newtable(L);
    lua_pushcfunction(L, present);
    lua_setfield(L, -2, "present");
    lua_setglobal(L, "screen");
    miniapp_lua_screen_register(L, &back);
    lua_newtable(L);
    lua_pushinteger(L, 240);
    lua_setfield(L, -2, "width");
    lua_pushinteger(L, 240);
    lua_setfield(L, -2, "height");
    lua_pushinteger(L, MINIAPP_API_VERSION);
    lua_setfield(L, -2, "api_version");
    lua_setglobal(L, "app");
    libraries(L);
    NSData *data = [NSData dataWithContentsOfFile:file];
    if (!data || data.length > 65536) {
        fault = @"请检查文件路径和大小（最大 64 KB）";
        return;
    }
    lua_sethook(L, stopLoop, LUA_MASKCOUNT, 500000);
    check(luaL_loadbufferx(L, data.bytes, data.length, "@app.lua", "t"));
    if (!fault)
        check(lua_pcall(L, 0, 0, 0));
    invoke("on_start", 0);
    invoke("on_tick", 20);
    if (!fault && !dirty)
        fault = @"应用尚未调用 screen.present() 提交首帧";
}
static NSColor *rgb(uint32_t c, int a) {
    return [NSColor colorWithSRGBRed:(c >> 16) / 255.0
                               green:((c >> 8) & 255) / 255.0
                                blue:(c & 255) / 255.0
                               alpha:a / 255.0];
}
static void shape(miniapp_shape_t s) {
    CGFloat x = s.x, y = s.y, w = s.w, h = s.h;
    NSBezierPath *p = [NSBezierPath bezierPath];
    BOOL closed = YES;
    switch (s.kind) {
    case MINIAPP_SHAPE_RECT:
        p = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x, y, w, h)
                                            xRadius:s.radius
                                            yRadius:s.radius];
        break;
    case MINIAPP_SHAPE_CIRCLE:
        p = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - w, y - w, 2 * w, 2 * w)];
        break;
    case MINIAPP_SHAPE_LINE:
        closed = NO;
        [p moveToPoint:NSMakePoint(x, y)];
        [p lineToPoint:NSMakePoint(w, h)];
        break;
    case MINIAPP_SHAPE_ARC:
        closed = NO;
        [p appendBezierPathWithArcWithCenter:NSMakePoint(x, y)
                                      radius:w - s.width * .5
                                  startAngle:s.start_angle
                                    endAngle:s.end_angle
                                   clockwise:NO];
        break;
    }
    if (closed && s.fill) {
        [rgb(s.color, s.opacity) setFill];
        [p fill];
    }
    if (s.width) {
        [rgb(closed ? s.border_color : s.color, s.opacity) setStroke];
        p.lineWidth = s.width;
        if (s.rounded)
            p.lineCapStyle = NSLineCapStyleRound;
        [p stroke];
    }
}
static void label(miniapp_text_t t) {
    NSString *str = [NSString stringWithUTF8String:t.text] ?: @"?";
    NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
    ps.alignment = t.align == 1   ? NSTextAlignmentCenter
                   : t.align == 2 ? NSTextAlignmentRight
                                  : NSTextAlignmentLeft;
    ps.lineBreakMode = NSLineBreakByClipping;
    [str drawInRect:NSMakeRect(t.x, t.y, t.width ?: 240 - t.x, 24)
        withAttributes:@{
            NSForegroundColorAttributeName : rgb(t.color, t.opacity),
            NSParagraphStyleAttributeName : ps,
            NSFontAttributeName : [NSFont systemFontOfSize:15 weight:NSFontWeightMedium]
        }];
}
@interface Display : NSView
@end
@implementation Display
- (BOOL)isFlipped {
    return YES;
}
- (void)drawRect:(NSRect)rect {
    [NSGraphicsContext saveGraphicsState];
    NSAffineTransform *tr = [NSAffineTransform transform];
    [tr scaleBy:self.bounds.size.width / 240];
    [tr concat];
    [rgb(front.background, 255) setFill];
    NSRectFill(NSMakeRect(0, 0, 240, 240));
    int i = 0, j = 0;
    while (i < front.shape_count || j < front.text_count) {
        if (i < front.shape_count && (!front.ordered || j == front.text_count ||
                                      front.shapes[i].order < front.texts[j].order))
            shape(front.shapes[i++]);
        else
            label(front.texts[j++]);
    }
    [NSGraphicsContext restoreGraphicsState];
}
@end
static NSDictionary *command;
static NSDictionary *actions;
static int dispatchLua(lua_State *vm) {
    NSString *op = command[@"op"];
    if ([op isEqual:@"action"]) {
        lua_getglobal(vm, "on_action");
        pushValue(vm, command[@"action"], 0);
        pushValue(vm, command[@"arguments"], 0);
        lua_call(vm, 2, 1);
    } else {
        lua_getglobal(vm, [op isEqual:@"actions"] ? "get_actions" : "get_state");
        if (lua_isfunction(vm, -1))
            lua_call(vm, 0, 1);
        else {
            lua_pop(vm, 1);
            lua_pushnil(vm);
        }
    }
    return 1;
}
static id rpc(NSDictionary *request) {
    command = request;
    lua_sethook(L, stopLoop, LUA_MASKCOUNT, 250000);
    lua_pushcfunction(L, dispatchLua);
    int rc = lua_pcall(L, 0, 1, 0), budget = 16384;
    id result = rc ? nil : readValue(L, -1, 0, &budget);
    lua_settop(L, 0);
    return result ?: NSNull.null;
}
static cJSON *tree(id obj) {
    NSData *d = encode(obj);
    return cJSON_ParseWithLength(d.bytes, d.length);
}
static void sendReply(id value) {
    NSData *data = encode(value);
    fwrite(data.bytes, 1, data.length, stdout);
    putchar('\n');
    fflush(stdout);
}
static void process(NSDictionary *req) {
    if ([req[@"op"] isEqual:@"describe"]) {
        sendReply(@{@"state" : rpc(req), @"actions" : actions});
        return;
    }
    if ([req[@"op"] isEqual:@"button"]) {
        invoke("on_button_click", -1);
        sendReply(@{@"ok" : (fault ? @NO : @YES)});
        return;
    }
    if (![req[@"op"] isEqual:@"action"] || ![req[@"action"] isKindOfClass:NSString.class] ||
        ![req[@"arguments"] isKindOfClass:NSDictionary.class]) {
        sendReply(@{});
        return;
    }
    cJSON *decl = tree(actions), *args = tree(req[@"arguments"]);
    BOOL valid = decl && args && !miniapp_action_validate(decl, [req[@"action"] UTF8String], args);
    cJSON_Delete(decl);
    cJSON_Delete(args);
    id answer = valid ? rpc(req) : nil;
    sendReply([answer isKindOfClass:NSDictionary.class]
                  ? answer
                  : @{@"ok" : @NO,
                      @"message" : @"invalid action"});
}

@interface Driver : NSObject <NSApplicationDelegate>
@property(strong) NSWindow *window;
@property(strong) Display *display;
@property double last;
@property double pressed;
@end
@implementation Driver
- (void)tick:(id)sender {
    double now = NSProcessInfo.processInfo.systemUptime;
    if (self.pressed && now - self.pressed >= 3)
        [NSApp terminate:nil];
    int dt = (int)((now - self.last) * 1000);
    if (dt < 1)
        return;
    self.last += dt / 1000.;
    invoke("on_tick", MIN(dt, 200));
    if (fault)
        [NSApp terminate:nil];
    if (dirty) {
        self.display.needsDisplay = YES;
        dirty = NO;
    }
}
- (void)button:(id)sender {
    invoke("on_button_click", -1);
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    self.window =
        [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 448)
                                    styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                              NSWindowStyleMaskMiniaturizable
                                      backing:NSBackingStoreBuffered
                                        defer:NO];
    self.window.releasedWhenClosed = NO;
    self.window.title =
        [NSString stringWithFormat:@"小聆  ·  %@", NSProcessInfo.processInfo.arguments[2]];
    self.display = [[Display alloc] initWithFrame:NSMakeRect(20, 68, 360, 360)];
    self.display.wantsLayer = YES;
    self.display.layer.cornerRadius = 16;
    self.display.layer.masksToBounds = YES;
    [self.window.contentView addSubview:self.display];
    NSButton *button = [NSButton buttonWithTitle:@"功能键  ·  空格"
                                          target:self
                                          action:@selector(button:)];
    button.frame = NSMakeRect(14, 15, 155, 36);
    [self.window.contentView addSubview:button];
    NSTextField *hint = [NSTextField labelWithString:@"长按空格 3 秒退出"];
    hint.frame = NSMakeRect(190, 24, 185, 20);
    hint.alignment = NSTextAlignmentRight;
    hint.textColor = NSColor.secondaryLabelColor;
    [self.window.contentView addSubview:hint];
    [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown | NSEventMaskKeyUp
                                          handler:^NSEvent *(NSEvent *e) {
                                            if (e.keyCode != 49)
                                                return e;
                                            if (e.type == NSEventTypeKeyDown) {
                                                if (!e.isARepeat)
                                                    self.pressed =
                                                        NSProcessInfo.processInfo.systemUptime;
                                            } else if (self.pressed) {
                                                self.pressed = 0;
                                                [self button:nil];
                                            }
                                            return nil;
                                          }];
    NSMenu *bar = [NSMenu new];
    NSMenuItem *item = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    NSMenu *menu = [NSMenu new];
    [menu addItemWithTitle:@"关闭窗口" action:@selector(performClose:) keyEquivalent:@"w"];
    [menu addItemWithTitle:@"退出小应用" action:@selector(terminate:) keyEquivalent:@"q"];
    item.submenu = menu;
    NSApp.mainMenu = bar;
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.window display];
    self.last = NSProcessInfo.processInfo.systemUptime;
    [NSTimer scheduledTimerWithTimeInterval:.02
                                     target:self
                                   selector:@selector(tick:)
                                   userInfo:nil
                                    repeats:YES];
    sendReply(@{@"ready" : @YES});
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      char buf[16384];
      while (fgets(buf, sizeof buf, stdin)) {
          @autoreleasepool {
              NSData *d = [NSData dataWithBytes:buf length:strlen(buf)];
              id obj = [NSJSONSerialization JSONObjectWithData:d options:0 error:NULL];
              if ([obj isKindOfClass:NSDictionary.class])
                  dispatch_sync(dispatch_get_main_queue(), ^{
                    process(obj);
                  });
          }
      }
      dispatch_async(dispatch_get_main_queue(), ^{
        [NSApp terminate:nil];
      });
    });
}
- (void)applicationWillResignActive:(NSNotification *)n {
    self.pressed = 0;
}
- (void)applicationWillTerminate:(NSNotification *)n {
    invoke("on_exit", 0);
    lua_close(L);
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app {
    return YES;
}
@end
int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc != 3)
            return 2;
        loadApp([NSString stringWithUTF8String:argv[1]]);
        if (fault) {
            sendReply(
                @{@"ready" : @NO,
                  @"error" : [fault substringToIndex:MIN(fault.length, 140)]});
            return 1;
        }
        id result = rpc(@{@"op" : @"actions"});
        cJSON *decl = tree(result);
        actions = decl && miniapp_actions_valid(decl) ? result : @{};
        cJSON_Delete(decl);
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        Driver *driver = [Driver new];
        app.delegate = driver;
        [app run];
        (void)driver.window;
        return 0;
    }
}
