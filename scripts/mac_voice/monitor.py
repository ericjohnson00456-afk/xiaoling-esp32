"""Read only selected status messages. Never store unfiltered serial traffic."""

import glob
import html
import ipaddress
import os
import re
import time
from pathlib import Path
from urllib.parse import urlsplit

import serial

ROOT = Path(__file__).resolve().parent

ports = glob.glob("/dev/cu.usbserial-*")
PORT = ports[0] if len(ports) == 1 else None
(ROOT / "private").mkdir(mode=0o700, exist_ok=True)
os.umask(0o077)
INFO = ROOT / "private" / "board-ip"
PAGE = ROOT / "private" / "小聆绑定.html"
TAGS = (
    "小聆 WebSocket 传输层已连接",
    "小聆 WebSocket 断开",
    "Guru Meditation",
    "stack overflow",
    "abort()",
    "Brownout",
    "rst:0x",
)


def handle(raw):
    line = re.sub(r"\x1b\[[0-9;]*m", "", raw.decode(errors="ignore")).strip()
    match = re.search(r"(?:Got IP: *|sta ip: *|ip: *)(\d+\.\d+\.\d+\.\d+)", line)
    if match:
        addr = ipaddress.ip_address(match[1])
        if addr.is_private and not addr.is_unspecified and str(addr) != "192.168.4.1":
            INFO.write_text(str(addr))
            return "ip"
    activation = re.search(r"显示激活码: *(\d{4,12})", line)
    if activation:
        url = line.partition("二维码 URL: ")[2].strip()
        if url and urlsplit(url).scheme in ("https", "http"):
            body = f"""<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="referrer" content="no-referrer"><meta name="viewport" content="width=device-width">
<meta http-equiv="refresh" content="25"><title>小聆 AI 设备绑定</title>
<style>body{{font:18px -apple-system,sans-serif;background:#eff4f7;color:#112436;text-align:center;display:grid;place-items:center;min-height:96vh}}main{{background:white;padding:30px 50px;border-radius:22px;box-shadow:0 8px 50px #20374712}}h1{{font-size:25px;margin:0}}p{{font-size:16px;color:#425665}}img{{display:block;object-fit:contain;margin:auto;width:min(40vh,380px);height:min(40vh,380px)}}strong{{display:block;font-size:44px;letter-spacing:10px;margin:4px 0}}small{{font-size:13px;color:#526676}}</style>
<main><h1>用微信扫一扫绑定小聆 AI</h1><p>打开手机微信，点右上角的 ＋，选择「扫一扫」</p>
<img src="{html.escape(url, quote=True)}" alt="设备二维码未加载，请检查联网状态">
<p>若页面提示填写设备码，请输入</p><strong>{activation[1]}</strong>
<small>ESP32　·　{time.strftime("%H:%M:%S")} 获取　·　请勿分享此页面</small></main></html>"""
            PAGE.write_text(body)
        return "activation"
    if ("设备绑定成功" in line or "小聆 WebSocket 传输层已连接" in line) and PAGE.exists():
        PAGE.write_text(
            '<!doctype html><meta charset="utf-8"><title>小聆 AI</title><p style="font:28px -apple-system;text-align:center;margin-top:35vh">小聆 AI 已绑定，可以关闭此页。</p>'
        )
    return next((tag for tag in TAGS if tag in line), None)


def connect(port=PORT):
    if not port:
        raise ValueError("请用 --port 指定串口")
    uart = serial.Serial(port=None, baudrate=115200, timeout=0.3, exclusive=True)
    uart.dtr = False
    uart.rts = False
    uart.port = port
    uart.open()
    return uart


def reboot(uart):
    uart.dtr = False
    uart.rts = True
    time.sleep(0.12)
    uart.rts = False
