#pragma once
#include "ui/nav_stack.h"

class TerminalPresenter {
public:
    static const UiNavScreen& Screen();
    static void HandleKey(const char* key);
    static void RequestRefresh();
};
