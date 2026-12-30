"""MacBook 内置麦克风 / 扬声器 <-> 同一私人热点上的小聆 ESP32。"""

import argparse
import ipaddress
import queue
import socket
import time
import wave
from pathlib import Path

import sounddevice as sd

BASE = Path(__file__).resolve().parent
PAIR = (
    (BASE.parents[1] / "main/boards/mac-voice-esp32/pairing.h").read_text().split('"')[1].encode()
)
PORT = 35921
RATE = 16000
FRAME = 320
assert len(PAIR) == 32


def device(kind):
    for i, dev in enumerate(sd.query_devices()):
        if "MacBook" in dev["name"] and dev["max_" + kind + "_channels"]:
            sd.check_input_settings(
                device=i, channels=1, dtype="int16", samplerate=RATE
            ) if kind == "input" else sd.check_output_settings(
                device=i, channels=1, dtype="int16", samplerate=RATE
            )
            return i
    raise RuntimeError("找不到 MacBook 内置音频设备，请检查系统设置")


def run(args):
    ip = ipaddress.IPv4Address(args.ip)
    if not (ip.is_private and not ip.is_unspecified and not ip.is_multicast):
        raise ValueError("只允许连接私有局域网地址")
    mic_q = queue.Queue(5)
    playback = bytearray()
    stats = {"replies": 0, "mic": 0, "down": 0, "signal": 0}

    def record(data, frames, timing, status):
        if not mic_q.full():
            mic_q.put_nowait(bytes(data))

    def render(data, frames, timing, status):
        n = min(len(playback), len(data))
        data[:n] = bytes(playback[:n])
        del playback[:n]
        if n < len(data):
            data[n:] = bytes(len(data) - n)

    test = None
    if args.wav:
        with wave.open(args.wav, "rb") as f:
            assert (f.getframerate(), f.getnchannels(), f.getsampwidth()) == (RATE, 1, 2)
            test = f.readframes(f.getnframes())
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.connect((str(ip), PORT))
    sock.settimeout(0.007)
    start = time.monotonic()
    next_ping = last_ack = next_data = last_speaker = 0
    mic = speaker = None
    connected = listening = False
    seq = offset = 0
    print(f"小聆  ·  {ip}  ·  Ctrl+C 结束", flush=True)
    try:
        while (not args.seconds or time.monotonic() - start < args.seconds) and not (
            getattr(args, "stop", None) and args.stop.is_set()
        ):
            now = time.monotonic()
            if now >= next_ping:
                sock.send(PAIR + b"H\0")
                next_ping = now + 0.10
            try:
                packet = sock.recv(1024)
            except (TimeoutError, ConnectionRefusedError):
                packet = b""
            if packet.startswith(PAIR) and len(packet) >= 34:
                kind = packet[32:33]
                if kind in (b"I", b"L") and len(packet) == 34:
                    stats["replies"] += 1
                    if not connected:
                        print("已连到 ESP32，局域网音频通道就绪。", flush=True)
                    connected = True
                    last_ack = now
                    listening = kind == b"L"
                elif kind == b"S" and 34 < len(packet) <= 674 and len(packet) % 2 == 0:
                    last_speaker = now
                    stats["down"] += len(packet) - 34
                    if any(packet[34:]):
                        stats["signal"] += 1
                    if not args.silent:
                        if speaker is None:
                            speaker = sd.RawOutputStream(
                                device=device("output"),
                                channels=1,
                                samplerate=RATE,
                                dtype="int16",
                                blocksize=FRAME,
                                callback=render,
                            )
                            speaker.start()
                        if len(playback) > 9600:
                            del playback[:6400]
                        playback.extend(packet[34:])
            if now - last_ack > 1.1:
                listening = False
                if connected:
                    print("连接中断，已停止采集，正在重连…", flush=True)
                    connected = False
            if not connected and last_ack == 0 and now - start > 5:
                print("未收到回应。请核对 ESP32 地址、同一热点和局域网访问权限。", flush=True)
                last_ack = -1
            active = listening and now - last_speaker > 0.18 and not args.receive_only
            if test is not None:
                if active and now >= next_data and offset < len(test):
                    mic_q.put_nowait(test[offset : offset + 640].ljust(640, b"\0"))
                    next_data = max(next_data + 0.020, now + 0.014)
                    offset += 640
            elif active and mic is None:
                print("正在聆听，请说话…", flush=True)
                mic = sd.RawInputStream(
                    device=device("input"),
                    channels=1,
                    samplerate=RATE,
                    dtype="int16",
                    blocksize=FRAME,
                    callback=record,
                )
                mic.start()
            elif not active and mic is not None:
                mic.close()
                mic = None
                print("麦克风已关闭", flush=True)
            while not mic_q.empty():
                data = mic_q.get_nowait()
                if active:
                    seq = (seq + 1) % 256
                    sock.send(PAIR + b"M" + bytes([seq]) + data)
                    stats["mic"] += 1
    finally:
        if mic:
            mic.close()
        if speaker:
            speaker.close()
        sock.close()
        print(
            "状态回应 {replies} 次，麦克风上行 {mic} 帧，返回 {down} 字节，含信号 {signal} 帧。".format(
                **stats
            ),
            flush=True,
        )
    return stats


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("ip")
    parser.add_argument("--seconds", type=float, default=0)
    parser.add_argument("--receive-only", action="store_true")
    parser.add_argument("--silent", action="store_true")
    parser.add_argument("--wav", help="仅使用本地测试语音，不开启麦克风")
    try:
        run(parser.parse_args())
    except KeyboardInterrupt:
        pass
