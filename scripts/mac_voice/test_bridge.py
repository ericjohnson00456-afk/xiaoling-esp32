"""本地回环验证。不打开麦克风，不向外部网络发送数据。"""

import argparse
import socket
import tempfile
import threading
import wave
from pathlib import Path

import bridge
from bridge import PAIR, PORT


def test():
    seen = []

    def server(s):
        s.settimeout(2)
        while True:
            data, addr = s.recvfrom(1500)
            if data[32:33] == b"H":
                s.sendto(b"_" * 32 + b"L\0", addr)
                if len(seen) < 6:
                    s.sendto(PAIR + b"L\0", addr)
                else:
                    s.sendto(PAIR + b"I\0", addr)
                    break
            elif data[32:33] == b"M":
                seen.append(data)
                if len(seen) == 6:
                    for pkt in seen:
                        s.sendto(PAIR + b"S" + pkt[33:], addr)

    with (
        tempfile.TemporaryDirectory() as root,
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock,
    ):
        sock.bind(("127.0.0.1", PORT))
        t = threading.Thread(target=server, args=(sock,))
        t.start()
        path = Path(root) / "test.wav"
        audio = b"\x02\x00" * 320 * 6
        with wave.open(str(path), "wb") as out:
            out.setparams((1, 2, 16000, 0, "NONE", ""))
            out.writeframes(audio)
        stats = bridge.run(
            argparse.Namespace(
                ip="127.0.0.1", seconds=0.75, wav=str(path), receive_only=False, silent=True
            )
        )
        t.join(2)
        assert len(seen) == 6 and b"".join(f[34:] for f in seen) == audio
        assert stats["signal"] == 6 and stats["down"] == len(audio) and stats["mic"] == 6
        print("双向帧长、顺序和数据一致")


if __name__ == "__main__":
    test()
