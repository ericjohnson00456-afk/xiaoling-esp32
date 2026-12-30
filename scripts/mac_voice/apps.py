"""Bridge verified MCP packages to a local, restricted Lua process over USB."""

import hashlib
import json
import os
import re
import select
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.parse import urlsplit

import requests

ROOT = Path(__file__).resolve().parent
BINARY = ROOT / ".build/MacMiniapp"
PRIVATE = ROOT / "private"
DOMAINS = ("iflyos.cn", "listenai.com", "xfyun.cn", "iflytek.com")


def source(pkg):
    url = pkg["url"]
    u = urlsplit(url)
    host = u.hostname or ""
    if (
        u.scheme != "https"
        or u.username is not None
        or u.password is not None
        or u.port not in (None, 443)
        or (
            host != "iflyos-external.oss-cn-shanghai.aliyuncs.com"
            and not any(host == d or host.endswith("." + d) for d in DOMAINS)
        )
    ):
        print("拒绝未知小应用来源", u.scheme[:8], ascii(host[:100]), flush=True)
        raise ValueError("unapproved source")
    size = pkg["size"]
    if type(size) is not int or not 1 <= size <= 65536:
        raise ValueError("invalid source length")
    deadline = time.monotonic() + 7
    data = bytearray()
    with requests.Session() as client:
        client.trust_env = False
        with client.get(url, stream=True, allow_redirects=False, timeout=(3, 4)) as res:
            if res.status_code != 200:
                print("小应用下载状态", res.status_code, flush=True)
                raise ValueError("download failed")
            for part in res.iter_content(8192):
                if time.monotonic() > deadline or len(data) + len(part) > size:
                    raise ValueError("source budget exceeded")
                data.extend(part)
    if len(data) != size or hashlib.md5(data, usedforsecurity=False).hexdigest() != pkg["hash"]:
        raise ValueError("package size or digest mismatch")
    data.decode("utf-8")
    return data


def read(child, timeout):
    if not select.select([child.stdout], [], [], timeout)[0]:
        raise TimeoutError("runtime did not respond")
    return json.loads(child.stdout.readline(65536))


def stop(child):
    if child is None:
        return
    try:
        child.stdin.close()
    except BrokenPipeError:
        pass
    try:
        child.wait(timeout=1)
    except subprocess.TimeoutExpired:
        child.kill()
        child.wait()
    child.stdout.close()


def reply(port, number, ok, message):
    data = message.encode()
    if len(data) > 2048 or not data or b"\0" in data:
        data, ok = b"invalid response size", False
    for offset in range(0, len(data), 44):
        flag = "+" if offset + 44 < len(data) else ("Y" if ok else "N")
        port.write(
            f"xlack {number} {offset} {flag} {data[offset : offset + 44].hex()}\r\n".encode()
        )
        if flag == "+":
            time.sleep(0.115)


class Apps:
    def __init__(self):
        self.child = self.pkg = None
        self.installs = 0

    def close(self):
        stop(self.child)
        self.child = self.pkg = None

    def poll(self, port):
        if self.child and self.child.poll() is not None:
            self.close()
            port.write(b"xlack closed\r\n")
            print("小应用已关闭", flush=True)

    def install(self, pkg):
        if (
            self.child
            and self.child.poll() is None
            and self.pkg
            and all(pkg[k] == self.pkg[k] for k in ("id", "version", "hash", "size"))
        ):
            return True, "miniapp already installed"
        started = time.monotonic()
        data = source(pkg)
        return self.launch(pkg, data, deadline=started + 14)

    def preview(self, title, data):
        if self.pkg and self.pkg.get("id") != "local:preview":
            return
        self.launch(
            {
                "name": title + " · 本地模板",
                "id": "local:preview",
                "version": "1",
                "size": len(data),
                "hash": "",
            },
            data,
            local=True,
        )

    def launch(self, pkg, data, local=False, deadline=None):
        PRIVATE.mkdir(exist_ok=True, mode=0o700)
        with tempfile.TemporaryDirectory(dir=PRIVATE) as tmp:
            path = Path(tmp) / "app.lua"
            path.write_bytes(data)
            name = "".join(c for c in pkg["name"] if c.isprintable())[:60]
            child = subprocess.Popen(
                [BINARY, path, name],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                env={"LANG": "en_US.UTF-8", "PATH": "/usr/bin:/bin"},
            )
            try:
                first = read(child, max(0, deadline - time.monotonic()) if deadline else 14)
                if not first.get("ready"):
                    error = first.get("error", "")
                    print(
                        "启动失败",
                        re.findall(
                            r"app\.lua:\d+|instruction limit|memory|nil value|present", error
                        ),
                        flush=True,
                    )
                    raise ValueError("app failed to render first frame")
                if child.poll() is not None:
                    raise ValueError("app exited during startup")
                os.replace(path, PRIVATE / "last.lua")
            except BaseException:
                stop(child)
                raise
        self.close()
        self.child = child
        self.pkg = {k: pkg[k] for k in ("name", "id", "version", "hash", "size")}
        if local:
            print("已从本地模板生成", pkg["name"], "。如收到云端应用将自动替换。", flush=True)
        else:
            self.installs += 1
            print("已校验并打开云端小应用", len(data), "字节", flush=True)
        return True, "miniapp installed"

    def call(self, op, params):
        if op == "install":
            return self.install(params)
        if op == "exit":
            self.close()
            return True, "miniapp exited"
        if not self.child or self.pkg["id"] == "local:preview":
            return (True, '{"running":false}') if op == "describe" else (False, "not running")
        packet = json.dumps(dict(params, op=op), ensure_ascii=False, separators=(",", ":")).encode()
        if len(packet) >= 16382:
            raise ValueError("request too long")
        self.child.stdin.write(packet + b"\n")
        self.child.stdin.flush()
        try:
            result = read(self.child, 2)
        except (TimeoutError, ValueError):
            self.child.kill()
            raise
        if op == "describe":
            result.update(running=True, app={k: self.pkg[k] for k in ("name", "id", "version")})
            return True, json.dumps(result, ensure_ascii=False, separators=(",", ":"))
        ok = result.get("ok") is True
        return ok, str(result.get("message") or ("ok" if ok else "action failed"))

    def handle(self, port, line):
        match = re.fullmatch(
            rb"XL_APP (\d{1,10}) (install|describe|action|exit) (\d+) (.*)", line.rstrip(b"\r\n")
        )
        if not match:
            return
        seq, op, n, data = match.groups()
        print("收到小聆小应用请求", op.decode(), flush=True)
        try:
            if len(data) != int(n):
                raise ValueError("damaged serial frame")
            ok, text = self.call(op.decode(), json.loads(data))
        except (
            ValueError,
            TypeError,
            KeyError,
            OSError,
            subprocess.SubprocessError,
            requests.RequestException,
        ) as exc:
            print("小应用执行失败", type(exc).__name__, flush=True)
            ok, text = False, "Mac runtime failed to process request"
        reply(port, int(seq), ok, text)
