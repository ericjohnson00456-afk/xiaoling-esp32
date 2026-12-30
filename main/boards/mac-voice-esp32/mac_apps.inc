// Compiled in tool_miniapp.cc to share the upstream argument validators and queue.
// Each connection uses one pending call. Return success only after Mac confirmation.
namespace MacApps {
static std::mutex mutex;
static std::string app_id, app_version, response;
static unsigned serial = 0;
static int state = -1; // idle, waiting, success, error

void Identity(char *id, char *version) {
    std::lock_guard<std::mutex> guard(mutex);
    strcpy(id, app_id.c_str());
    strcpy(version, app_version.c_str());
}

void Receive(const char *line) {
    std::lock_guard<std::mutex> guard(mutex);
    if (!strcmp(line, "closed")) {
        app_id.clear();
        app_version.clear();
        return;
    }
    unsigned number, offset;
    char flag;
    int start = 0;
    if (state != 0 || sscanf(line, "%u %u %c %n", &number, &offset, &flag, &start) != 3 || !start ||
        number != serial || offset != response.size())
        return;
    const char *data = line + start;
    const size_t n = strlen(data);
    if (n % 2 || n != strspn(data, "0123456789abcdef") || offset + n / 2 > 2048)
        return;
    auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (size_t i = 0; i < n; i += 2)
        response.push_back((nibble(data[i]) << 4) | nibble(data[i + 1]));
    if (flag == 'Y')
        state = 1;
    if (flag == 'N')
        state = 2;
}

static void Call(const char *op, const PropertyList &args, McpToolSuccessCallback done) {
    cJSON *obj = cJSON_CreateObject();
    std::string id, version;
    if (!strcmp(op, "install")) {
        for (auto key : {"name", "url", "hash", "version", "id"})
            cJSON_AddStringToObject(obj, key, args[key].value<std::string>().c_str());
        cJSON_AddNumberToObject(obj, "size", args["size"].value<int>());
        id = args["id"].value<std::string>();
        version = args["version"].value<std::string>();
    } else if (!strcmp(op, "action")) {
        cJSON_AddStringToObject(obj, "action", args["action"].value<std::string>().c_str());
        cJSON_AddItemToObject(obj, "arguments",
                              cJSON_Parse(args["arguments"].value<std::string>().c_str()));
    }
    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!json) {
        done(McpTextResult{"out of memory", true});
        return;
    }
    std::string packet(json);
    cJSON_free(json);
    Queue(
        [op, packet = std::move(packet), id, version, done] {
            std::unique_lock<std::mutex> lock(mutex);
            if (state != -1) {
                lock.unlock();
                done(McpTextResult{"Mac busy", true});
                return;
            }
            state = 0;
            ++serial;
            response.clear();
            std::printf("\r\nXL_APP %u %s %u %s\r\n", serial, op, unsigned(packet.size()),
                        packet.c_str());
            std::fflush(stdout);
            for (int i = 0; !state && i < 800; ++i) {
                lock.unlock();
                vTaskDelay(pdMS_TO_TICKS(20));
                lock.lock();
            }
            bool ok = state == 1;
            if (ok && (!strcmp(op, "install") || !strcmp(op, "exit"))) {
                app_id = id;
                app_version = version;
            }
            auto text = state ? std::move(response) : std::string("Mac runtime timeout");
            state = -1;
            lock.unlock();
            std::printf("\r\nXL_RESULT %s %d\r\n", op, int(ok));
            done(McpTextResult{std::move(text), !ok});
        },
        done);
}

static auto Forward(const char *op) {
    return [op](const PropertyList &args, McpToolSuccessCallback done, McpToolErrorCallback) {
        Call(op, args, done);
    };
}
} // namespace MacApps

namespace {
MCP_REGISTER_TOOL(RegisterMacApps, McpToolGroup::kCommon, 110) {
    server.AddAsyncTool(
        "ls.built_in.miniapp_install", "下载、验证并在 Mac 屏幕启动 Lua 小应用。",
        PropertyList({Property("id", kPropertyTypeString), Property("version", kPropertyTypeString),
                      Property("name", kPropertyTypeString), Property("url", kPropertyTypeString),
                      Property("size", kPropertyTypeInteger, 1, MINIAPP_SOURCE_MAX),
                      Property("hash", kPropertyTypeString)}),
        MacApps::Forward("install"), ValidateInstallArguments);
    server.AddAsyncTool("ls.built_in.miniapp_describe", "查询前台小应用的身份、状态和可用操作。",
                        PropertyList(), MacApps::Forward("describe"), ValidateEmptyArguments);
    server.AddAsyncTool("ls.built_in.miniapp_exit", "退出小应用并返回桌面。", PropertyList(),
                        MacApps::Forward("exit"), ValidateEmptyArguments);
    server.AddAsyncTool("ls.built_in.miniapp_action", "根据 miniapp_describe 的声明执行操作。",
                        PropertyList({Property("action", kPropertyTypeString),
                                      Property("arguments", kPropertyTypeJson,
                                               JsonSchema{R"({"type":"object"})"}, true)}),
                        MacApps::Forward("action"), ValidateActionArguments);
}
} // namespace
