#pragma once

namespace TerminalOtaPolicy {

inline bool CanRequest(bool task_running, bool upgrading, bool checking_update,
                       bool wifi_connected) {
    return !task_running && !upgrading && !checking_update && wifi_connected;
}

inline bool ShouldResetTerminalState(bool terminal, bool checking_update, bool upgrading) {
    return terminal && (checking_update || upgrading);
}

inline bool ShouldShowOtaUi(bool terminal) {
    return !terminal;
}

inline bool AutoConfirmAppUpdate(bool terminal) {
    return terminal;
}

} // namespace TerminalOtaPolicy
