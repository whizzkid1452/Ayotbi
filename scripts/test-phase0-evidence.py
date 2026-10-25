"""환경 기록의 민감 정보 제외·설치 범위·고지 원문 보존을 검사한다."""

import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from evidence.environment import collect_environment, read_version
from evidence.files import describe_file, write_json
from evidence.licenses import collect_javascript_licenses, collect_native_licenses
from evidence.tests import collect_test_summary, write_unittest_summary


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="ayotbi-evidence-test-")
        self.root = Path(self.temporary.name)
        self.output = self.root / "build/evidence/test"
        write_json(
            self.root / "package.json",
            {"engines": {"node": "26.4.0"}, "packageManager": "pnpm@11.25.0"},
        )
        (self.root / "pnpm-lock.yaml").write_text("lockfileVersion: 9.0\n")
        (self.root / "CMakeLists.txt").write_text(
            "FetchContent_Declare(JUCE\n URL https://github.com/juce-framework/JUCE/archive/refs/tags/9.0.4.tar.gz\n URL_HASH SHA256="
            + "a" * 64
            + ")\n"
        )

    def tearDown(self):
        self.temporary.cleanup()

    def create_package(
        self, name="fixture-package", license_text="Copyright test\nMIT license\n"
    ):
        folder = self.root / "node_modules" / name
        folder.mkdir(parents=True)
        write_json(folder / "package.json", {"name": name, "version": "1.0.0"})
        if license_text:
            (folder / "LICENSE").write_text(license_text)
        row = {
            "name": name,
            "versions": ["1.0.0"],
            "paths": [str(folder)],
            "license": "MIT",
            "homepage": "https://example.invalid/?private=do-not-copy",
        }
        return folder, row

    def create_native_sources(self):
        juce = self.root / "vendor/juce"
        httplib = self.root / "vendor/httplib"
        vst3 = juce / "modules/juce_audio_processors_headless/format_types/VST3_SDK"
        vst3.mkdir(parents=True)
        httplib.mkdir(parents=True)
        (juce / "LICENSE.md").write_text("JUCE license fixture\n")
        (vst3 / "LICENSE.txt").write_text("VST3 license fixture\n")
        (httplib / "LICENSE").write_text("MIT fixture\n")
        write_json(
            juce / "JUCE.spdx.json",
            {
                "packages": [
                    {
                        "name": "JUCE",
                        "versionInfo": "9.0.4",
                        "licenseDeclared": "AGPL-3.0-only OR LicenseRef-JUCE-Commercial",
                    }
                ]
            },
        )
        cache = self.root / "build/native/CMakeCache.txt"
        cache.parent.mkdir(parents=True, exist_ok=True)
        cache.write_text(
            f"JUCE_SOURCE_DIR:STATIC={juce}\nhttplib_SOURCE_DIR:STATIC={httplib}\nCMAKE_BUILD_TYPE:STRING=Debug\n"
        )
        return juce

    def test_version_output_excludes_executable_paths(self):
        for source, expected in [
            ("v26.4.0", "26.4.0"),
            ("Apple clang version 16.0.0\nInstalledDir: /private/toolchain", "16.0.0"),
            (None, None),
            ("unavailable", None),
        ]:
            self.assertEqual(
                read_version(["unused"], self.root, lambda *_: source), expected
            )

    def test_environment_only_runs_allowed_read_only_commands(self):
        calls = []

        def run(arguments, _):
            calls.append(arguments)
            if arguments == ["git", "rev-parse", "HEAD"]:
                return "a" * 40
            if arguments == ["git", "status", "--porcelain"]:
                return " M /private/do-not-copy"
            return "v26.4.0\n/private/do-not-copy"

        result = collect_environment(self.root, run)
        self.assertTrue(result["source"]["dirty"])
        self.assertNotIn("/private", json.dumps(result))
        self.assertEqual(
            {call[0] for call in calls}, {"git", "node", "pnpm", "cmake", "c++"}
        )
        self.assertFalse(result["observationLimits"]["g0Passed"])
        self.assertEqual(result["observationLimits"]["audioDevice"], "not-probed")

    def test_missing_tools_and_build_are_not_successful_observations(self):
        result = collect_environment(self.root, lambda *_: None)
        self.assertIsNone(result["toolchain"]["node"])
        self.assertIsNone(result["source"]["dirty"])
        self.assertIsNone(result["native"]["binaryObserved"])
        self.assertEqual(result["webFilesObserved"], {})

    def test_installed_notice_bytes_and_production_scope_are_preserved(self):
        folder, row = self.create_package()
        _, development = self.create_package("fixture-tool")
        result = collect_javascript_licenses(
            self.root,
            self.output,
            lambda _, production: {"MIT": [row] if production else [row, development]},
        )
        self.assertEqual(result["productionCount"], 1)
        package = result["packages"][0]
        self.assertEqual(package["scope"], "production")
        notice = package["notices"][0]
        self.assertEqual(
            (self.output / notice["file"]).read_bytes(),
            (folder / "LICENSE").read_bytes(),
        )
        self.assertEqual(
            notice["sha256"],
            hashlib.sha256((folder / "LICENSE").read_bytes()).hexdigest(),
        )
        self.assertNotIn(str(self.root), json.dumps(result))
        self.assertNotIn("do-not-copy", json.dumps(result))

    def test_added_dsp_dependencies_preserve_upstream_notices_and_pins(self):
        self.create_native_sources()
        cmake = self.root / "CMakeLists.txt"
        cmake.write_text(cmake.read_text() + "FetchContent_Declare(signalsmith-stretch\n URL https://github.com/Signalsmith-Audio/signalsmith-stretch/archive/pinned.tar.gz\n URL_HASH SHA256=" + "b" * 64 + ")\n")
        dependency = self.root / "build/native/_deps/signalsmith-stretch-src"
        dependency.mkdir(parents=True)
        notice = b"MIT License\nCopyright Signalsmith Audio\n"
        (dependency / "LICENSE.txt").write_bytes(notice)
        result = collect_native_licenses(self.root, self.output)
        self.assertIn("signalsmith-stretch", [entry["name"] for entry in result["declaredSources"]])
        copied = result["notices"]["signalsmith-stretch"]
        self.assertEqual((self.output / copied["file"]).read_bytes(), notice)
        self.assertNotIn(str(self.root), json.dumps(result))
        (dependency / "LICENSE.txt").unlink()
        with self.assertRaisesRegex(ValueError, "signalsmith-stretch"):
            collect_native_licenses(self.root, self.output)

    def test_missing_notice_is_explicitly_flagged(self):
        _, row = self.create_package(license_text="")
        result = collect_javascript_licenses(
            self.root, self.output, lambda *_: {"MIT": [row]}
        )
        self.assertTrue(result["packages"][0]["reviewRequired"])
        self.assertEqual(result["packages"][0]["notices"], [])

    def test_package_identity_mismatch_is_rejected(self):
        _, row = self.create_package()
        row["name"] = "other-package"
        with self.assertRaisesRegex(ValueError, "식별자"):
            collect_javascript_licenses(
                self.root, self.output, lambda *_: {"MIT": [row]}
            )

    def test_package_path_outside_installation_is_rejected(self):
        _, row = self.create_package()
        row["paths"] = [str(self.root / "private")]
        with self.assertRaisesRegex(ValueError, "설치 범위"):
            collect_javascript_licenses(
                self.root, self.output, lambda *_: {"MIT": [row]}
            )

    def test_production_dependency_cannot_disappear_from_inventory(self):
        _, row = self.create_package()
        with self.assertRaisesRegex(ValueError, "누락"):
            collect_javascript_licenses(
                self.root,
                self.output,
                lambda _, production: {"MIT": [row] if production else []},
            )

    def test_native_inventory_preserves_upstream_notice_without_source_paths(self):
        juce = self.create_native_sources()
        result = collect_native_licenses(self.root, self.output)
        copied = self.output / result["notices"]["juceInventory"]["file"]
        self.assertEqual(copied.read_bytes(), (juce / "JUCE.spdx.json").read_bytes())
        self.assertNotIn(str(self.root), json.dumps(result))
        self.assertEqual(result["juceUpstreamPackages"][0]["version"], "9.0.4")

    def test_missing_native_sources_are_not_recorded_as_verified(self):
        with self.assertRaisesRegex(ValueError, "먼저 준비"):
            collect_native_licenses(self.root, self.output)

    def test_artifact_fingerprint_contains_only_hash_and_length(self):
        source = self.root / "public-file"
        source.write_bytes(b"hello")
        self.assertEqual(
            describe_file(source),
            {
                "sha256": "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824",
                "byteLength": 5,
            },
        )

    def test_test_summary_excludes_absolute_paths_and_failure_logs(self):
        write_json(
            self.root / "build/evidence/web-tests.raw.json",
            {
                "success": False,
                "numTotalTests": 1,
                "numPassedTests": 0,
                "numFailedTests": 1,
                "numPendingTests": 0,
                "testResults": [
                    {
                        "name": str(
                            self.root / "packages/protocol/src/example.test.ts"
                        ),
                        "status": "failed",
                        "assertionResults": [
                            {"failureMessages": ["Bearer do-not-copy; /private/file"]}
                        ],
                    }
                ],
            },
        )
        result = collect_test_summary(self.root, "javascript")
        self.assertFalse(result["javascript"]["success"])
        self.assertEqual(
            result["javascript"]["files"][0]["file"],
            "packages/protocol/src/example.test.ts",
        )
        self.assertNotIn(str(self.root), json.dumps(result))
        self.assertNotIn("do-not-copy", json.dumps(result))

    def test_missing_test_reports_are_not_passes(self):
        result = collect_test_summary(self.root, "all")
        self.assertEqual(
            result,
            {
                "javascript": {"collected": False},
                "collector": {"collected": False},
                "native": {"collected": False},
            },
        )


if __name__ == "__main__":
    program = unittest.main(verbosity=2, exit=False)
    write_unittest_summary(
        program.result,
        Path(__file__).resolve().parents[1] / "build/evidence/collector-tests.json",
    )
    raise SystemExit(0 if program.result.wasSuccessful() else 1)
