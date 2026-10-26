"""Select checks conservatively; uncertainty always requests full validation."""

import os
from pathlib import Path, PurePosixPath
import re
import subprocess


def classify(paths: list[str]) -> tuple[bool, bool]:
    """Return (full web check, macOS check). Empty/unknown changes run both."""
    if not paths:
        return True, True
    full, native = False, False
    for path in paths:
        # Only prose is exempt. JSON evidence, fixtures, licenses and new paths
        # deliberately fall through to both checks.
        if path == "README.md" or (
            path.startswith("docs/") and PurePosixPath(path).suffix == ".md"
        ):
            continue
        full = True
        if not path.startswith("apps/web/"):
            native = True
    return full, native


def git(*arguments: str, cwd: Path) -> bytes:
    return subprocess.check_output(
        ["git", *arguments], cwd=cwd, stderr=subprocess.PIPE, timeout=30
    )


def changed_paths(event: str, base: str, head: str, cwd: Path) -> list[str]:
    if event not in ("pull_request", "push"):
        raise ValueError("unsupported event")
    for ref in (base, head):
        if not re.fullmatch(r"[a-f0-9]{40}", ref) or ref == "0" * 40:
            raise ValueError("missing or invalid commit")
    if event == "pull_request":
        # Match PR's three-dot diff; push instead uses the entire before/after
        # range so multiple pushed commits cannot hide an earlier native edit.
        base = git("merge-base", base, head, cwd=cwd).decode().strip()
    # Treat renames as deletion + addition so moving native code into a docs
    # path cannot evade checks. NUL delimiters preserve unusual file names.
    raw = git("diff", "--name-only", "--no-renames", "-z", base, head, "--", cwd=cwd)
    return [path.decode("utf-8") for path in raw.split(b"\0") if path]


def select(event: str, base: str, head: str, cwd: Path) -> tuple[bool, bool]:
    try:
        return classify(changed_paths(event, base, head, cwd))
    except (ValueError, OSError, subprocess.SubprocessError):
        # No API pagination/300-file limit or network service is involved.
        # A shallow/unavailable base or undecodable filename must not skip CI.
        print("::warning::Change range unavailable; running all checks.")
        return True, True


def main() -> None:
    full, native = select(
        os.environ.get("CI_EVENT", ""),
        os.environ.get("CI_BASE", ""),
        os.environ.get("CI_HEAD", ""),
        Path(__file__).resolve().parents[2],
    )
    output = f"full={str(full).lower()}\nnative={str(native).lower()}\n"
    if destination := os.environ.get("GITHUB_OUTPUT"):
        with Path(destination).open("a", encoding="utf-8") as stream:
            stream.write(output)
    print(output, end="")
    if destination := os.environ.get("GITHUB_STEP_SUMMARY"):
        with Path(destination).open("a", encoding="utf-8") as stream:
            stream.write(
                f"Web: {'full check + evidence' if full else 'format check only'}. "
                f"Native: {'full macOS check + evidence' if native else 'not run (unaffected)'}.\n"
            )


if __name__ == "__main__":
    main()
