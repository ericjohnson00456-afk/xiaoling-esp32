"""Run a Mac audio bridge and deliver device-originated TTS replies over USB."""

import argparse
import os
import subprocess
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import urlsplit

import requests

import apps
import bridge
import monitor
import templates


# The local UART carries short-lived cloud links. Never print them or persist raw logs.
def play_reply(url):
    u = urlsplit(url)
    host = u.hostname or ""
    if (
        u.scheme not in ("https", "http")
        or u.username
        or u.password
        or u.port not in (None, 80, 443)
        or not any(
            host == d or host.endswith("." + d)
            for d in ["iflyos.cn", "listenai.com", "xfyun.cn", "iflytek.com"]
        )
    ):
        print("未播放，需确认小聆回复域名", host[:80], flush=True)
        return False
    print("正在接收小聆回复", host, flush=True)
    with requests.Session() as session, tempfile.TemporaryDirectory() as folder:
        session.trust_env = False
        file = Path(folder) / "voice.mp3"
        with session.get(url, stream=True, timeout=(6, 15), allow_redirects=False) as response:
            print(
                "语音响应",
                response.status_code,
                response.headers.get("Content-Type", "")[:35],
                flush=True,
            )
            if response.status_code != 200:
                return False
            with file.open("wb") as out:
                for block in response.iter_content(8192):
                    if out.tell() + len(block) > 8 * 1024 * 1024:
                        return False
                    out.write(block)
        n = file.stat().st_size
        if n < 128:
            return False
        print("播放回复", n, "字节", flush=True)
        rc = subprocess.run(
            ["/usr/bin/afplay", str(file)], timeout=180, check=False, stderr=subprocess.DEVNULL
        ).returncode
        if rc != 0:
            return False
    print("小聆回复已播完。再短按 BOOT 可继续提问。", flush=True)
    return True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default=monitor.PORT)
    parser.add_argument("--wav", help="合成的测试语音 WAV，16 kHz 单声道")
    parser.add_argument("--reset", action="store_true")
    parser.add_argument("--seconds", type=int, default=0)
    parser.add_argument("--local-preview", action="store_true", help="用本地模板预览部分生成请求")
    opt = parser.parse_args()
    if not opt.port:
        parser.error("请连接 USB 或用 --port 指定串口")
    if not apps.BINARY.is_file():
        parser.error("请先运行 bash scripts/mac_voice/build.sh")
    if opt.wav and not opt.seconds:
        opt.seconds = 240
    os.umask(0o077)
    runtime = apps.Apps()
    player = ThreadPoolExecutor(1)
    installed_at = None

    def play(url):
        try:
            play_reply(url)
        except (ValueError, OSError, subprocess.SubprocessError, requests.RequestException) as exc:
            print("语音播放失败", type(exc).__name__, flush=True)

    launched = ready = False
    status = monitor.ROOT / "private" / "running"
    status.write_text("STARTING")
    deadline = time.monotonic() + opt.seconds if opt.seconds else None
    asked = 0
    wake_at = None
    stats = {}
    stop = threading.Event()
    voice_thread = None

    def audio(ip):
        try:
            args = argparse.Namespace(
                ip=ip, seconds=0, silent=False, receive_only=False, wav=opt.wav, stop=stop
            )
            stats.update(bridge.run(args))
        except (
            OSError,
            RuntimeError,
            bridge.sd.PortAudioError,
            bridge.wave.Error,
            AssertionError,
            ValueError,
        ) as exc:
            print("音频桥启动失败，请检查音频权限。", type(exc).__name__, flush=True)
            stop.set()

    print("正在通过 USB 连接 ESP32，串口打开时开发板可能重启。", flush=True)
    try:
        with monitor.connect(opt.port) as uart:
            uart.timeout = 0.25
            if opt.reset:
                monitor.reboot(uart)
            else:
                uart.write(b"\r\nxlack closed\r\n")
            last = time.monotonic()
            while not stop.is_set() and (not deadline or time.monotonic() < deadline):
                runtime.poll(uart)
                if installed_at and time.monotonic() - installed_at > 18:
                    break
                if wake_at and time.monotonic() >= wake_at:
                    uart.write(b"\r\ntest wake xiaoling\r\n")
                    asked = 1
                    wake_at = None
                data = uart.readline(16384)
                if opt.local_preview and b"WS RX text[0]" in data:
                    try:
                        preview = templates.generate(templates.final_text(data))
                        if preview:
                            runtime.preview(*preview)
                    except (ValueError, OSError, subprocess.SubprocessError) as exc:
                        print("本地预览未启动", type(exc).__name__, flush=True)
                if data.startswith(b"XL_RESULT "):
                    print(
                        "板端已确认操作" if data.strip().endswith(b" 1") else "板端操作失败",
                        flush=True,
                    )
                    continue
                if data.startswith(b"XL_APP "):
                    runtime.handle(uart, data)
                    if opt.wav and runtime.installs:
                        installed_at = time.monotonic()
                    continue
                if b"Device capabilities reported successfully" in data:
                    print("云端已接收设备能力", flush=True)
                if b"Device capabilities report failed" in data:
                    print("能力上报失败", flush=True)
                if opt.wav:
                    for marker in (
                        b"Unknown tool",
                        b"tools/call",
                        b"miniapp_",
                        b"memory allocation",
                        b"Error",
                        b"error code",
                    ):
                        if marker in data:
                            print("诊断", marker.decode(), flush=True)

                if not data:
                    if not launched and time.monotonic() - last > 12 and monitor.INFO.exists():
                        data = ("Got IP: " + monitor.INFO.read_text().strip()).encode()
                    else:
                        continue
                if data.startswith(b"XL_VOICE_REPLY "):
                    try:
                        _, size, payload = data.strip().split(b" ", 2)
                        if len(payload) == int(size):
                            player.submit(play, payload.decode())

                        else:
                            print("回复播放未完成。", flush=True)
                    except (ValueError, RuntimeError) as exc:
                        print("语音下载或播放失败", type(exc).__name__, flush=True)

                    continue
                if b"MacVoice IAT bytes=" in data:
                    print("平台已返回非空语音识别结果", flush=True)
                if b"WS" in data and b"ok=1" in data and opt.wav and asked == 1:
                    print("语音已送达板端 WebSocket 发送接口", flush=True)
                    asked = 2
                event = monitor.handle(data)
                if event == "ip" and not launched:
                    voice_thread = threading.Thread(
                        target=audio, args=(monitor.INFO.read_text().strip(),), daemon=True
                    )
                    voice_thread.start()
                    launched = True
                if event == "activation":
                    print("请用手机微信扫描设备二维码", flush=True)
                    if monitor.PAGE.exists():
                        subprocess.run(["open", str(monitor.PAGE)], check=False)
                if event == "小聆 WebSocket 传输层已连接":
                    ready = True
                    status.write_text("READY")
                    print("小聆云端已连接。请短按 BOOT，等“正在聆听”再说话。", flush=True)
                    if opt.wav and not asked:
                        wake_at = time.monotonic() + 7
                if event in (
                    "abort()",
                    "Guru Meditation",
                    "stack overflow",
                    "Brownout",
                    "小聆 WebSocket 断开",
                ):
                    print("设备状态", event, flush=True)
                if event == "小聆 WebSocket 断开":
                    status.write_text("OFFLINE")
                if event == "rst:0x" and ready:
                    runtime.close()
                    status.write_text("RESTART")
                    print("检测到板子重新启动", flush=True)
                    ready = False
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        runtime.close()
        player.shutdown(wait=True)
        status.unlink(missing_ok=True)
        if voice_thread:
            voice_thread.join(2)
    if opt.wav and not runtime.installs:
        raise SystemExit(2)
    if opt.wav and not stats.get("mic", 0):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
