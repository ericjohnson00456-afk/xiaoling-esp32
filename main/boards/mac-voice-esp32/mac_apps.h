#pragma once
#include <string>

namespace MacApps {
// Only fixed-format, hexadecimal responses are accepted on the shell channel.
void Receive(const char *line);
void Identity(char *id, char *version);
} // namespace MacApps
