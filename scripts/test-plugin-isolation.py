"""실제 설치 플러그인 워커의 사망·정지에도 프로젝트와 원본이 보존되는지 검사한다."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import signal
import subprocess
import time
import unittest

from evidence.tests import write_unittest_summary

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("native_bridge_tests", ROOT / "scripts/test-native-bridge.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class PluginIsolationTests(module.BridgeTests):
    def seed_plugin(self):
        plugin_path = os.environ.get("AYOTBI_HOST_TEST_PLUGIN", "")
        if not plugin_path:
            self.skipTest("실제 설치 플러그인 경로를 별도로 지정하지 않음")
        self.seed_sample()
        self.stop()
        self.project_file = self.folder / "project.json"
        document = json.loads(self.project_file.read_text())
        document["engine"]["pluginPath"] = plugin_path
        document["engine"]["pluginState"] = "0."
        self.project_file.write_text(json.dumps(document))
        self.start(); self.pair()
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertIsInstance(snapshot["plugin"], dict, snapshot)
        self.assertFalse(snapshot.get("pluginHostError"), snapshot)
        children = subprocess.run(["pgrep", "-P", str(self.process.pid)], capture_output=True, text=True, check=True)
        pids = [int(value) for value in children.stdout.split()]
        self.assertEqual(len(pids), 1, "스캔 프로세스는 끝나고 실행 인스턴스만 남아야 함")
        self.worker_pid = pids[0]
        self.assertNotEqual(self.worker_pid, self.process.pid)
        # GUI 준비 직후 자동 저장이 끝난 상태를 기준으로 삼는다.
        self.project_bytes = self.project_file.read_bytes()
        self.blobs = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in (self.folder / "blobs").iterdir()}
        return snapshot

    def assert_preserved(self):
        self.assertIsNone(self.process.poll())
        self.assertEqual(self.project_file.read_bytes(), self.project_bytes)
        self.assertEqual({path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in (self.folder / "blobs").iterdir()}, self.blobs)
        self.assertEqual(self.request("GET", "/health")[0], 200)

    def test_host_crash_preserves_project_then_remove_and_undo_recreate_worker(self):
        baseline = self.seed_plugin()
        os.kill(self.worker_pid, signal.SIGKILL)
        for _ in range(100):
            snapshot = self.request("GET", "/snapshot")[1]
            if snapshot.get("pluginHostError"):
                break
            time.sleep(0.02)
        self.assertTrue(snapshot.get("pluginHostError"), snapshot)
        self.assertFalse(snapshot["playing"])
        rejected = self.request("POST", "/commands", self.command(baseline["revision"], {"type": "output.setGain", "value": 0.9}, "after-crash"))
        self.assertEqual(rejected[1]["code"], "PLUGIN_HOST_FAILED", rejected)
        self.assert_preserved()
        event_file = self.folder / "host-events/failures.json"
        events = json.loads(event_file.read_text())
        self.assertTrue(events)
        self.assertEqual(set(events[-1]), {"event", "code", "plugin", "at"})
        self.assertEqual(event_file.stat().st_mode & 0o777, 0o600)
        self.apply_completed(baseline["revision"], {"type": "plugin.remove"}, "repair-remove")
        removed = self.request("GET", "/snapshot")[1]
        self.assertIsNone(removed["plugin"])
        self.assertFalse(removed.get("pluginHostError"))
        self.apply_completed(removed["revision"], {"type": "project.undo"}, "repair-undo")
        restored = self.request("GET", "/snapshot")[1]
        self.assertIsInstance(restored["plugin"], dict)
        self.assertEqual(restored["plugin"]["name"], baseline["plugin"]["name"])
        self.assertFalse(restored.get("pluginHostError"))

    def wait_host_failure(self):
        for _ in range(100):
            snapshot = self.request("GET", "/snapshot")[1]
            if snapshot.get("pluginHostError"):
                return snapshot
            time.sleep(0.02)
        self.fail("워커 실패가 제한 시간 안에 표시돼야 함")

    def test_host_crash_keeps_locks_project_id_and_prior_ledger_after_restart(self):
        baseline = self.seed_plugin()
        prior_command = self.command(baseline["revision"], {"type": "output.setGain", "value": 0.35}, "prior-gain")
        prior_result = self.request("POST", "/commands", prior_command)[1]
        self.assertEqual(prior_result["status"], "applied")
        self.apply_completed(prior_result["revision"], {"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": True}, "protect-pad")
        protected = self.request("GET", "/snapshot")[1]
        self.project_bytes = self.project_file.read_bytes()
        os.kill(self.worker_pid, signal.SIGKILL)
        self.wait_host_failure()
        self.assertEqual(self.request("POST", "/commands", prior_command)[1], prior_result)
        stale = self.command(protected["revision"], {"type": "output.setGain", "value": 0.9}, "wrong-project")
        stale["projectId"] = "bridge-" + "f" * 32
        self.assertEqual(self.request("POST", "/commands", stale)[1]["code"], "PROJECT_CONFLICT")
        self.assertEqual(self.request("POST", "/commands", self.command(protected["revision"], {"type": "plugin.remove"}, "locked-remove"))[1]["code"], "LOCKED")
        stopped = self.request("POST", "/commands", self.command(protected["revision"], {"type": "transport.stop"}, "failed-host-stop"))[1]
        self.assertEqual(stopped["status"], "applied")
        self.assertEqual(stopped["revision"], protected["revision"])
        self.assert_preserved()
        self.stop(); self.start(); self.pair()
        reopened = self.request("GET", "/snapshot")[1]
        self.assertEqual(reopened["projectId"], protected["projectId"])
        self.assertEqual(reopened["revision"], protected["revision"])
        self.assertEqual(reopened["locks"], protected["locks"])
        self.assertFalse(reopened.get("pluginHostError"))
        self.assertIsInstance(reopened["plugin"], dict)
        self.assertEqual(self.request("POST", "/commands", prior_command)[1], prior_result)

    def test_host_crash_rejects_ai_and_candidate_without_persisting_cached_state(self):
        baseline = self.seed_plugin()
        os.kill(self.worker_pid, signal.SIGKILL)
        self.wait_host_failure()
        plan = {"format": "ayotbi.ai-plan", "schemaVersion": 1, "requestId": "after-host-death",
                "projectId": baseline["projectId"], "expectedRevision": baseline["revision"],
                "operations": [{"type": "output.setGain", "value": 0.9}]}
        operations = [{"type": "project.applyAiPlan", "plan": plan},
                      {"type": "branch.generate", "padIndex": 0, "startBar": 0, "barCount": 1, "seed": 12}]
        for index, operation in enumerate(operations):
            response = self.request("POST", "/commands", self.command(baseline["revision"], operation, f"failed-plan-{index}"))
            self.assertEqual(response[1]["code"], "PLUGIN_HOST_FAILED", response)
        self.assert_preserved()

    def test_host_death_after_save_failure_preserves_readonly_recovery_boundary(self):
        baseline = self.seed_plugin()
        pending = self.folder / "project.pending.json"
        pending.mkdir()
        (pending / "preserve").write_text("prevent replacement")
        try:
            response = self.request("POST", "/commands", self.command(baseline["revision"], {"type": "output.setGain", "value": 0.45}, "disk-failure"))
            self.assertEqual(response[1]["code"], "SAVE_FAILED", response)
            self.assertTrue(self.request("GET", "/snapshot")[1]["recoveryRequired"])
            os.kill(self.worker_pid, signal.SIGKILL)
            snapshot = self.wait_host_failure()
            stopped = self.request("POST", "/commands", self.command(snapshot["revision"], {"type": "transport.stop"}, "readonly-stop"))[1]
            self.assertEqual(stopped["status"], "applied")
            rejected = self.request("POST", "/commands", self.command(snapshot["revision"], {"type": "output.setGain", "value": 0.9}, "readonly-edit"))[1]
            self.assertEqual(rejected["code"], "RECOVERY_REQUIRED")
            self.assert_preserved()
        finally:
            (pending / "preserve").unlink()
            pending.rmdir()

    def test_host_hang_during_state_capture_has_deadline_and_preserves_project(self):
        baseline = self.seed_plugin()
        os.kill(self.worker_pid, signal.SIGSTOP)
        began = time.monotonic()
        response = self.request("POST", "/commands", self.command(baseline["revision"], {"type": "output.setGain", "value": 0.9}, "after-hang"))
        self.assertLess(time.monotonic() - began, 4.5)
        self.assertEqual(response[1]["code"], "PLUGIN_HOST_FAILED", response)
        self.assert_preserved()
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["revision"], baseline["revision"])
        self.assertAlmostEqual(snapshot["outputGain"], baseline["outputGain"])
        self.assertTrue(snapshot.get("pluginHostError"))


if __name__ == "__main__":
    names = [name for name in dir(PluginIsolationTests) if name.startswith("test_host_")]
    result = unittest.TextTestRunner(verbosity=2).run(unittest.TestSuite(PluginIsolationTests(name) for name in names))
    write_unittest_summary(result, ROOT / "build/evidence/native-plugin-isolation-tests.json")
    raise SystemExit(0 if result.wasSuccessful() else 1)
