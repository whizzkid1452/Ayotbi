"""실제 브리지 프로세스의 권한·명령·저장·재시작 경계를 검사한다."""
import base64
import hashlib
import io
import math
import struct
import wave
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

    def start(self, use_device=False, wait_ready=True):
        arguments = [str(BINARY), "--state-dir", str(self.folder), "--origin", ORIGIN, "--no-window"]
        if not use_device:
            arguments.append("--no-audio-device")
        self.process = subprocess.Popen(
            arguments,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        for _ in range(300):
            if self.process.poll() is not None:
                self.fail("브리지 시작 실패")
            try:
                status, health, _ = self.request("GET", "/health")
                if status == 200 and (not wait_ready or not health.get("preparingSample", False)):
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
        status, body, _ = self.request("POST", "/pair", {"protocolVersion": 4, "code": code})
        self.assertEqual(status, 200)
        self.token = body["token"]
        self.project_id = self.request("GET", "/snapshot")[1]["projectId"]

    def command(self, revision, operation, command_id="test-1"):
        return {"protocolVersion": 4, "projectId": self.project_id, "commandId": command_id, "expectedRevision": revision, "operation": operation}

    def wave_contents(self):
        contents = io.BytesIO()
        with wave.open(contents, "wb") as output:
            output.setnchannels(1)
            output.setsampwidth(2)
            output.setframerate(48000)
            output.writeframes(b"\x00\x10" * 48000)
        return contents.getvalue()

    def begin_upload(self, contents, upload_id="upload-1", sha256=None):
        return self.request("POST", "/assets/uploads", {
            "uploadId": upload_id, "name": "내 샘플.wav", "byteLength": len(contents),
            "sha256": sha256 or hashlib.sha256(contents).hexdigest(),
        })

    def upload_wave(self, contents, upload_id="upload-1"):
        self.assertEqual(self.begin_upload(contents, upload_id)[0], 200)
        for offset in range(0, len(contents), 65536):
            chunk = contents[offset:offset + 65536]
            response = self.request("POST", f"/assets/uploads/{upload_id}/chunks", {
                "offset": offset, "dataBase64": base64.b64encode(chunk).decode(),
            })
            self.assertEqual(response[0], 200)
            self.assertEqual(response[1]["receivedBytes"], offset + len(chunk))
        response = self.request("POST", f"/assets/uploads/{upload_id}/complete", {})
        self.assertEqual(response[0], 200)
        return response[1]

    def test_asset_upload_is_private_integrity_checked_and_durable(self):
        contents = self.wave_contents()
        self.assertEqual(self.begin_upload(contents)[0], 401)
        self.pair()
        self.assertEqual(self.request("POST", "/assets/uploads", {
            "uploadId": "../outside", "name": "sample.wav", "byteLength": len(contents),
            "sha256": hashlib.sha256(contents).hexdigest(),
        })[0], 400)
        asset = self.upload_wave(contents)
        self.assertEqual(self.request("POST", "/assets/uploads/upload-1/complete", {})[1], asset)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)
        command = self.command(0, {"type": "sample.useAsset", "assetId": asset["assetId"]})
        self.assertEqual(self.request("POST", "/commands", command)[0], 200)
        self.assertEqual(self.request("POST", "/commands", command)[1]["revision"], 1)
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["sample"]["name"], "내 샘플.wav")
        self.assertAlmostEqual(snapshot["sample"]["duration"], 1)
        blob = self.folder / "blobs" / (asset["assetId"] + ".wav")
        self.assertEqual(blob.read_bytes(), contents)
        self.assertEqual(os.stat(blob).st_mode & 0o777, 0o600)
        self.assertEqual(os.stat(blob.parent).st_mode & 0o777, 0o700)
        saved = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(saved["storageVersion"], 2)
        self.assertEqual(saved["sampleAssetId"], asset["assetId"])
        self.assertNotIn("samplePath", saved["engine"])
        self.assertFalse(list((self.folder / "uploads").iterdir()))
        self.stop()
        self.start()
        self.pair()
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["revision"], 1)
        self.assertEqual(snapshot["sample"]["name"], "내 샘플.wav")

    def test_upload_retries_order_and_checksum_failure_preserve_project(self):
        self.pair()
        contents = self.wave_contents()
        self.assertEqual(self.begin_upload(contents, sha256="0" * 64)[0], 200)
        path = "/assets/uploads/upload-1"
        self.assertEqual(self.request("POST", path + "/complete", {})[1]["code"], "UPLOAD_INCOMPLETE")
        chunk = {"offset": 0, "dataBase64": base64.b64encode(contents[:65536]).decode()}
        self.assertEqual(self.request("POST", path + "/chunks", chunk | {"offset": 1})[1]["code"], "CHUNK_ORDER")
        first = self.request("POST", path + "/chunks", chunk)
        self.assertEqual(first[0], 200)
        self.assertEqual(self.request("POST", path + "/chunks", chunk)[1], first[1])
        changed = chunk | {"dataBase64": base64.b64encode(b"changed").decode()}
        self.assertEqual(self.request("POST", path + "/chunks", changed)[1]["code"], "CHUNK_REUSED")
        self.assertEqual(self.request("POST", path + "/chunks", {
            "offset": 65536, "dataBase64": base64.b64encode(contents[65536:]).decode(),
        })[0], 200)
        self.assertEqual(self.request("POST", path + "/complete", {})[1]["code"], "ASSET_INVALID")
        self.assertFalse(list((self.folder / "uploads").iterdir()))
        self.assertFalse(list((self.folder / "blobs").iterdir()))
        self.assertIsNone(self.request("GET", "/snapshot")[1]["sample"])
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {
            "type": "sample.useAsset", "assetId": "f" * 64,
        }))[1]["code"], "ASSET_UNAVAILABLE")

    def test_legacy_sample_is_copied_and_original_document_backed_up(self):
        self.stop()
        source = self.folder / "original.wav"
        source.write_bytes(self.wave_contents())
        legacy = json.dumps({"storageVersion": 1, "revision": 7, "engine": {
            "samplePath": str(source), "pluginPath": "", "pluginState": "", "outputGain": 0.3,
            "bypassed": False,
        }, "commands": []})
        (self.folder / "project.json").write_text(legacy)
        self.start()
        self.pair()
        self.assertEqual((self.folder / "project.phase0-backup.json").read_text(), legacy)
        self.assertEqual(self.request("GET", "/snapshot")[1]["sample"]["name"], "original.wav")
        self.stop()
        source.unlink()
        self.start()
        self.pair()
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["sample"]["name"], "original.wav")
        self.assertEqual(snapshot["revision"], 7)
        self.assertEqual(snapshot["lastError"], "")

    def test_unfinished_upload_is_removed_on_restart(self):
        self.pair()
        contents = self.wave_contents()
        self.assertEqual(self.begin_upload(contents)[0], 200)
        self.assertTrue(list((self.folder / "uploads").iterdir()))
        self.stop()
        self.start()
        self.assertFalse(list((self.folder / "uploads").iterdir()))

    def seed_sample(self, frames=48000):
        self.stop()
        sample = self.folder / "original.wav"
        with wave.open(str(sample), "wb") as audio:
            audio.setnchannels(2)
            audio.setsampwidth(2)
            audio.setframerate(48000)
            second = b"".join(struct.pack("<hh", int(math.sin(frame * 2 * math.pi * 440 / 48000) * 10000),
                                           int(math.sin(frame * 2 * math.pi * 440 / 48000) * 5000))
                              for frame in range(48000))
            audio.writeframes((second * math.ceil(frames / 48000))[:frames * 4])
        saved = {"storageVersion": 1, "revision": 0, "commands": [], "engine": {
            "samplePath": str(sample), "pluginPath": "", "pluginState": "", "outputGain": 0.2,
            "bypassed": False,
        }}
        (self.folder / "project.json").write_text(json.dumps(saved))
        self.start()
        self.pair()
        return sample

    def wait_command(self, command_id):
        for _ in range(300):
            status, result, _ = self.request("GET", "/commands/" + command_id)
            self.assertEqual(status, 200)
            if result["status"] != "pending":
                return result
            time.sleep(0.1)
        self.fail("샘플 변환 완료 시간 초과")

    def apply_completed(self, revision, operation, command_id):
        response = self.request("POST", "/commands", self.command(revision, operation, command_id))
        self.assertIn(response[0], (200, 202), response[1])
        result = self.wait_command(command_id) if response[0] == 202 else response[1]
        self.assertEqual(result["status"], "applied", result)
        return result

    def test_sample_edits_preserve_source_and_restore_after_restart(self):
        sample = self.seed_sample()
        digest = hashlib.sha256(sample.read_bytes()).hexdigest()
        edits = {"startFrame": 12000, "endFrame": 36000, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 12, "timeStretch": 1.5, "fadeInFrames": 240, "fadeOutFrames": 120}
        command = self.command(0, {"type": "sample.setEdits", "edits": edits}, "sample-edit")
        status, pending, _ = self.request("POST", "/commands", command)
        self.assertEqual((status, pending["status"]), (202, "pending"))
        result = self.wait_command("sample-edit")
        self.assertEqual(result["status"], "applied")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["sample"]["edits"], edits)
        self.assertAlmostEqual(snapshot["sample"]["duration"], 0.75)
        self.assertEqual(snapshot["sample"]["originalFrames"], 48000)
        self.assertEqual(self.request("POST", "/commands", command)[1], result)
        self.assertEqual(hashlib.sha256(sample.read_bytes()).hexdigest(), digest)
        self.stop()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[1]["sample"]["edits"], edits)
        # A subsequent change can be undone to the restored edited sound.
        self.request("POST", "/commands", self.command(1, {"type": "output.setGain", "value": 0.4}, "gain"))
        self.request("POST", "/commands", self.command(2, {"type": "project.undo"}, "undo-gain"))
        self.assertEqual(self.request("GET", "/snapshot")[1]["sample"]["edits"], edits)

    def test_sample_edit_undo_and_actual_source_bounds(self):
        self.seed_sample()
        edits = {"startFrame": 0, "endFrame": 48001, "gain": 1, "reversed": False,
                 "pitchSemitones": 0, "timeStretch": 1, "fadeInFrames": 0, "fadeOutFrames": 0}
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "sample.setEdits", "edits": edits}))[0], 422)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)
        edits["endFrame"] = 48000
        no_op = self.request("POST", "/commands", self.command(0, {"type": "sample.setEdits", "edits": edits}, "no-op"))
        self.assertEqual((no_op[0], no_op[1]["revision"]), (200, 0))
        self.assertFalse(self.request("GET", "/snapshot")[1]["canUndo"])
        edits["endFrame"] = 24000
        self.request("POST", "/commands", self.command(0, {"type": "sample.setEdits", "edits": edits}, "trim"))
        self.assertEqual(self.wait_command("trim")["status"], "applied")
        self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "undo-trim"))
        self.assertEqual(self.wait_command("undo-trim")["status"], "applied")
        sample = self.request("GET", "/snapshot")[1]["sample"]
        self.assertEqual(sample["edits"]["endFrame"], 48000)
        self.assertAlmostEqual(sample["duration"], 1)

    def test_pending_sample_job_does_not_block_snapshot_or_health(self):
        self.seed_sample(frames=48000 * 120)
        edits = {"startFrame": 0, "endFrame": 48000 * 120, "gain": 1, "reversed": False,
                 "pitchSemitones": 12, "timeStretch": 2, "fadeInFrames": 0, "fadeOutFrames": 0}
        command = self.command(0, {"type": "sample.setEdits", "edits": edits}, "long-render")
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        started = time.monotonic()
        self.assertEqual(self.request("GET", "/health")[0], 200)
        self.assertEqual(self.request("GET", "/snapshot")[0], 200)
        self.assertLess(time.monotonic() - started, 1)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.4}, "blocked"))[1]["code"], "JOB_RUNNING")
        self.assertEqual(self.request("POST", "/commands", command)[1]["status"], "pending")
        result = self.wait_command("long-render")
        self.assertEqual(result["status"], "applied")
        self.assertAlmostEqual(self.request("GET", "/snapshot")[1]["sample"]["duration"], 240)
        self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "long-undo"))
        self.assertEqual(self.request("GET", "/health")[0], 200)
        self.assertEqual(self.wait_command("long-undo")["status"], "applied")
        self.assertAlmostEqual(self.request("GET", "/snapshot")[1]["sample"]["duration"], 120)
        redo = self.command(2, {"type": "project.redo"}, "long-redo")
        self.assertEqual(self.request("POST", "/commands", redo)[0], 202)
        started = time.monotonic()
        self.assertEqual(self.request("GET", "/snapshot")[0], 200)
        self.assertEqual(self.request("POST", "/commands", self.command(2, {"type": "transport.stop"}, "stop-during-redo"))[0], 200)
        self.assertLess(time.monotonic() - started, 1)
        self.assertEqual(self.wait_command("long-redo")["status"], "applied")
        before = self.request("GET", "/snapshot")[1]
        self.assertEqual(before["revision"], 3)
        self.assertEqual(before["sample"]["edits"], edits)
        saved = self.folder / "project.json"
        self.stop()
        original_document = saved.read_bytes()
        self.start(wait_ready=False)
        self.pair()
        # Process launch varies on CI. Measure responsiveness after the server is ready,
        # while the long DSP restore is still pending, rather than app startup time.
        started = time.monotonic()
        self.assertEqual(self.request("GET", "/health")[0], 200)
        self.assertTrue(self.request("GET", "/snapshot")[1]["preparingSample"])
        self.assertLess(time.monotonic() - started, 1)
        self.assertEqual(saved.read_bytes(), original_document)
        self.assertEqual(self.request("POST", "/commands", self.command(3, {"type": "transport.stop"}, "stop-during-reopen"))[0], 200)
        for _ in range(300):
            current = self.request("GET", "/snapshot")[1]
            if not current["preparingSample"]:
                break
            time.sleep(0.1)
        else:
            self.fail("비동기 프로젝트 복원 시간 초과")
        self.assertEqual(current["revision"], 3)
        self.assertEqual(current["sample"]["edits"], edits)
        self.assertAlmostEqual(current["sample"]["duration"], 240)
        self.assertFalse(current["playing"])

    def test_interrupted_sample_job_is_reported_as_failed_without_applying(self):
        self.seed_sample()
        self.stop()
        path = self.folder / "project.json"
        saved = json.loads(path.read_text())
        command = self.command(0, {"type": "transport.stop"}, "interrupted")
        saved["commands"] = [{"body": json.dumps(command), "result": {
            "commandId": "interrupted", "status": "pending", "revision": 0,
        }}]
        path.write_text(json.dumps(saved))
        self.start()
        self.pair()
        result = self.request("GET", "/commands/interrupted")[1]
        self.assertEqual(result["status"], "failed")
        self.assertEqual(result["code"], "RENDER_INTERRUPTED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_sequence_pads_clips_and_tempo_survive_restart(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        operations = [
            {"type": "sequence.assignPad", "padIndex": 15, "assetId": asset["assetId"]},
            {"type": "sequence.setStep", "padIndex": 15, "step": 127, "velocity": 0.75},
            {"type": "sequence.setTempo", "tempoBpm": 90.25},
            {"type": "sequence.setEnabled", "enabled": True},
            {"type": "sequence.placeClip", "clipId": "last-clip", "assetId": asset["assetId"],
             "trackIndex": 7, "startTick": 30480, "lengthTicks": 240},
        ]
        for revision, operation in enumerate(operations):
            self.apply_completed(revision, operation, f"sequence-{revision}")
        first = self.request("GET", "/snapshot")[1]
        self.assertEqual(first["revision"], 5)
        self.assertEqual(first["sequence"]["pads"][15]["steps"][127], 0.75)
        self.assertEqual(first["sequence"]["tempoBpm"], 90.25)
        self.assertTrue(first["sequence"]["enabled"])
        self.assertEqual(first["sequence"]["clips"][0]["trackIndex"], 7)
        self.stop()
        self.start()
        self.pair()
        restored = self.request("GET", "/snapshot")[1]
        self.assertEqual(restored["sequence"], first["sequence"])
        self.assertEqual(restored["revision"], 5)
        self.assertEqual(restored["lastError"], "")

    def test_unchanged_sequence_command_is_durable_without_extra_history(self):
        self.pair()
        command = self.command(0, {"type": "sequence.setTempo", "tempoBpm": 120}, "unchanged-sequence")
        status, result, _ = self.request("POST", "/commands", command)
        self.assertEqual((status, result["status"], result["revision"]), (200, "applied", 0))
        self.assertFalse(self.request("GET", "/snapshot")[1]["canUndo"])
        self.stop()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/commands/unchanged-sequence")[1], result)
        self.assertEqual(self.request("POST", "/commands", command)[1], result)

    def test_sequence_rejects_missing_assets_and_out_of_range_without_edit(self):
        self.pair()
        for operation in [
            {"type": "sequence.setStep", "padIndex": 16, "step": 0, "velocity": 1},
            {"type": "sequence.setStep", "padIndex": 0, "step": 128, "velocity": 1},
            {"type": "sequence.setTempo", "tempoBpm": 301},
            {"type": "sequence.placeClip", "clipId": "outside", "assetId": "a" * 64,
             "trackIndex": 0, "startTick": 0, "lengthTicks": 240},
            {"type": "sequence.placeClip", "clipId": "outside", "assetId": "a" * 64,
             "trackIndex": 1, "startTick": 30480, "lengthTicks": 241},
        ]:
            self.assertEqual(self.request("POST", "/commands", self.command(0, operation))[0], 400)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {
            "type": "sequence.setStep", "padIndex": 0, "step": 0, "velocity": 1,
        }))[1]["code"], "SEQUENCE_EDIT_REJECTED")
        self.assertEqual(self.request("POST", "/commands", self.command(0, {
            "type": "sequence.assignPad", "padIndex": 0, "assetId": "a" * 64,
        }, "missing-sequence-asset"))[0], 202)
        self.assertEqual(self.wait_command("missing-sequence-asset")["code"], "SEQUENCE_RENDER_FAILED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_sequence_undo_restores_pad_pattern_without_removing_asset(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        self.apply_completed(0, {
            "type": "sequence.assignPad", "padIndex": 0, "assetId": asset["assetId"],
        }, "assign")
        self.apply_completed(1, {
            "type": "sequence.setStep", "padIndex": 0, "step": 0, "velocity": 1,
        }, "step")
        self.apply_completed(2, {"type": "project.undo"}, "undo-step")
        restored = self.request("GET", "/snapshot")[1]["sequence"]["pads"][0]
        self.assertEqual(restored["assetId"], asset["assetId"])
        self.assertEqual(restored["steps"][0], 0)

    def test_edited_regions_survive_preview_changes_history_and_reopen(self):
        source = self.seed_sample()
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        snapshot = self.request("GET", "/snapshot")[1]
        asset_id = snapshot["sample"]["assetId"]
        edits = {"startFrame": 2400, "endFrame": 24000, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 7, "timeStretch": 1.5, "fadeInFrames": 120, "fadeOutFrames": 240}
        self.apply_completed(0, {"type": "sample.setEdits", "edits": edits}, "edit-preview")
        self.apply_completed(1, {"type": "sequence.assignPad", "padIndex": 0,
                                 "assetId": asset_id, "edits": edits}, "edited-pad")
        self.apply_completed(2, {"type": "sequence.placeClip", "clipId": "edited-clip", "assetId": asset_id,
                                 "trackIndex": 1, "startTick": 0, "lengthTicks": 3840, "edits": edits}, "edited-clip")
        # 이동 명령에서 edits를 생략해도 해당 클립에 복사한 편집은 유지한다.
        self.apply_completed(3, {"type": "sequence.placeClip", "clipId": "edited-clip", "assetId": asset_id,
                                 "trackIndex": 2, "startTick": 240, "lengthTicks": 3840}, "move-edited-clip")
        raw = edits | {"startFrame": 0, "endFrame": 48000, "gain": 1, "reversed": False,
                       "pitchSemitones": 0, "timeStretch": 1, "fadeInFrames": 0, "fadeOutFrames": 0}
        self.apply_completed(4, {"type": "sample.setEdits", "edits": raw}, "reset-preview")
        current = self.request("GET", "/snapshot")[1]
        self.assertEqual(current["sample"]["edits"], raw)
        self.assertEqual(current["sequence"]["pads"][0]["edits"], edits)
        self.assertEqual(current["sequence"]["clips"][0]["edits"], edits)
        self.apply_completed(5, {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset_id}, "raw-pad")
        self.assertIsNone(self.request("GET", "/snapshot")[1]["sequence"]["pads"][0]["edits"])
        self.apply_completed(6, {"type": "project.undo"}, "undo-region")
        self.assertEqual(self.request("GET", "/snapshot")[1]["sequence"]["pads"][0]["edits"], edits)
        self.apply_completed(7, {"type": "project.redo"}, "redo-region")
        self.apply_completed(8, {"type": "project.undo"}, "keep-region")
        expected = self.request("GET", "/snapshot")[1]["sequence"]
        self.stop()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[1]["sequence"], expected)
        saved = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(saved["engine"]["sequence"]["pads"][0]["edits"], edits)
        self.assertEqual(hashlib.sha256((self.folder / "blobs" / (asset_id + ".wav")).read_bytes()).hexdigest(), digest)

    def test_invalid_region_worker_failure_preserves_revision_and_graph(self):
        self.pair()
        asset_id = self.upload_wave(self.wave_contents())["assetId"]
        self.apply_completed(0, {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset_id}, "original-pad")
        before = self.request("GET", "/snapshot")[1]["sequence"]
        edits = {"startFrame": 0, "endFrame": 48001, "gain": 1, "reversed": False,
                 "pitchSemitones": 0, "timeStretch": 1, "fadeInFrames": 0, "fadeOutFrames": 0}
        command = self.command(1, {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset_id,
                                   "edits": edits}, "invalid-region")
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        result = self.wait_command("invalid-region")
        self.assertEqual((result["status"], result["code"]), ("failed", "SEQUENCE_RENDER_FAILED"))
        self.assertEqual(self.request("POST", "/commands", command)[1], result)
        current = self.request("GET", "/snapshot")[1]
        self.assertEqual(current["revision"], 1)
        self.assertEqual(current["sequence"], before)
        self.stop()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[1]["sequence"], before)

    def test_sequence_only_long_region_prepares_off_main_and_reopens(self):
        self.seed_sample(frames=48000 * 20)
        snapshot = self.request("GET", "/snapshot")[1]
        asset_id = snapshot["sample"]["assetId"]
        edits = {"startFrame": 0, "endFrame": 48000 * 20, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 12, "timeStretch": 2, "fadeInFrames": 120, "fadeOutFrames": 240}
        command = self.command(0, {"type": "sequence.assignPad", "padIndex": 0,
                                   "assetId": asset_id, "edits": edits}, "long-region")
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        started = time.monotonic()
        self.assertEqual(self.request("GET", "/health")[0], 200)
        self.assertEqual(self.request("GET", "/snapshot")[0], 200)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "transport.stop"}, "stop-region"))[0], 200)
        self.assertLess(time.monotonic() - started, 1)
        self.assertEqual(self.request("POST", "/commands", command)[1]["status"], "pending")
        self.assertEqual(self.wait_command("long-region")["revision"], 1)
        self.stop()
        path = self.folder / "project.json"
        saved = json.loads(path.read_text())
        saved["sampleAssetId"] = ""
        saved["engine"].pop("sampleEdits", None)
        saved["history"] = {"version": 1, "undo": [], "redo": []}
        path.write_text(json.dumps(saved))
        self.start(wait_ready=False)
        self.pair()
        started = time.monotonic()
        current = self.request("GET", "/snapshot")[1]
        self.assertTrue(current["preparingSample"])
        self.assertEqual(self.request("POST", "/commands", self.command(1, {"type": "transport.stop"}, "stop-region-reopen"))[0], 200)
        self.assertLess(time.monotonic() - started, 1)
        for _ in range(300):
            current = self.request("GET", "/snapshot")[1]
            if not current["preparingSample"]:
                break
            time.sleep(0.1)
        else:
            self.fail("패턴만 있는 프로젝트 복원 시간 초과")
        self.assertIsNone(current["sample"])
        self.assertEqual(current["lastError"], "")
        self.assertEqual(current["sequence"]["pads"][0]["edits"], edits)
        self.assertEqual(current["revision"], 1)

    def seed_command_records(self, count):
        self.pair()
        self.assertEqual(self.request("POST", "/commands", self.command(0, {
            "type": "output.setGain", "value": 0.3,
        }))[0], 200)
        self.stop()
        document = json.loads((self.folder / "project.json").read_text())
        document["revision"] = count
        document["commands"] = [{
            "body": json.dumps(self.command(index, {"type": "transport.stop"}, f"past-{index}"), separators=(",", ":")),
            "result": {"commandId": f"past-{index}", "status": "applied", "revision": index + 1},
        } for index in range(count)]
        (self.folder / "project.json").write_text(json.dumps(document))
        self.start()
        self.pair()

    def test_sequence_can_continue_after_phase0_command_record_limit(self):
        self.seed_command_records(2048)
        result = self.apply_completed(2048, {
            "type": "sequence.setTempo", "tempoBpm": 95,
        }, "after-phase0-limit")
        self.assertEqual(result["revision"], 2049)
        self.assertEqual(self.request("GET", "/commands/past-2047")[1]["revision"], 2048)

    def test_command_limit_refuses_new_edits_and_preserves_prior_results(self):
        self.seed_command_records(65536)
        response = self.request("POST", "/commands", self.command(65536, {
            "type": "sequence.setTempo", "tempoBpm": 95,
        }, "over-limit"))
        self.assertEqual(response[0], 409)
        self.assertEqual(response[1]["code"], "SESSION_LIMIT")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 65536)
        self.assertEqual(self.request("GET", "/commands/past-65535")[1]["revision"], 65536)

    def test_track_mixer_settings_undo_redo_and_reopen(self):
        self.pair()
        first = self.request("GET", "/snapshot")[1]["mixer"]
        self.assertEqual(len(first["tracks"]), 8)
        self.assertEqual(first["pluginCount"], 0)
        operation = {"type": "mixer.setTrack", "trackIndex": 7, "gain": 0.4,
                     "pan": -0.5, "muted": True, "solo": True}
        self.assertEqual(self.request("POST", "/commands", self.command(0, operation, "mix-7"))[0], 200)
        track = self.request("GET", "/snapshot")[1]["mixer"]["tracks"][7]
        self.assertAlmostEqual(track["gain"], 0.4)
        self.assertEqual((track["pan"], track["muted"], track["solo"]), (-0.5, True, True))
        self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "undo-mix"))
        self.assertEqual(self.request("GET", "/snapshot")[1]["mixer"]["tracks"][7], first["tracks"][7])
        self.request("POST", "/commands", self.command(2, {"type": "project.redo"}, "redo-mix"))
        self.stop()
        self.start()
        self.pair()
        restored = self.request("GET", "/snapshot")[1]
        self.assertEqual(restored["mixer"]["tracks"][7], track)
        self.assertEqual(restored["revision"], 3)
        document = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(len(document["engine"]["mixer"]["tracks"]), 8)
        self.assertNotIn("pluginPath", json.dumps(restored["mixer"]))

    def test_track_plugin_requests_validate_targets_and_never_accept_web_paths(self):
        self.pair()
        for operation in [
            {"type": "mixer.setTrack", "trackIndex": 8, "gain": 1, "pan": 0, "muted": False, "solo": False},
            {"type": "mixer.setTrack", "trackIndex": 0, "gain": 1, "pan": 2, "muted": False, "solo": False},
            {"type": "track.choosePlugin", "trackIndex": 0, "path": "/private/arbitrary.vst3"},
            {"type": "track.setPluginParameter", "trackIndex": 0, "index": -1, "value": 0.5},
        ]:
            self.assertEqual(self.request("POST", "/commands", self.command(0, operation))[0], 400)
        missing = self.request("POST", "/commands", self.command(0, {
            "type": "track.setPluginParameter", "trackIndex": 0, "index": 0, "value": 0.5,
        }))
        self.assertEqual(missing[1]["code"], "MIXER_EDIT_REJECTED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_oversized_track_plugin_state_is_rejected_before_allocation(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.3}))
        self.stop()
        path = self.folder / "project.json"
        document = json.loads(path.read_text())
        document["engine"]["mixer"]["tracks"][0]["plugin"] = {
            "pluginPath": "/Library/Audio/Plug-Ins/VST3/missing.vst3", "pluginState": "999999999999.", "bypassed": False,
        }
        source = json.dumps(document)
        path.write_text(source)
        self.start()
        self.pair()
        self.assertEqual(self.request("POST", "/commands", self.command(1, {"type": "output.setGain", "value": 0.4}, "blocked"))[1]["code"], "RECOVERY_REQUIRED")
        self.assertEqual(path.read_text(), source)
    def apply_lock_operation(self, operation, identifier):
        revision = self.request("GET", "/snapshot")[1]["revision"]
        return self.apply_completed(revision, operation, identifier)

    def test_intent_lock_blocks_kick_edits_without_blocking_other_pads(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        for index, operation in enumerate([
            {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset["assetId"]},
            {"type": "sequence.setStep", "padIndex": 0, "step": 0, "velocity": 1},
            {"type": "sequence.setEnabled", "enabled": True},
            {"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": True},
        ]):
            self.apply_lock_operation(operation, f"kick-setup-{index}")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 4)
        for index, operation in enumerate([
            {"type": "sequence.setStep", "padIndex": 0, "step": 0, "velocity": 0},
            {"type": "sequence.clearPad", "padIndex": 0},
            {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset["assetId"]},
            {"type": "sequence.setTempo", "tempoBpm": 80},
            {"type": "sequence.setEnabled", "enabled": False},
            {"type": "output.setGain", "value": 0.9},
            {"type": "plugin.choose"},
        ]):
            response = self.request("POST", "/commands", self.command(4, operation, f"locked-{index}"))
            self.assertEqual(response[0], 409, response[1])
            self.assertEqual(response[1]["code"], "LOCKED")
            self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 4)
        self.apply_lock_operation({"type": "sequence.assignPad", "padIndex": 1, "assetId": asset["assetId"]}, "same-original-other-pad")
        self.apply_lock_operation({"type": "sequence.setStep", "padIndex": 1, "step": 1, "velocity": 0.5}, "other-pad-step")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["sequence"]["pads"][0]["steps"][0], 1)
        self.assertEqual(snapshot["sequence"]["pads"][1]["steps"][1], 0.5)
        self.apply_lock_operation({"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": False}, "explicit-unlock")
        self.apply_lock_operation({"type": "sequence.setStep", "padIndex": 0, "step": 0, "velocity": 0}, "edit-after-unlock")

    def test_intent_track_and_clip_locks_protect_parent_and_destination(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        for index, operation in enumerate([
            {"type": "sequence.placeClip", "clipId": "clip-a", "assetId": asset["assetId"], "trackIndex": 1, "startTick": 0, "lengthTicks": 240},
            {"type": "sequence.placeClip", "clipId": "clip-b", "assetId": asset["assetId"], "trackIndex": 3, "startTick": 0, "lengthTicks": 240},
            {"type": "lock.set", "target": {"type": "clip", "id": "clip-a"}, "locked": True},
            {"type": "lock.set", "target": {"type": "track", "id": "audio-2"}, "locked": True},
            {"type": "lock.set", "target": {"type": "track", "id": "sampler"}, "locked": True},
        ]):
            self.apply_lock_operation(operation, f"clip-lock-setup-{index}")
        for index, operation in enumerate([
            {"type": "sequence.removeClip", "clipId": "clip-a"},
            {"type": "sequence.placeClip", "clipId": "clip-b", "assetId": asset["assetId"], "trackIndex": 2, "startTick": 0, "lengthTicks": 240},
            {"type": "sequence.placeClip", "clipId": "new-clip", "assetId": asset["assetId"], "trackIndex": 2, "startTick": 0, "lengthTicks": 240},
            {"type": "sequence.assignPad", "padIndex": 15, "assetId": asset["assetId"]},
        ]):
            response = self.request("POST", "/commands", self.command(5, operation, f"clip-locked-{index}"))
            self.assertEqual(response[1]["code"], "LOCKED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 5)
        self.apply_lock_operation({"type": "sequence.placeClip", "clipId": "clip-b", "assetId": asset["assetId"], "trackIndex": 4, "startTick": 240, "lengthTicks": 240}, "unrelated-audio-track")

    def test_intent_locks_survive_restart_and_history_never_unlocks(self):
        self.pair()
        self.apply_lock_operation({"type": "sequence.setTempo", "tempoBpm": 100}, "before-lock")
        operation = {"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": True}
        result = self.apply_lock_operation(operation, "lock-before-undo")
        self.assertEqual(self.request("POST", "/commands", self.command(1, operation, "lock-before-undo"))[1], result)
        rejected = self.request("POST", "/commands", self.command(2, {"type": "project.undo"}, "protected-history"))
        self.assertEqual(rejected[1]["code"], "LOCKED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["locks"], [operation["target"]])
        self.stop()
        self.start()
        self.pair()
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["locks"], [operation["target"]])
        self.assertEqual(snapshot["revision"], 2)
        self.apply_lock_operation(operation | {"locked": False}, "explicit-unlock-history")
        self.apply_lock_operation({"type": "project.undo"}, "history-after-unlock")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["locks"], [])
        self.assertEqual(snapshot["sequence"]["tempoBpm"], 120)

    def test_unrelated_mixer_history_keeps_current_lock_on_undo_and_redo(self):
        self.pair()
        self.apply_lock_operation({"type": "mixer.setTrack", "trackIndex": 2, "gain": 0.4, "pan": 0, "muted": False, "solo": False}, "unrelated-before-lock")
        target = {"type": "pad", "id": "pad-0"}
        self.apply_lock_operation({"type": "lock.set", "target": target, "locked": True}, "protect-kick")
        self.apply_lock_operation({"type": "project.undo"}, "undo-unrelated")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["locks"], [target])
        self.assertEqual(snapshot["mixer"]["tracks"][2]["gain"], 1)
        self.apply_lock_operation({"type": "project.redo"}, "redo-unrelated")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertEqual(snapshot["locks"], [target])
        self.assertAlmostEqual(snapshot["mixer"]["tracks"][2]["gain"], 0.4, places=5)

    def test_history_cannot_remove_locked_clip_or_change_its_parent_track(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        clip = {"type": "sequence.placeClip", "clipId": "history-clip", "assetId": asset["assetId"], "trackIndex": 1, "startTick": 0, "lengthTicks": 240}
        self.apply_lock_operation(clip, "history-clip-create")
        target = {"type": "clip", "id": "history-clip"}
        self.apply_lock_operation({"type": "lock.set", "target": target, "locked": True}, "history-clip-lock")
        before = (self.folder / "project.json").read_bytes()
        response = self.request("POST", "/commands", self.command(2, {"type": "project.undo"}, "history-clip-remove"))
        self.assertEqual(response[1]["code"], "LOCKED")
        self.assertEqual((self.folder / "project.json").read_bytes(), before)
        self.apply_lock_operation({"type": "lock.set", "target": target, "locked": False}, "history-clip-unlock")
        self.apply_lock_operation({"type": "mixer.setTrack", "trackIndex": 1, "gain": 0.4, "pan": 0, "muted": False, "solo": False}, "history-parent-edit")
        self.apply_lock_operation({"type": "lock.set", "target": target, "locked": True}, "history-clip-relock")
        response = self.request("POST", "/commands", self.command(5, {"type": "project.undo"}, "history-parent-undo"))
        self.assertEqual(response[1]["code"], "LOCKED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 5)

    def test_invalid_lock_document_is_preserved_and_source_cannot_be_forged(self):
        self.pair()
        operation = {"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": True}
        command = self.command(0, operation)
        self.assertEqual(self.request("POST", "/commands", command | {"source": "direct"})[0], 400)
        self.assertEqual(self.request("POST", "/commands", command | {"source": "ai"})[0], 400)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "lock.set", "target": {"type": "clip", "id": "missing"}, "locked": True}))[1]["code"], "TARGET_NOT_FOUND")
        self.apply_lock_operation(operation, "save-valid-lock")
        self.stop()
        document = json.loads((self.folder / "project.json").read_text())
        document["engine"]["locks"] = [{"type": "clip", "id": "missing"}]
        source = json.dumps(document)
        (self.folder / "project.json").write_text(source)
        self.start()
        self.pair()
        rejected = self.request("POST", "/commands", self.command(1, {"type": "transport.stop"}, "invalid-lock-document"))
        self.assertEqual((rejected[0], rejected[1]["revision"]), (200, 1))
        self.assertEqual((self.folder / "project.json").read_text(), source)

    def seed_branch_pattern(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        operations = [
            {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset["assetId"]},
            {"type": "sequence.assignPad", "padIndex": 3, "assetId": asset["assetId"]},
            {"type": "sequence.setStep", "padIndex": 0, "step": 0, "velocity": 1},
            {"type": "sequence.setStep", "padIndex": 3, "step": 0, "velocity": 0.8},
            {"type": "sequence.setStep", "padIndex": 3, "step": 96, "velocity": 0.9},
            {"type": "sequence.setStep", "padIndex": 3, "step": 100, "velocity": 0.7},
            {"type": "sequence.setEnabled", "enabled": True},
            {"type": "lock.set", "target": {"type": "pad", "id": "pad-0"}, "locked": True},
        ]
        for index, operation in enumerate(operations):
            self.apply_completed(index, operation, f"branch-setup-{index}")
        return self.request("GET", "/snapshot")[1]

    def generate_branch(self):
        baseline = self.request("GET", "/snapshot")[1]
        response = self.request("POST", "/commands", self.command(baseline["revision"], {
            "type": "branch.generate", "padIndex": 3, "startBar": 6, "barCount": 2, "seed": 42,
        }, "generate-branch"))
        self.assertEqual(response[0], 200, response[1])
        return baseline

    def branch_recipe(self, branch):
        return {key: branch[key] for key in ("recipeVersion", "seed", "padIndex", "startBar", "barCount", "projectId", "baselineRevision")}

    def wait_branch(self):
        for _ in range(200):
            snapshot = self.request("GET", "/snapshot")[1]
            if snapshot["branch"]["status"] != "rendering":
                self.assertEqual(snapshot["branch"]["status"], "ready", snapshot["branch"])
                return snapshot["branch"]
            time.sleep(0.05)
        self.fail("후보 준비 시간 초과")

    def test_branch_render_compare_select_is_one_atomic_undo_and_durable_id(self):
        baseline = self.seed_branch_pattern()
        original_file = (self.folder / "project.json").read_bytes()
        history_before = len(json.loads(original_file)["history"]["undo"])
        self.generate_branch()
        started = time.monotonic()
        self.assertEqual(self.request("GET", "/health")[0], 200)
        self.assertLess(time.monotonic() - started, 0.5)
        branch = self.wait_branch()
        current = self.request("GET", "/snapshot")[1]
        self.assertEqual(current["revision"], baseline["revision"])
        self.assertEqual(current["sequence"], baseline["sequence"])
        self.assertEqual((self.folder / "project.json").read_bytes(), original_file)
        self.assertEqual(len(branch["candidates"]), 4)
        self.assertEqual({entry["frames"] for entry in branch["candidates"]}, {192000})
        levels = [entry["matchedRms"] for entry in branch["candidates"]]
        self.assertLess(max(levels) - min(levels), 1e-8)
        self.assertNotIn("pluginState", json.dumps(branch))
        self.assertNotIn(".wav", json.dumps(branch))
        preview = self.request("POST", "/commands", self.command(baseline["revision"], {
            "type": "branch.preview", "branchId": branch["branchId"], "candidateId": "a",
        }, "preview-no-device"))
        self.assertEqual(preview[1]["code"], "DEVICE_REQUIRED")
        selection = self.command(baseline["revision"], {"type": "branch.select", "branchId": branch["branchId"], "candidateId": "a", "recipe": self.branch_recipe(branch)}, "select-branch")
        forged = selection | {"commandId": "forged-recipe", "operation": selection["operation"] | {"recipe": self.branch_recipe(branch) | {"seed": 99}}}
        self.assertEqual(self.request("POST", "/commands", forged)[1]["code"], "CANDIDATE_RECIPE_MISMATCH")
        self.assertEqual((self.folder / "project.json").read_bytes(), original_file)
        response = self.request("POST", "/commands", selection)
        self.assertIn(response[0], (200, 202), response[1])
        result = self.wait_command("select-branch")
        self.assertEqual((result["status"], result["revision"]), ("applied", baseline["revision"] + 1), result)
        selected = self.request("GET", "/snapshot")[1]
        self.assertEqual(selected["sequence"]["pads"][0], baseline["sequence"]["pads"][0])
        self.assertEqual(selected["sequence"]["pads"][3]["steps"][:96], baseline["sequence"]["pads"][3]["steps"][:96])
        self.assertNotEqual(selected["sequence"]["pads"][3]["steps"][96:], baseline["sequence"]["pads"][3]["steps"][96:])
        stored = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(len(stored["history"]["undo"]), history_before + 1)
        recorded = next(entry for entry in stored["commands"] if entry["result"]["commandId"] == "select-branch")
        self.assertEqual(json.loads(recorded["body"])["operation"]["recipe"], self.branch_recipe(branch))
        self.assertEqual(self.request("POST", "/commands", selection)[1], result)
        self.stop(); self.start(); self.pair()
        self.assertEqual(self.request("GET", "/commands/select-branch")[1], result)
        self.assertEqual(self.request("POST", "/commands", selection)[1], result)
        self.apply_completed(result["revision"], {"type": "project.undo"}, "undo-candidate")
        restored = self.request("GET", "/snapshot")[1]
        self.assertEqual(restored["sequence"], baseline["sequence"])
        self.assertEqual(restored["locks"], baseline["locks"])

    def test_branch_cancel_preserves_exact_baseline_document_and_stale_selection_rejects(self):
        baseline = self.seed_branch_pattern()
        original_file = (self.folder / "project.json").read_bytes()
        self.generate_branch(); branch = self.wait_branch()
        self.assertEqual(self.request("POST", "/commands", self.command(baseline["revision"], {
            "type": "branch.cancel", "branchId": branch["branchId"],
        }, "cancel-candidate"))[0], 200)
        self.assertEqual((self.folder / "project.json").read_bytes(), original_file)
        self.assertEqual(self.request("GET", "/snapshot")[1]["sequence"], baseline["sequence"])
        # A fresh ID is required for a new temporary comparison session.
        operation = {"type": "branch.generate", "padIndex": 3, "startBar": 6, "barCount": 2, "seed": 43}
        self.assertEqual(self.request("POST", "/commands", self.command(baseline["revision"], operation, "generate-new"))[0], 200)
        branch = self.wait_branch()
        self.apply_completed(baseline["revision"], {"type": "sequence.setStep", "padIndex": 3, "step": 97, "velocity": 0.5}, "manual-after-generation")
        changed = (self.folder / "project.json").read_bytes()
        rejected = self.request("POST", "/commands", self.command(baseline["revision"] + 1, {
            "type": "branch.select", "branchId": branch["branchId"], "candidateId": "b", "recipe": self.branch_recipe(branch),
        }, "stale-candidate"))
        self.assertEqual(rejected[1]["code"], "REVISION_CONFLICT")
        self.assertEqual((self.folder / "project.json").read_bytes(), changed)

    def test_branch_generation_respects_pad_and_parent_track_locks_and_strict_inputs(self):
        baseline = self.seed_branch_pattern()
        for target in [{"type": "pad", "id": "pad-3"}, {"type": "track", "id": "sampler"}]:
            revision = self.request("GET", "/snapshot")[1]["revision"]
            self.apply_completed(revision, {"type": "lock.set", "target": target, "locked": True}, "protect-" + target["id"])
            revision += 1
            denied = self.request("POST", "/commands", self.command(revision, {
                "type": "branch.generate", "padIndex": 3, "startBar": 6, "barCount": 2, "seed": 1,
            }, "locked-" + target["id"]))
            self.assertEqual(denied[1]["code"], "LOCKED")
            self.apply_completed(revision, {"type": "lock.set", "target": target, "locked": False}, "unprotect-" + target["id"])
        revision = self.request("GET", "/snapshot")[1]["revision"]
        for invalid in [
            {"type": "branch.generate", "padIndex": 3, "startBar": 7, "barCount": 2, "seed": 1},
            {"type": "branch.generate", "padIndex": 3, "startBar": 6, "barCount": 2, "seed": -1},
            {"type": "branch.select", "branchId": "x", "candidateId": "a", "operations": []},
        ]:
            self.assertEqual(self.request("POST", "/commands", self.command(revision, invalid))[0], 400)

    def test_origin_session_and_pairing_are_independent(self):
        denied = self.request("GET", "/health", origin="https://untrusted.example")
        self.assertEqual(denied[0], 403)
        self.assertEqual(denied[1]["message"], "허용하지 않은 사이트입니다.")
        self.assertEqual(self.request("GET", "/snapshot")[0], 401)
        self.assertEqual(self.request("OPTIONS", "/commands")[0], 204)
        self.assertEqual(self.request("GET", "/health", extra_headers={"Host": "untrusted.example"})[0], 403)
        self.assertEqual(self.request("POST", "/pair", {"protocolVersion": 4, "code": "wrong"})[0], 401)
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
            {"type": "project.exportWav", "path": "/private/export.wav"},
            {"type": "project.savePackage", "path": "/private/backup.ayotbi"},
            {"type": "project.openPackage", "path": "/private/backup.ayotbi"},
            {"type": "project.exportDocument", "path": "/private/project.ayotbi2"},
            {"type": "project.importDocument", "path": "/private/project.ayotbi2"},
            {"type": "shell.execute", "command": "arbitrary"},
            {"type": "plugin.setParameter", "index": 0.5, "value": 0.2},
        ]:
            self.assertEqual(self.request("POST", "/commands", self.command(0, operation))[0], 400)
        invalid_version = self.command(0, {"type": "transport.stop"}) | {"protocolVersion": 1}
        self.assertEqual(self.request("POST", "/commands", invalid_version)[0], 400)
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "transport.play"}))[1]["code"], "SAMPLE_REQUIRED")
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "project.exportWav"}))[1]["code"], "SAMPLE_REQUIRED")
        self.assertIsNone(self.request("GET", "/snapshot")[1]["exportStatus"])
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_project_identity_is_persisted_without_exposing_storage_paths(self):
        self.pair()
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertTrue(snapshot["projectId"].startswith("bridge-"))
        self.assertIsNone(snapshot["projectFilesStatus"])
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.3}))[0], 200)
        self.stop()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/snapshot")[1]["projectId"], snapshot["projectId"])

    def test_every_new_command_requires_current_project_identity(self):
        self.pair()
        original = self.request("GET", "/snapshot")[1]
        for operation in [{"type": "output.setGain", "value": 0.4}, {"type": "transport.stop"},
                          {"type": "project.openPackage"}, {"type": "sequence.setTempo", "tempoBpm": 90}]:
            stale = self.command(0, operation, "stale-project") | {"projectId": "bridge-" + "f" * 32}
            self.assertEqual(self.request("POST", "/commands", stale)[1]["code"], "PROJECT_CONFLICT")
        missing = self.command(0, {"type": "transport.stop"})
        missing.pop("projectId")
        self.assertEqual(self.request("POST", "/commands", missing)[0], 400)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], original["revision"])
        self.assertFalse(self.request("GET", "/snapshot")[1]["canUndo"])

    def test_asset_metadata_persists_without_changing_sound_history(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        self.apply_completed(0, {"type": "sample.useAsset", "assetId": asset["assetId"]}, "metadata-sample")
        before = json.loads((self.folder / "project.json").read_text())
        before_hash = hashlib.sha256((self.folder / "blobs" / (asset["assetId"] + ".wav")).read_bytes()).hexdigest()
        metadata = {"sourceBpm": 92.5, "rights": {"basis": "unknown", "reference": "사용권 미확인 원본"}}
        result = self.apply_completed(1, {"type": "asset.setMetadata", "assetId": asset["assetId"], "metadata": metadata}, "metadata-edit")
        self.assertEqual(result["revision"], 2)
        after = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(after["engine"], before["engine"])
        self.assertEqual(after["history"], before["history"])
        self.assertEqual(hashlib.sha256((self.folder / "blobs" / (asset["assetId"] + ".wav")).read_bytes()).hexdigest(), before_hash)
        self.stop()
        self.start()
        self.pair()
        current = self.request("GET", "/snapshot")[1]
        self.assertFalse(current["recoveryRequired"])
        self.assertEqual(current["protocolVersion"], 4)
        stored = next(item for item in current["assetMetadata"] if item["assetId"] == asset["assetId"])
        self.assertEqual(stored["rights"], metadata["rights"])
        self.assertEqual(stored["sourceBpm"], 92.5)
        self.assertEqual(self.request("GET", "/commands/metadata-edit")[1]["revision"], 2)

    def test_asset_metadata_validation_preserves_previous_file(self):
        self.pair()
        asset = self.upload_wave(self.wave_contents())
        metadata_file = self.folder / "asset-metadata" / (asset["assetId"] + ".json")
        original = metadata_file.read_bytes()
        for index, metadata in enumerate([
            {"sourceBpm": 0, "rights": {"basis": "unknown", "reference": ""}},
            {"sourceBpm": None, "rights": {"basis": "licensed", "reference": ""}},
            {"sourceBpm": None, "rights": {"basis": "unknown", "reference": "", "approved": True}},
        ]):
            reply = self.request("POST", "/commands", self.command(0, {"type": "asset.setMetadata", "assetId": asset["assetId"], "metadata": metadata}, f"invalid-metadata-{index}"))
            self.assertEqual(reply[0], 400, reply[1])
            self.assertEqual(metadata_file.read_bytes(), original)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_legacy_ledgers_preserve_original_bodies_for_lookup_only(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.3}))
        self.stop()
        path = self.folder / "project.json"
        document = json.loads(path.read_text())
        records = []
        for version, status in [(1, "applied"), (2, "pending"), (3, "pending")]:
            body = json.dumps({"protocolVersion": version, "commandId": f"legacy-{version}",
                               "expectedRevision": 0, "operation": {"type": "retired.operation", "unrecognized": ["원문", {"value": 2}]}}, ensure_ascii=False, indent=2)
            if version >= 3:
                body = json.dumps(json.loads(body) | {"projectId": self.project_id}, ensure_ascii=False, indent=2)
            records.append({"body": body, "result": {"commandId": f"legacy-{version}", "status": status, "revision": 1}})
        document["commands"] = records
        path.write_text(json.dumps(document, ensure_ascii=False))
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/commands/legacy-1")[1]["status"], "applied")
        self.assertEqual(self.request("GET", "/commands/legacy-2")[1]["code"], "RENDER_INTERRUPTED")
        for record in records:
            body = json.loads(record["body"])
            self.assertEqual(self.request("POST", "/commands", body)[0], 400)
            migrated = body | {"protocolVersion": 4, "projectId": self.project_id,
                               "expectedRevision": 1, "operation": {"type": "transport.stop"}}
            self.assertEqual(self.request("POST", "/commands", migrated)[1]["code"], "COMMAND_ID_REUSED")
        persisted = json.loads(path.read_text())["commands"]
        self.assertEqual([record["body"] for record in persisted], [record["body"] for record in records])
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 1)

    def test_failed_save_blocks_further_edits_but_preserves_results_and_stop(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.3}, "saved"))
        source = (self.folder / "project.json").read_bytes()
        blocker = self.folder / "project.pending.json"
        blocker.mkdir()
        (blocker / "preserve").write_text("block replacement")
        command = self.command(1, {"type": "output.setGain", "value": 0.4}, "unsaved")
        self.assertEqual(self.request("POST", "/commands", command)[0], 507)
        current = self.request("GET", "/snapshot")[1]
        self.assertTrue(current["recoveryRequired"])
        self.assertEqual(current["revision"], 2)
        self.assertEqual(self.request("GET", "/commands/unsaved")[1]["status"], "applied")
        self.assertEqual(self.request("POST", "/commands", command)[1]["revision"], 2)
        self.assertEqual(self.request("POST", "/commands", self.command(2, {"type": "output.setGain", "value": 0.9}, "blocked"))[1]["code"], "RECOVERY_REQUIRED")
        stop = self.request("POST", "/commands", self.command(2, {"type": "transport.stop"}, "readonly-stop"))
        self.assertEqual((stop[0], stop[1]["revision"]), (200, 2))
        self.assertFalse(self.request("GET", "/snapshot")[1]["playing"])
        self.assertEqual((self.folder / "project.json").read_bytes(), source)
        self.stop()
        (blocker / "preserve").unlink()
        blocker.rmdir()
        self.start()
        self.pair()
        restored = self.request("GET", "/snapshot")[1]
        self.assertEqual(restored["revision"], 1)
        self.assertAlmostEqual(restored["outputGain"], 0.3, places=5)
        self.assertFalse(restored["recoveryRequired"])

    def test_response_loss_recovers_the_same_durable_result_without_new_edit(self):
        self.pair()
        command = self.command(0, {"type": "output.setGain", "value": 0.4}, "lost-response")
        connection = http.client.HTTPConnection("127.0.0.1", 45821, timeout=8)
        connection.request("POST", "/commands", json.dumps(command), {"Origin": ORIGIN,
                           "Content-Type": "application/json", "Authorization": "Bearer " + self.token})
        connection.close()  # 응답을 읽기 전에 연결을 닫는다.
        for _ in range(100):
            status, result, _ = self.request("GET", "/commands/lost-response")
            if status == 200:
                break
            time.sleep(0.1)
        else:
            self.fail("응답이 유실된 명령 결과를 찾지 못했습니다.")
        self.assertEqual((result["status"], result["revision"]), ("applied", 1))
        self.assertEqual(self.request("POST", "/commands", command)[1], result)
        self.stop()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/commands/lost-response")[1], result)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 1)

    def test_hard_crash_during_pending_job_restores_previous_document_and_id(self):
        self.seed_sample(frames=48000 * 120)
        edits = {"startFrame": 0, "endFrame": 48000 * 120, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 12, "timeStretch": 2, "fadeInFrames": 0, "fadeOutFrames": 0}
        command = self.command(0, {"type": "sample.setEdits", "edits": edits}, "crashed-job")
        self.assertEqual(self.request("POST", "/commands", command)[0], 202)
        self.process.kill()
        self.process.wait(timeout=10)
        self.process = None
        pending = json.loads((self.folder / "project.json").read_text())
        original_body = pending["commands"][0]["body"]
        self.assertEqual(pending["commands"][0]["result"]["status"], "pending")
        self.start()
        self.pair()
        result = self.request("GET", "/commands/crashed-job")[1]
        self.assertEqual((result["status"], result["code"]), ("failed", "RENDER_INTERRUPTED"))
        self.assertEqual(self.request("POST", "/commands", command)[1], result)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)
        self.assertEqual(json.loads((self.folder / "project.json").read_text())["commands"][0]["body"], original_body)

    def test_save_failure_during_pending_job_blocks_worker_commit(self):
        self.seed_sample(frames=48000 * 120)
        edits = {"startFrame": 0, "endFrame": 48000 * 120, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 12, "timeStretch": 2, "fadeInFrames": 0, "fadeOutFrames": 0}
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "sample.setEdits", "edits": edits}, "pending-save"))[0], 202)
        path = self.folder / "project.json"
        pending_source = path.read_bytes()
        blocker = self.folder / "project.pending.json"
        blocker.mkdir()
        (blocker / "preserve").write_text("block replacement")
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "transport.stop"}, "stop-fails-save"))[0], 507)
        self.assertEqual(self.wait_command("pending-save")["status"], "failed")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertTrue(snapshot["recoveryRequired"])
        self.assertEqual(snapshot["revision"], 0)
        self.assertEqual(snapshot["sample"]["edits"]["gain"], 1)
        self.assertEqual(path.read_bytes(), pending_source)
        self.stop()
        (blocker / "preserve").unlink()
        blocker.rmdir()
        self.start()
        self.pair()
        self.assertEqual(self.request("GET", "/commands/pending-save")[1]["code"], "RENDER_INTERRUPTED")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 0)

    def test_sequence_worker_does_not_swap_after_readonly_transition(self):
        self.seed_sample(frames=48000 * 120)
        asset_id = self.request("GET", "/snapshot")[1]["sample"]["assetId"]
        edits = {"startFrame": 0, "endFrame": 48000 * 120, "gain": 0.5, "reversed": True,
                 "pitchSemitones": 12, "timeStretch": 2, "fadeInFrames": 0, "fadeOutFrames": 0}
        operation = {"type": "sequence.assignPad", "padIndex": 0, "assetId": asset_id, "edits": edits}
        self.assertEqual(self.request("POST", "/commands", self.command(0, operation, "pending-sequence"))[0], 202)
        original = (self.folder / "project.json").read_bytes()
        blocker = self.folder / "project.pending.json"
        blocker.mkdir()
        (blocker / "preserve").write_text("block replacement")
        self.assertEqual(self.request("POST", "/commands", self.command(0, {"type": "transport.stop"}, "stop-sequence-fails"))[0], 507)
        result = self.wait_command("pending-sequence")
        self.assertEqual(result["status"], "failed")
        snapshot = self.request("GET", "/snapshot")[1]
        self.assertTrue(snapshot["recoveryRequired"])
        self.assertEqual(snapshot["revision"], 0)
        self.assertEqual(snapshot["sequence"]["pads"][0]["assetId"], "")
        self.assertEqual((self.folder / "project.json").read_bytes(), original)

    def test_command_byte_limit_refuses_new_commands_before_applying(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.3}, "saved"))
        self.stop()
        path = self.folder / "project.json"
        document = json.loads(path.read_text())
        records, used = [], 0
        target = 64 * 1024 * 1024 - 12000
        while used < target:
            identifier = f"retained-{len(records)}"
            body = {"protocolVersion": 2, "commandId": identifier, "expectedRevision": 0,
                    "operation": {"type": "retired.operation", "retained": ""}}
            result = {"commandId": identifier, "status": "applied", "revision": 1}
            overhead = len(json.dumps(body).encode()) + len(json.dumps(result).encode())
            body["operation"]["retained"] = "x" * min(95000, target - used - overhead)
            text = json.dumps(body)
            records.append({"body": text, "result": result})
            used += len(text.encode()) + len(json.dumps(result).encode())
        document["commands"] = records
        path.write_text(json.dumps(document))
        self.start()
        self.pair()
        response = self.request("POST", "/commands", self.command(1, {"type": "output.setGain", "value": 0.9}, "over-bytes"))
        self.assertEqual(response[1]["code"], "SESSION_BYTES_LIMIT", response[1])
        self.assertEqual(self.request("GET", "/commands/retained-0")[1]["status"], "applied")
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 1)
        self.assertFalse(self.request("GET", "/snapshot")[1]["recoveryRequired"])

    def test_invalid_ledger_and_deep_documents_remain_readonly_and_unchanged(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.3}, "saved"))
        self.stop()
        path = self.folder / "project.json"
        valid = json.loads(path.read_text())
        for corruption in ["duplicate", "body", "result-id", "revision", "count", "depth", "size", "unsupported-state"]:
            with self.subTest(corruption=corruption):
                document = json.loads(json.dumps(valid))
                if corruption == "duplicate": document["commands"] *= 2
                elif corruption == "body": document["commands"][0]["body"] = "{}"
                elif corruption == "result-id": document["commands"][0]["result"]["commandId"] = "other"
                elif corruption == "revision": document["commands"][0]["result"]["revision"] = 2
                elif corruption == "count": document["commands"] *= 65537
                elif corruption == "depth": document["engine"]["unexpected"] = json.loads("[" * 65 + "0" + "]" * 65)
                elif corruption == "unsupported-state": document["engine"]["futureEngineField"] = {"preserve": True}
                if corruption == "size":
                    with path.open("wb") as output: output.truncate(128 * 1024 * 1024 + 1)
                else: path.write_text(json.dumps(document))
                source_hash = hashlib.sha256(path.read_bytes()).hexdigest()
                self.start()
                self.pair()
                snapshot = self.request("GET", "/snapshot")[1]
                self.assertTrue(snapshot["recoveryRequired"])
                self.assertEqual(self.request("POST", "/commands", self.command(snapshot["revision"], {"type": "output.setGain", "value": 0.9}, "blocked"))[1]["code"], "RECOVERY_REQUIRED")
                self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), source_hash)
                self.stop()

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
            self.assertEqual(self.request("POST", "/pair", {"protocolVersion": 4, "code": "wrong"})[0], 401)
        self.assertEqual(self.request("POST", "/pair", {"protocolVersion": 4, "code": "wrong"})[0], 429)

    def test_undo_redo_survive_restart_and_new_edits_discard_redo(self):
        self.pair()
        def apply(revision, operation, identifier):
            response = self.request("POST", "/commands", self.command(revision, operation, identifier))
            self.assertEqual(response[0], 200, response[1])
        apply(0, {"type": "output.setGain", "value": 0.4}, "gain-a")
        apply(1, {"type": "output.setGain", "value": 0.7}, "gain-b")
        apply(2, {"type": "project.undo"}, "undo-b")
        self.stop()
        self.start()
        self.pair()
        restored = self.request("GET", "/snapshot")[1]
        self.assertEqual(restored["revision"], 3)
        self.assertTrue(restored["canUndo"])
        self.assertTrue(restored["canRedo"])
        self.assertAlmostEqual(restored["outputGain"], 0.4, places=5)
        apply(3, {"type": "transport.stop"}, "stop")
        apply(4, {"type": "project.redo"}, "redo-b")
        self.assertAlmostEqual(self.request("GET", "/snapshot")[1]["outputGain"], 0.7, places=5)
        apply(5, {"type": "project.undo"}, "undo-again")
        apply(6, {"type": "output.setGain", "value": 0.9}, "new-branch")
        self.assertFalse(self.request("GET", "/snapshot")[1]["canRedo"])
        self.assertEqual(self.request("POST", "/commands", self.command(7, {"type": "project.redo"}, "empty"))[1]["code"], "REDO_EMPTY")
        saved = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(saved["history"]["version"], 1)
        self.assertEqual(len(saved["history"]["undo"]), 2)
        self.assertEqual(saved["history"]["redo"], [])

    def test_history_retains_the_latest_128_edits(self):
        self.pair()
        for index in range(132):
            response = self.request("POST", "/commands", self.command(index, {"type": "output.setGain", "value": 0.3 if index % 2 == 0 else 0.6}, f"edit-{index}"))
            self.assertEqual(response[0], 200)
        saved = json.loads((self.folder / "project.json").read_text())
        self.assertEqual(len(saved["history"]["undo"]), 128)
        self.assertEqual(saved["revision"], 132)

    def test_invalid_history_is_preserved_and_blocks_edits(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.4}))
        self.stop()
        document = json.loads((self.folder / "project.json").read_text())
        document["history"] = {"version": 1, "undo": [{"unknown": True}], "redo": []}
        source = json.dumps(document)
        (self.folder / "project.json").write_text(source)
        self.start()
        self.pair()
        response = self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "invalid"))
        self.assertEqual(response[1]["code"], "RECOVERY_REQUIRED")
        self.assertEqual((self.folder / "project.json").read_text(), source)

    def test_missing_history_asset_is_preserved_and_blocks_edits(self):
        self.pair()
        self.request("POST", "/commands", self.command(0, {"type": "output.setGain", "value": 0.4}))
        self.stop()
        document = json.loads((self.folder / "project.json").read_text())
        missing = dict(document["engine"], sampleAssetId="f" * 64)
        document["history"] = {"version": 1, "undo": [missing], "redo": []}
        source = json.dumps(document)
        (self.folder / "project.json").write_text(source)
        self.start()
        self.pair()
        response = self.request("POST", "/commands", self.command(1, {"type": "project.undo"}, "failed"))
        self.assertEqual(response[1]["code"], "RECOVERY_REQUIRED")
        self.assertEqual((self.folder / "project.json").read_text(), source)
        self.assertEqual(self.request("GET", "/snapshot")[1]["revision"], 1)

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
