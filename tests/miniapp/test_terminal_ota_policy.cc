#include "ota/terminal_ota_policy.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

static std::string ReadSource(const char* path) {
    std::ifstream file(path, std::ios::binary);
    assert(file.good());
    return std::string(std::istreambuf_iterator<char>(file), {});
}
static bool Contains(const std::string& source, const char* needle) {
    return source.find(needle) != std::string::npos;
}

int main(int argc, char** argv) {
    using namespace TerminalOtaPolicy;
    assert(!CanRequest(true, false, false, true));
    assert(!CanRequest(false, true, false, true));
    assert(!CanRequest(false, false, true, true));
    assert(!CanRequest(false, false, false, false));
    assert(CanRequest(false, false, false, true));

    assert(ShouldResetTerminalState(true, true, false));
    assert(ShouldResetTerminalState(true, false, true));
    assert(!ShouldResetTerminalState(true, false, false));
    assert(!ShouldResetTerminalState(false, true, false));

    assert(!ShouldShowOtaUi(true));
    assert(ShouldShowOtaUi(false));
    assert(AutoConfirmAppUpdate(true));
    assert(!AutoConfirmAppUpdate(false));

    // Simulate terminal OTA request -> complete/failed -> retry without getting stuck.
    bool running=false, upgrading=false, checking=false, wifi=true;
    assert(CanRequest(running, upgrading, checking, wifi));
    checking=true;
    assert(!CanRequest(running, upgrading, checking, wifi));
    // CompleteOtaFlow resets CheckingUpdate or Upgrading to Idle on terminal.
    assert(ShouldResetTerminalState(true, checking, upgrading));
    checking=false;
    assert(CanRequest(running, upgrading, checking, wifi));
    // Failure after UpgradeFirmware returns false leaves Upgrading; completion resets it.
    upgrading=true;
    assert(ShouldResetTerminalState(true, checking, upgrading));
    upgrading=false;
    assert(CanRequest(running, upgrading, checking, wifi));

    // Wiring guard: reverting any of these calls in production OTA changes
    // terminal behavior and must fail this regression test.
    const std::string ota = ReadSource(argc > 1 ? argv[1] : "../../main/application_ota.cc");
    assert(Contains(ota, "TerminalOtaPolicy::CanRequest("));
    assert(Contains(ota, "TerminalOtaPolicy::ShouldResetTerminalState("));
    assert(Contains(ota, "TerminalOtaPolicy::AutoConfirmAppUpdate("));
    assert(Contains(ota, "TerminalOtaPolicy::ShouldShowOtaUi("));
    assert(Contains(ota, "TerminalPresenter::RequestRefresh();"));

    puts("terminal OTA policy passed");
    return 0;
}
