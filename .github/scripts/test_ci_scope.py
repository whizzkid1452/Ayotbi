"""Regression tests for changes that must never silently skip validation."""

import contextlib
import io
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import ci_scope


class ScopeTests(unittest.TestCase):
    def test_prose_only_keeps_formatting(self):
        self.assertEqual(ci_scope.classify(["README.md", "docs/nested/guide.md"]), (False, False))

    def test_web_only_keeps_entire_web_suite(self):
        for path in ("apps/web/src/app.tsx", "apps/web/package.json", "apps/web/src/test.test.ts", "apps/web/index.html"):
            with self.subTest(path=path):
                self.assertEqual(ci_scope.classify(["docs/guide.md", path]), (True, False))

    def test_shared_native_tooling_and_unknown_files_run_both(self):
        for path in (
            "native/bridge/main.cpp", "CMakeLists.txt", "packages/protocol/src/bridge-protocol.ts",
            "packages/protocol/src/fixtures/project-v2.json", "package.json", "pnpm-lock.yaml",
            "pnpm-workspace.yaml", "tsconfig.json", "eslint.config.mjs", "vitest.config.ts",
            ".prettierrc.json", "licenses/signalsmith-linear.txt", "scripts/test-native-bridge.py",
            "scripts/evidence/licenses.py", ".github/workflows/check.yml", ".github/scripts/ci_scope.py",
            "apps/ai-plan-api/src/server.ts", "apps/ai-plan-api/evals/korean-edit-150.json",
            "docs/evidence/verification.json", "docs/evidence/screenshot.png", "new-subsystem/source.cpp",
        ):
            with self.subTest(path=path):
                self.assertEqual(ci_scope.classify([path]), (True, True))

    def test_empty_diff_is_conservative(self):
        self.assertEqual(ci_scope.classify([]), (True, True))

    def test_mixed_changes_cannot_hide_native(self):
        self.assertEqual(ci_scope.classify(["README.md", "apps/web/src/app.tsx", "native/a.cpp"]), (True, True))

    def test_no_three_hundred_file_cutoff(self):
        self.assertEqual(ci_scope.classify([f"docs/{i}.md" for i in range(350)] + ["native/a.cpp"]), (True, True))

    def test_unavailable_range_falls_back_to_full(self):
        with patch.object(ci_scope, "changed_paths", side_effect=subprocess.CalledProcessError(128, "git")):
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(ci_scope.select("push", "a" * 40, "b" * 40, Path.cwd()), (True, True))

    def test_invalid_events_refs_and_initial_push_fall_back_to_full(self):
        for event, base, head in (("push", "0" * 40, "a" * 40), ("push", "", ""), ("other", "a" * 40, "b" * 40), ("push", "--help", "b" * 40)):
            with self.subTest(event=event, base=base), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(ci_scope.select(event, base, head, Path.cwd()), (True, True))

    def test_output_and_summary_never_claim_skipped_native_tests_passed(self):
        with tempfile.TemporaryDirectory() as temporary:
            output, summary = Path(temporary) / "output", Path(temporary) / "summary"
            with patch.dict(os.environ, {"GITHUB_OUTPUT": str(output), "GITHUB_STEP_SUMMARY": str(summary)}):
                with patch.object(ci_scope, "select", return_value=(False, False)), contextlib.redirect_stdout(io.StringIO()):
                    ci_scope.main()
            self.assertEqual(output.read_text(), "full=false\nnative=false\n")
            self.assertIn("format check only", summary.read_text())
            self.assertIn("not run (unaffected)", summary.read_text())


class GitRangeTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.run_git("init", "-q", "-b", "main")
        self.run_git("config", "user.name", "CI Test")
        self.run_git("config", "user.email", "ci@example.invalid")
        self.base = self.commit("README.md")

    def run_git(self, *arguments):
        return ci_scope.git(*arguments, cwd=self.root).decode().strip()

    def commit(self, path):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(path)
        self.run_git("add", "-A")
        self.run_git("commit", "-qm", "fixture")
        return self.run_git("rev-parse", "HEAD")

    def test_multi_commit_push_includes_earlier_native_edit(self):
        self.commit("native/early.cpp")
        head = self.commit("docs/later.md")
        self.assertEqual(ci_scope.select("push", self.base, head, self.root), (True, True))

    def test_pr_with_later_docs_commit_still_checks_earlier_native_edit(self):
        self.commit("native/early.cpp")
        head = self.commit("docs/later.md")
        self.assertEqual(ci_scope.select("pull_request", self.base, head, self.root), (True, True))

    def test_separate_pushes_have_different_scopes_so_must_not_cancel_each_other(self):
        first = self.commit("native/early.cpp")
        second = self.commit("docs/later.md")
        self.assertEqual(ci_scope.select("push", self.base, first, self.root), (True, True))
        self.assertEqual(ci_scope.select("push", first, second, self.root), (False, False))

    def test_pr_uses_merge_base_not_changes_only_on_base_branch(self):
        self.run_git("checkout", "-qb", "feature")
        head = self.commit("apps/web/view.tsx")
        self.run_git("checkout", "-q", "main")
        base = self.commit("native/base-only.cpp")
        self.assertEqual(ci_scope.changed_paths("pull_request", base, head, self.root), ["apps/web/view.tsx"])

    def test_native_to_docs_rename_includes_deleted_path(self):
        base = self.commit("native/old.cpp")
        (self.root / "docs").mkdir()
        self.run_git("mv", "native/old.cpp", "docs/renamed.md")
        head = self.commit("README.md")
        self.assertEqual(set(ci_scope.changed_paths("push", base, head, self.root)), {"native/old.cpp", "docs/renamed.md"})
        self.assertEqual(ci_scope.select("push", base, head, self.root), (True, True))

    def test_deleted_native_file_still_runs_both(self):
        base = self.commit("native/old.cpp")
        self.run_git("rm", "native/old.cpp")
        head = self.commit("docs/deletion.md")
        self.assertIn("native/old.cpp", ci_scope.changed_paths("push", base, head, self.root))

    def test_nul_delimiter_preserves_newline_in_filename(self):
        path = "native/line\nbreak.cpp"
        head = self.commit(path)
        self.assertEqual(ci_scope.changed_paths("push", self.base, head, self.root), [path])

    def test_large_actual_diff_includes_last_native_file(self):
        for index in range(350):
            target = self.root / f"docs/{index}.md"
            target.parent.mkdir(exist_ok=True)
            target.write_text("prose")
        head = self.commit("native/last.cpp")
        self.assertEqual(len(ci_scope.changed_paths("push", self.base, head, self.root)), 351)
        self.assertEqual(ci_scope.select("push", self.base, head, self.root), (True, True))


if __name__ == "__main__":
    unittest.main()
