"""Offline Mac integration tests. Requires the runtime built by build.sh."""

import hashlib
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch

import apps
import templates

COUNTER = b"""
local n=0
function on_start() screen.begin(0); screen.text('test',4,4,0xffffff);screen.present() end
function on_tick(t) end
function on_button_click(id) n=n+1 end
function get_state() return json.encode({count=n}) end
function get_actions()
 return {set={description='set',parameters={value={type='integer',minimum=1,maximum=99,required=true}}}}
end
function on_action(name,args) n=args.value;return {ok=true,message='updated'} end
"""


def pkg(src=COUNTER):
    return {
        "id": "test",
        "version": "1",
        "name": "Local test",
        "size": len(src),
        "hash": hashlib.md5(src, usedforsecurity=False).hexdigest(),
        "url": "https://example.listenai.com/test",
    }


class TestApps(unittest.TestCase):
    def test_download(self):
        with self.assertRaises(ValueError):
            apps.source(dict(pkg(), url="https://example.listenai.com.invalid/test"))
        response = MagicMock(status_code=200)
        response.iter_content.return_value = [COUNTER]
        with patch("requests.Session.get") as get:
            get.return_value.__enter__.return_value = response
            self.assertEqual(apps.source(pkg()), COUNTER)
            for invalid in [{"hash": "0" * 32}, {"size": 1}, {"size": 65537}]:
                with self.assertRaises(ValueError):
                    apps.source(dict(pkg(), **invalid))
            response.status_code = 302
            with self.assertRaises(ValueError):
                apps.source(pkg())

    def test_frames(self):
        p = io.BytesIO()
        msg = "测试" * 64
        apps.reply(p, 12, True, msg)
        out = b""
        for frame in p.getvalue().splitlines():
            self.assertLess(len(frame), 128)
            _cmd, _num, pos, flag, block = frame.split()
            self.assertEqual(int(pos), len(out))
            out += bytes.fromhex(block.decode())
        self.assertEqual(flag, b"Y")
        self.assertEqual(out.decode(), msg)

    def test_templates(self):
        message = {"data": {"sub": "iat", "is_last": True, "text": "请做一个蓝色计数器，按键加三"}}
        raw = b"WS RX text[0]: " + json.dumps(message).encode()
        title, source = templates.generate(templates.final_text(raw))
        self.assertEqual(title, "计数器")
        self.assertIn(b"0x76C5FF,3", source)
        self.assertIn(b",1500\n", templates.generate("创建25分钟倒计时")[1])
        self.assertEqual("随机骰子", templates.generate("生成一个骰子")[0])
        self.assertIsNone(templates.generate("计数器是什么"))
        self.assertEqual(templates.final_text(raw[:-2]), "")
        message["data"]["is_last"] = False
        self.assertEqual(
            templates.final_text(b"WS RX text[0]: " + json.dumps(message).encode()), ""
        )

    def test_app(self):
        runtime = apps.Apps()
        self.addCleanup(runtime.close)
        with tempfile.TemporaryDirectory() as folder, patch.object(apps, "PRIVATE", Path(folder)):
            with patch.object(apps, "source", return_value=COUNTER):
                self.assertTrue(runtime.install(pkg())[0])

            def count():
                result = json.loads(runtime.call("describe", {})[1])
                self.assertTrue(result["running"])
                return json.loads(result["state"])["count"]

            self.assertEqual(count(), 0)
            self.assertTrue(runtime.call("button", {})[0])
            self.assertEqual(count(), 1)

            def action(n):
                return runtime.call("action", {"action": "set", "arguments": {"value": n}})[0]

            self.assertFalse(action("10"))
            self.assertFalse(action(100))
            self.assertTrue(action(42))
            for invalid in [
                b"while true do end",
                b"function on_tick() end",
                b'io.open("bad")',
                b'local t = string.rep("x", 500000)',
            ]:
                with (
                    patch.object(apps, "source", return_value=invalid),
                    self.assertRaises(ValueError),
                ):
                    runtime.install(pkg(invalid))
                self.assertEqual(count(), 42)
                self.assertEqual((Path(folder) / "last.lua").read_bytes(), COUNTER)
            self.assertTrue(runtime.call("exit", {})[0])
            self.assertFalse(json.loads(runtime.call("describe", {})[1])["running"])


if __name__ == "__main__":
    unittest.main()
