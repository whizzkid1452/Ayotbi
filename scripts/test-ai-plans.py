"""실제 네이티브 계획의 원자성·잠금·중복·복구를 검사한다. 공급자 호출은 하지 않는다."""
import importlib.util
import json
import os
from pathlib import Path
import time
import unittest

from evidence.tests import write_unittest_summary

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("native_bridge_tests", ROOT / "scripts/test-native-bridge.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class AiPlanTests(module.BridgeTests):
    def plan_command(self, operations, command_id="ai-plan", project_id=None, revision=None):
        snapshot = self.request("GET", "/snapshot")[1]
        revision = snapshot["revision"] if revision is None else revision
        return self.command(revision, {"type": "project.applyAiPlan", "plan": {
            "format": "ayotbi.ai-plan", "schemaVersion": 1, "requestId": command_id,
            "projectId": project_id or snapshot["projectId"], "expectedRevision": revision,
            "operations": operations,
        }}, command_id)

    def test_ai_plan_is_one_revision_one_undo_and_replayed_after_restart(self):
        self.pair()
        command = self.plan_command([
            {"type": "output.setGain", "value": 0.6},
            {"type": "mixer.setTrack", "trackIndex": 2, "gain": 0.4, "pan": -0.5, "muted": True, "solo": False},
            {"type": "sequence.setTempo", "tempoBpm": 90},
        ])
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        applied = self.wait_command("ai-plan")
        self.assertEqual(applied["status"], "applied", applied)
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["revision"], 1)
        self.assertAlmostEqual(snapshot["outputGain"], 0.6)
        self.assertEqual(snapshot["mixer"]["tracks"][2]["pan"], -0.5)
        self.assertEqual(snapshot["sequence"]["tempoBpm"], 90)
        self.assertEqual(self.request("POST", "/commands", command)[1], applied)
        saved = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(len(saved["history"]["undo"]), 1)
        self.stop(); self.start(); self.pair()
        self.assertEqual(self.request("POST", "/commands", command)[1], applied)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 1)
        undo = self.command(1, {"type": "project.undo"}, "undo-plan")
        status, result, _ = self.request("POST", "/commands", undo)
        self.assertIn(status, [200, 202], result)
        if result["status"] == "pending": self.wait_command("undo-plan")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertAlmostEqual(snapshot["outputGain"], 0.2)
        self.assertEqual(snapshot["mixer"]["tracks"][2]["pan"], 0)
        self.assertEqual(snapshot["sequence"]["tempoBpm"], 120)
        self.assertFalse(snapshot["canUndo"])
        self.assertTrue(snapshot["canRedo"])

    def test_ai_plan_prevalidates_every_target_and_forbidden_operation_without_partial_edit(self):
        self.pair()
        missing_plugin = {"type": "plugin.setParameter", "index": 0, "value": 0.3,
                          "parameterName": "Threshold", "plugin": {"name": "UAD Imaginary", "manufacturer": "Universal Audio", "version": "1"}}
        command = self.plan_command([{"type": "output.setGain", "value": 0.8}, missing_plugin])
        self.assertEqual(self.request("POST", "/commands", command)[1]["code"], "AI_TARGET_REJECTED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)
        self.assertAlmostEqual(self.request("GET", "/snapshot")[1]["outputGain"], 0.2)
        for index, operation in enumerate([
            {"type": "project.undo"}, {"type": "project.openPackage"},
            {"type": "lock.set", "target": {"type": "track", "id": "sampler"}, "locked": False},
            {"type": "plugin.choose", "path": "/private/secret.vst3"},
            {"type": "shell.execute", "command": "anything"},
        ]):
            rejected = self.plan_command([{"type": "output.setGain", "value": 0.8}, operation], f"invalid-{index}")
            self.assertEqual(self.request("POST", "/commands", rejected)[0], 400)
        duplicate = self.plan_command([{"type": "output.setGain", "value": 0.3}, {"type": "output.setGain", "value": 0.4}], "dupe")
        self.assertEqual(self.request("POST", "/commands", duplicate)[0], 400)
        self.assertFalse(self.request("GET", "/snapshot")[1]["canUndo"])

    def test_ai_plan_rechecks_project_revision_and_native_lock_guard(self):
        self.pair()
        wrong = self.plan_command([{"type": "output.setGain", "value": 0.7}], project_id="different-project")
        self.assertEqual(self.request("POST", "/commands", wrong)[1]["code"], "PROJECT_CONFLICT")
        stale = self.plan_command([{"type": "output.setGain", "value": 0.7}], command_id="stale")
        locked = self.command(0, {"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": True}, "direct-lock")
        self.assertEqual(self.request("POST", "/commands", locked)[0], 200)
        self.assertEqual(self.request("POST", "/commands", stale)[1]["code"], "REVISION_CONFLICT")
        blocked = self.plan_command([{"type": "mixer.setTrack", "trackIndex": 1, "gain": 0.3, "pan": 0, "muted": False, "solo": False}, {"type": "output.setGain", "value": 0.7}], "locked-plan")
        self.assertEqual(self.request("POST", "/commands", blocked)[1]["code"], "LOCKED")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["revision"], 1)
        self.assertEqual(snapshot["mixer"]["tracks"][1]["gain"], 1)
        self.assertAlmostEqual(snapshot["outputGain"], 0.2)

    def test_ai_outer_envelope_reuses_common_recovery_guard(self):
        self.pair()
        command = self.plan_command([{"type": "output.setGain", "value": 0.7}])
        stale = command | {"projectId": "bridge-" + "f" * 32}
        self.assertEqual(self.request("POST", "/commands", stale)[1]["code"], "PROJECT_CONFLICT")
        missing = dict(command)
        missing.pop("projectId")
        self.assertEqual(self.request("POST", "/commands", missing)[0], 400)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        result = self.wait_command("ai-plan")
        self.assertEqual(result["status"], "applied")
        self.assertEqual(self.request("POST", "/commands", command)[1], result)

    def test_ai_sample_and_numeric_plan_are_one_async_commit(self):
        self.seed_sample()
        edits = {"startFrame": 0, "endFrame": 24000, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 4, "timeStretch": 1.5, "fadeInFrames": 100, "fadeOutFrames": 100}
        command = self.plan_command([{"type": "sample.setEdits", "edits": edits}, {"type": "output.setGain", "value": 0.7}])
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        self.assertEqual(self.wait_command("ai-plan")["status"], "applied")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["revision"], 1)
        self.assertEqual(snapshot["sample"]["edits"], edits)
        self.assertAlmostEqual(snapshot["sample"]["duration"], 0.75)
        self.assertAlmostEqual(snapshot["outputGain"], 0.7)
        self.assertEqual(len(json.loads((self.folder / "project.json").read_text())["history"]["undo"]), 1)
        response = self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "undo-ai-sample"))
        if response[1]["status"] == "pending": self.wait_command("undo-ai-sample")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertAlmostEqual(snapshot["sample"]["duration"], 1)
        self.assertAlmostEqual(snapshot["outputGain"], 0.2)

    def test_ai_installed_plugin_mapping_and_changed_version_are_checked(self):
        plugin_path = os.environ.get("AYOTBI_AI_TEST_PLUGIN", "")
        if not plugin_path:
            self.skipTest("실제 설치 플러그인 경로를 별도로 지정하지 않음")
        self.seed_sample()
        self.stop()
        path = self.folder / "project.json"
        document = json.loads(path.read_text())
        document["engine"]["pluginPath"] = plugin_path
        document["engine"]["pluginState"] = "0."
        path.write_text(json.dumps(document))
        self.start(); self.pair()
        snapshot = self.request("GET", "/snapshot")[1]
        plugin = snapshot["plugin"]
        self.assertIsInstance(plugin, dict, snapshot)
        parameter = next((entry for entry in plugin["parameters"] if entry["name"] and entry["index"] < 128), None)
        self.assertIsNotNone(parameter)
        identity = {key: plugin[key] for key in ["name", "manufacturer", "version"]}
        value = 0.8 if parameter["value"] < 0.5 else 0.2
        operation = {"type": "plugin.setParameter", "index": parameter["index"], "parameterName": parameter["name"], "value": value, "plugin": identity}
        wrong = self.plan_command([{**operation, "plugin": {**identity, "version": "invalid-version"}}], "wrong-version")
        self.assertEqual(self.request("POST", "/commands", wrong)[1]["code"], "AI_TARGET_REJECTED")
        command = self.plan_command([operation, {"type": "plugin.setBypass", "bypassed": True, "plugin": identity}], "actual-plugin")
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        self.assertEqual(self.wait_command("actual-plugin")["status"], "applied")
        edited = self.request("GET", "/snapshot")[1]
        self.assertEqual(edited["revision"], 1)
        self.assertTrue(edited["plugin"]["bypassed"])
        self.assertGreater(abs(edited["plugin"]["parameters"][parameter["index"]]["value"] - parameter["value"]), 0.01)
        self.assertEqual(self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "undo-actual-plugin"))[0], 200)
        restored = self.request("GET", "/snapshot")[1]["plugin"]
        self.assertEqual(restored["bypassed"], plugin["bypassed"])
        self.assertAlmostEqual(restored["parameters"][parameter["index"]]["value"], parameter["value"], places=3)

    def test_ai_save_failure_rolls_back_audio_history_revision_and_preserves_disk(self):
        self.seed_sample(48000 * 20)
        path = self.folder / "project.json"
        source = json.loads(path.read_text())
        edits = {"startFrame": 0, "endFrame": 48000 * 20, "gain": 0.2, "reversed": True,
                 "pitchSemitones": 12, "timeStretch": 2, "fadeInFrames": 100, "fadeOutFrames": 100}
        command = self.plan_command([{"type": "sample.setEdits", "edits": edits}, {"type": "output.setGain", "value": 0.8}], "save-failure")
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        pending = self.folder / "project.pending.json"
        pending.mkdir()
        (pending / "preserve").write_text("prevent replacement")
        try:
            result = self.wait_command("save-failure")
            self.assertEqual(result["status"], "failed", result)
            self.assertEqual(result["code"], "SAVE_FAILED")
            snapshot = self.request("GET", "/snapshot")[1]
            self.assertEqual(snapshot["revision"], 0)
            self.assertAlmostEqual(snapshot["outputGain"], 0.2)
            self.assertAlmostEqual(snapshot["sample"]["duration"], 20)
            saved = json.loads(path.read_text())
            self.assertEqual(saved["engine"], source["engine"])
            self.assertEqual(saved["history"], source["history"])
        finally:
            (pending / "preserve").unlink()
            pending.rmdir()


if __name__ == "__main__":
    names = [name for name in dir(AiPlanTests) if name.startswith("test_ai_")]
    result = unittest.TextTestRunner(verbosity=2).run(unittest.TestSuite(AiPlanTests(name) for name in names))
    write_unittest_summary(result, ROOT / "build/evidence/native-ai-tests.json")
    raise SystemExit(0 if result.wasSuccessful() else 1)
