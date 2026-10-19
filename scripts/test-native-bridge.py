"""실제 브리지 프로세스의 권한·명령·저장·재시작 경계를 검사한다."""
import http.client
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

from evidence.tests import write_unittest_summary

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build/native/AyotbiBridge_artefacts/Debug/Ayotbi Bridge.app/Contents/MacOS/Ayotbi Bridge"
ORIGIN = "https://phase0.example"


class BridgeTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="ayotbi-bridge-test-")
        self.folder = Path(self.temporary.name)
        self.process = None
        self.token = ""
        self.start()

    def tearDown(self):
        self.stop()
        self.temporary.cleanup()

    def start(self, use_device=False):
        arguments = [str(BINARY), "--state-dir", str(self.folder), "--origin", ORIGIN, "--no-window"]
        if not use_device:
            arguments.append("--no-audio-device")
        self.process = subprocess.Popen(
            arguments,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        for _ in range(100):
            if self.process.poll() is not None:
                self.fail("브리지 시작 실패")
            try:
                if self.request("GET", "/health")[0] == 200:
                    return
            except OSError:
                pass
            time.sleep(0.1)
        self.fail("브리지 시작 시간 초과")

    def stop(self):
        if self.process is not None:
            self.process.terminate()
            self.process.wait(timeout=10)
            self.process = None

    def request(self, method, path, body=None, origin=ORIGIN, extra_headers=None):
        connection = http.client.HTTPConnection("127.0.0.1", 45821, timeout=8)
        headers = {"Origin": origin, "Content-Type": "application/json", "Authorization": "Bearer " + self.token}
        headers.update(extra_headers or {})
        connection.request(method, path, json.dumps(body) if body is not None else None, headers)
        response = connection.getresponse()
        data = response.read()
        result = (response.status, json.loads(data) if data else None, dict(response.getheaders()))
        connection.close()
        return result

    def pair(self):
        code = json.loads((self.folder / "pairing.json").read_text())["code"]
        status, body, _ = self.request("POST", "/pair", {"protocolVersion": 1, "code": code})
        self.assertEqual(status, 200)
        self.token = body["token"]

    def command(self, revision, operation, command_id="test-1"):
        return {"protocolVersion": 1, "commandId": command_id, "expectedRevision": revision, "operation": operation}

    def test_origin_session_and_pairing_are_independent(self):
        denied = self.request("GET", "/health", origin="https://untrusted.example")
        self.assertEqual(denied[0], 403)
        self.assertEqual(denied[1]["message"], "허용하지 않은 사이트입니다.")
        self.assertEqual(self.request("GET", "/snapshot")[0], 401)
        self.assertEqual(self.request("OPTIONS", "/commands")[0], 204)
        self.assertEqual(self.request("GET", "/health", extra_headers={"Host": "untrusted.example"})[0], 403)
        self.assertEqual(self.request("POST", "/pair", {"protocolVersion": 1, "code": "wrong"})[0], 401)
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[0], 200)
        self.assertEqual(os.stat(self.folder / "pairing.json").st_mode & 0o777, 0o600)

    def test_command_replay_conflict_undo_and_restart(self):
        self.pair()
        command = self.command(0, {"type": "output.setGain", "value": 0.4})
        status, result, _ = self.request("POST", "/commands", command)
        self.assertEqual((status, result["revision"]), (200, 1))
        self.assertEqual(self.request("POST", "/commands", command)[1], result)
        self.assertEqual(self.request("GET", "/commands/test-1")[1], result)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.5}, "stale"))[0], 409)
        self.assertEqual(self.request("POST", "/commands", self.command(1, {"type": "output.setGain", "value": 0.6}))[1]["code"], "COMMAND_ID_REUSED")
        self.assertEqual(self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "undo"))[0], 200)
        self.assertAlmostEqual(self.request("GET", "/snapshot")[1]["outputGain"], 0.2, places=5)
        self.stop()
        self.start()
        self.assertEqual(self.request("GET", "/snapshot")[0], 401)
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 2)
        self.assertEqual(self.request("POST", "/commands", command)[1], result)

    def test_invalid_commands_never_change_the_project(self):
        self.pair()
        for operation in [
            {"type": "output.setGain", "value": -0.1},
            {"type": "output.setGain", "value": "0.5"},
            {"type": "output.setGain", "value": True},
            {"type": "sample.choose", "path": "/private/secret"},
            {"type": "shell.execute", "command": "arbitrary"},
            {"type": "plugin.setParameter", "index": 0.5, "value": 0.2},
        ]:
            self.assertEqual(self.request("POST", "/commands", self.command(0, operation))[0], 400)
        invalid_version = self.command(0, {"type": "transport.stop"}) | {"protocolVersion": 2}
        self.assertEqual(self.request("POST", "/commands", invalid_version)[0], 400)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "transport.play"}))[1]["code"], "SAMPLE_REQUIRED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_corrupt_document_is_preserved(self):
        self.stop()
        source = '{"storageVersion": 99, "original": "preserve me"}'
        (self.folder / "project.json").write_text(source)
        self.start()
        self.pair()
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.4}))[1]["code"], "RECOVERY_REQUIRED")
        self.assertEqual((self.folder / "project.json").read_text(), source)

    def test_pairing_attempts_are_limited(self):
        for _ in range(5):
            self.assertEqual(self.request("POST", "/pair", {"protocolVersion": 1, "code": "wrong"})[0], 401)
        self.assertEqual(self.request("POST", "/pair", {"protocolVersion": 1, "code": "wrong"})[0], 429)

    def test_device_start_does_not_block_connection_server(self):
        self.stop()
        started = time.monotonic()
        self.start(use_device=True)
        self.assertLess(time.monotonic() - started, 3)
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[0], 200)


if __name__ == "__main__":
    program = unittest.main(verbosity=2, exit=False)
    write_unittest_summary(program.result, ROOT / "build/evidence/native-tests.json")
    raise SystemExit(0 if program.result.wasSuccessful() else 1)
