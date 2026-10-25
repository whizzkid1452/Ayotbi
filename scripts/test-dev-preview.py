"""패키지 형식·누락·해시·실행 권한을 검사한다. fixture 실행 파일을 실행하지 않는다."""
import importlib.util
import json
from pathlib import Path
import plistlib
import stat
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("dev_preview", ROOT / "scripts/package-dev-preview.py")
preview = importlib.util.module_from_spec(spec)
spec.loader.exec_module(preview)


def macho_fixture(cpu=0x0100000C, minimum=(15, 0, 0), legacy=False, endian="<"):
    packed_version = minimum[0] << 16 | minimum[1] << 8 | minimum[2]
    command = struct.pack(endian + "4I", 0x24, 16, packed_version, 0) if legacy else struct.pack(endian + "6I", 0x32, 24, 1, packed_version, 0, 0)
    return struct.pack(endian + "8I", 0xFEEDFACF, cpu, 0, 2, 1, len(command), 0, 0) + command


def universal_fixture(slices, fat64=False):
    stride = 32 if fat64 else 20
    offset = 8 + stride * len(slices)
    entries, contents = [], []
    for cpu, payload in slices:
        entries.append(struct.pack(">IIQQII", cpu, 0, offset, len(payload), 0, 0) if fat64 else struct.pack(">IIIII", cpu, 0, offset, len(payload), 0))
        contents.append(payload)
        offset += len(payload)
    return struct.pack(">II", 0xCAFEBABF if fat64 else 0xCAFEBABE, len(slices)) + b"".join(entries + contents)


class PreviewTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="ayotbi-preview-test-")
        self.root = Path(self.temporary.name)
        self.app = self.root / preview.APP_NAME
        self.web = self.root / "web-build"
        self.bridge = self.app / "Contents/MacOS/Ayotbi Bridge"
        self.worker = self.app / "Contents/Helpers/Ayotbi Plugin Worker"
        for path in (self.bridge, self.worker):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(macho_fixture())
            path.chmod(0o755)
        (self.app / "Contents/Info.plist").write_bytes(plistlib.dumps({
            "CFBundleExecutable": "Ayotbi Bridge", "CFBundleShortVersionString": "0.1.0",
            "CFBundleIdentifier": "com.ayotbi.bridge.phase0", "LSMinimumSystemVersion": "13.0"}))
        licenses = self.app / "Contents/Resources/licenses"
        licenses.mkdir(parents=True)
        for name in ("signalsmith-linear.txt", "signalsmith-stretch.txt"):
            (licenses / name).write_text("license test fixture")
        (self.web / "assets").mkdir(parents=True)
        (self.web / "index.html").write_text('<script src="/assets/app.js"></script>')
        (self.web / "assets/app.js").write_text("/* static web build fixture */")
        self.source = {"commit": "a" * 40, "configuration": "Release", "dirty": False}

    def tearDown(self):
        self.temporary.cleanup()

    def assemble(self, name="preview.zip"):
        output = self.root / name
        preview.assemble_preview(self.app, self.web, output, self.source)
        return output

    def test_identical_inputs_create_identical_zip_with_complete_manifest(self):
        first, second = self.assemble(), self.assemble("again.zip")
        self.assertEqual(first.read_bytes(), second.read_bytes())
        self.assertTrue(first.with_suffix(".zip.sha256").read_text().startswith(preview.digest(first)))
        manifest = preview.verify_archive(first)
        self.assertEqual(manifest["app"]["architectures"], ["arm64"])
        self.assertEqual(manifest["app"]["minimumMacOS"], "15.0")
        self.assertEqual(manifest["source"], self.source)
        self.assertEqual(manifest["protocolVersion"], preview.source_protocol_version(ROOT))
        self.assertEqual(manifest["stage"], "private-development-preview")
        self.assertEqual(manifest["externalGates"]["appleNotarization"], "not-verified")
        self.assertEqual(manifest["externalGates"]["twentyUserValidation"], "not-performed")
        entries = {entry["path"]: entry for entry in manifest["files"]}
        self.assertEqual(entries[preview.WORKER_EXECUTABLE]["mode"] & 0o111, 0o111)
        self.assertNotIn("OPENAI_API_KEY", json.dumps(manifest))
        with zipfile.ZipFile(first) as archive:
            self.assertEqual(archive.read(preview.WORKER_EXECUTABLE), self.worker.read_bytes())
            self.assertIn("보안 설정을 끄거나", archive.read("README_KO.md").decode())

    def test_build_environment_does_not_forward_credentials_or_web_injection(self):
        environment = {"PATH": "/mock/bin", "HOME": "/mock/home", "LANG": "C",
                       "OPENAI_API_KEY": "mock-do-not-forward", "AYOTBI_AI_APP_TOKEN": "mock-do-not-forward",
                       "VITE_PRIVATE_VALUE": "mock-do-not-forward", "NODE_OPTIONS": "mock-do-not-forward"}
        with patch.object(preview.os, "environ", environment), patch.object(preview.subprocess, "run") as run:
            preview.run(["pnpm", "build"], self.root)
            self.assertEqual(run.call_args.kwargs["env"], {"PATH": "/mock/bin", "HOME": "/mock/home", "LANG": "C"})
        preview.require_no_web_environment_files(self.root)
        private = self.root / "apps/web/.env.production.local"
        private.parent.mkdir(parents=True)
        private.write_text("not read by packager")
        with self.assertRaises(preview.PreviewError): preview.require_no_web_environment_files(self.root)
        self.assertEqual(private.read_text(), "not read by packager")

    def test_supported_protocols_come_from_the_selected_source(self):
        source = self.root / "packages/protocol/src/bridge-protocol.ts"
        source.parent.mkdir(parents=True)
        for version in (3, 4):
            source.write_text(f"export const PROTOCOL_VERSION = {version};")
            self.assertEqual(preview.source_protocol_version(self.root), version)
            output = self.root / f"protocol-{version}.zip"
            preview.assemble_preview(self.app, self.web, output, self.source, version)
            self.assertEqual(preview.verify_archive(output)["protocolVersion"], version)
        for text in ("export const PROTOCOL_VERSION = 5;", "export const PROTOCOL_VERSION = 3; export const PROTOCOL_VERSION = 4;", ""):
            source.write_text(text)
            with self.assertRaises(preview.PreviewError): preview.source_protocol_version(self.root)

    def test_missing_worker_never_produces_archive(self):
        self.worker.unlink()
        with self.assertRaises(preview.PreviewError): self.assemble()
        self.assertFalse((self.root / "preview.zip").exists())

    def test_worker_permissions_and_architecture_must_match(self):
        self.worker.chmod(0o644)
        with self.assertRaises(preview.PreviewError): self.assemble()
        self.worker.chmod(0o755)
        self.worker.write_bytes(macho_fixture(cpu=0x01000007))
        with self.assertRaises(preview.PreviewError): self.assemble()

    def test_actual_load_commands_override_missing_or_inaccurate_plist_minimum(self):
        info = plistlib.loads((self.app / "Contents/Info.plist").read_bytes())
        for value in (None, "14.0"):
            if value is None: info.pop("LSMinimumSystemVersion", None)
            else: info["LSMinimumSystemVersion"] = value
            (self.app / "Contents/Info.plist").write_bytes(plistlib.dumps(info))
            self.assertEqual(preview.inspect_inputs(self.app, self.web)["minimumMacOS"], "15.0")
        self.bridge.write_bytes(macho_fixture(legacy=True, minimum=(13, 4, 1), endian=">"))
        self.worker.write_bytes(macho_fixture(legacy=True, minimum=(13, 4, 1)))
        self.assertEqual(preview.inspect_inputs(self.app, self.web)["minimumMacOS"], "13.4.1")

    def test_missing_conflicting_or_truncated_runtime_metadata_is_rejected(self):
        for contents in (
            struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 0, 0, 0, 0),
            macho_fixture()[:-1],
            macho_fixture()[:32] + struct.pack("<6I", 0x32, 24, 2, 15 << 16, 0, 0),
            macho_fixture()[:32] + struct.pack("<6I", 0x32, 0xFFFFFFF0, 1, 15 << 16, 0, 0),
        ):
            self.worker.write_bytes(contents)
            with self.assertRaises(preview.PreviewError): self.assemble()
        self.worker.write_bytes(macho_fixture(minimum=(14, 0, 0)))
        with self.assertRaises(preview.PreviewError): self.assemble()
        repeated = macho_fixture()[32:]
        self.worker.write_bytes(struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 2, 48, 0, 0) + repeated * 2)
        with self.assertRaises(preview.PreviewError): self.assemble()
        legacy = struct.pack("<4I", 0x24, 16, 14 << 16, 0)
        self.worker.write_bytes(struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 2, 40, 0, 0) + repeated + legacy)
        with self.assertRaises(preview.PreviewError): self.assemble()

    def test_universal_slices_are_bounded_and_compared_by_architecture(self):
        slices = [(0x0100000C, macho_fixture()), (0x01000007, macho_fixture(cpu=0x01000007, minimum=(14, 0, 0)))]
        for fat64 in (False, True):
            for executable in (self.bridge, self.worker): executable.write_bytes(universal_fixture(slices, fat64))
            metadata = preview.inspect_inputs(self.app, self.web)
            self.assertEqual(metadata["minimumMacOS"], "15.0")
            self.assertEqual(metadata["architectures"], ["arm64", "x86_64"])
            changed = [(0x0100000C, macho_fixture(minimum=(14, 0, 0))), slices[1]]
            self.worker.write_bytes(universal_fixture(changed, fat64))
            with self.assertRaises(preview.PreviewError): preview.inspect_inputs(self.app, self.web)
        self.worker.write_bytes(universal_fixture(slices)[:-1])
        with self.assertRaises(preview.PreviewError): self.assemble()
        self.worker.write_bytes(universal_fixture([(0x01000007, macho_fixture())]))
        with self.assertRaises(preview.PreviewError): self.assemble()

    def test_zip_minimum_os_is_rechecked_against_the_executables(self):
        output = self.assemble()
        def change_manifest(entry, data):
            if entry.filename == "manifest.json":
                value = json.loads(data)
                value["app"]["minimumMacOS"] = "14.0"
                data = json.dumps(value).encode()
            return entry, data
        changed = self.rewritten(output, "wrong-minimum.zip", change_manifest)
        with self.assertRaises(preview.PreviewError): preview.verify_archive(changed)

    def test_wrong_executable_or_missing_notice_is_rejected(self):
        original = self.worker.read_bytes()
        self.worker.write_text("not a macOS executable")
        with self.assertRaises(preview.PreviewError): self.assemble()
        self.worker.write_bytes(original)
        (self.app / "Contents/Resources/licenses/signalsmith-linear.txt").unlink()
        with self.assertRaises(preview.PreviewError): self.assemble()

    def test_links_and_credentials_are_not_copied(self):
        (self.web / "outside").symlink_to(self.worker)
        with self.assertRaises(preview.PreviewError): self.assemble()
        (self.web / "outside").unlink()
        private = self.web / ".env.local"
        private.write_text("private fixture; never package")
        with self.assertRaises(preview.PreviewError): self.assemble()
        self.assertEqual(private.read_text(), "private fixture; never package")

    def test_existing_archive_and_pending_are_preserved(self):
        output = self.assemble()
        original = output.read_bytes()
        with self.assertRaises(preview.PreviewError): self.assemble()
        self.assertEqual(output.read_bytes(), original)
        pending = self.root / "other.zip.pending"
        pending.write_bytes(b"previous output")
        with self.assertRaises(preview.PreviewError): self.assemble("other.zip")
        self.assertEqual(pending.read_bytes(), b"previous output")

    def rewritten(self, output, name, replacement=None, extra=None):
        result = self.root / name
        with zipfile.ZipFile(output) as source, zipfile.ZipFile(result, "w") as target:
            for entry in source.infolist():
                data = source.read(entry)
                if replacement: entry, data = replacement(entry, data)
                target.writestr(entry, data)
            if extra: target.writestr(extra, b"extra")
        return result

    def test_changed_file_content_and_unlisted_file_are_rejected(self):
        output = self.assemble()
        modified = self.rewritten(output, "modified.zip", lambda entry, data:
            (entry, data + b"changed") if entry.filename == "web/index.html" else (entry, data))
        with self.assertRaises(preview.PreviewError): preview.verify_archive(modified)
        additional = self.rewritten(output, "extra.zip", extra="not-in-manifest.txt")
        with self.assertRaises(preview.PreviewError): preview.verify_archive(additional)

    def test_zip_traversal_and_executable_mode_change_are_rejected(self):
        output = self.assemble()
        traversal = self.rewritten(output, "traversal.zip", extra="../outside")
        with self.assertRaises(preview.PreviewError): preview.verify_archive(traversal)
        def remove_execute(entry, data):
            if entry.filename == preview.WORKER_EXECUTABLE:
                entry.external_attr = (stat.S_IFREG | 0o644) << 16
            return entry, data
        modified = self.rewritten(output, "mode.zip", remove_execute)
        with self.assertRaises(preview.PreviewError): preview.verify_archive(modified)


if __name__ == "__main__":
    unittest.main(verbosity=2)
