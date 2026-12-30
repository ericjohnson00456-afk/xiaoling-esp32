"""Generate one local pairing marker before the first firmware build."""

import os
import secrets
from pathlib import Path

path = Path(__file__).resolve().parents[2] / "main/boards/mac-voice-esp32/pairing.h"
os.umask(0o077)
try:
    with path.open("x", encoding="ascii") as f:
        f.write('#pragma once\n#define MAC_PAIR_HEX "' + secrets.token_hex(16) + '"\n')
    print("已创建配对文件，请重新构建此板型。")
except FileExistsError:
    print("保留现有配对文件。")
