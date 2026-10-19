"""장치·플러그인·인증 자료를 열지 않고 재현에 필요한 환경을 기록한다."""

from datetime import datetime, timezone
import json
from pathlib import Path
import platform
import re
import subprocess

from .files import describe_file, read_cmake_cache, read_native_pins


def run_command(arguments: list[str], root: Path) -> str | None:
    try:
        result = subprocess.run(
            arguments, cwd=root, capture_output=True, text=True, timeout=20
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    return result.stdout.strip() if result.returncode == 0 else None


def read_version(arguments: list[str], root: Path, run=run_command) -> str | None:
    output = run(arguments, root)
    if not output:
        return None
    # 실행 경로·홈 디렉터리가 섞인 원문 대신 버전 숫자만 기록한다.
    version = re.search(r"\d+\.\d+(?:\.\d+)?(?:[a-z0-9.-]*)?", output.splitlines()[0])
    return version.group(0) if version else None


def collect_environment(root: Path, run=run_command) -> dict:
    head = run(["git", "rev-parse", "HEAD"], root)
    status = run(["git", "status", "--porcelain"], root)
    cache = read_cmake_cache(root)
    package = json.loads((root / "package.json").read_text(encoding="utf-8"))
    binary = (
        root
        / "build/native/AyotbiBridge_artefacts/Debug/Ayotbi Bridge.app/Contents/MacOS/Ayotbi Bridge"
    )
    bundle = root / "apps/web/dist"
    web_files = {}
    if bundle.is_dir():
        for path in sorted(bundle.rglob("*")):
            if path.is_file() and not path.is_symlink():
                web_files[path.relative_to(bundle).as_posix()] = describe_file(path)
    return {
        "formatVersion": 1,
        "generatedAtUtc": datetime.now(timezone.utc).isoformat(),
        "source": {
            "commit": head if head and re.fullmatch(r"[a-f0-9]{40}", head) else None,
            "dirty": bool(status) if status is not None else None,
            "lockfile": describe_file(root / "pnpm-lock.yaml"),
        },
        "platform": {
            "system": platform.system(),
            "release": platform.release(),
            "architecture": platform.machine(),
            "macosVersion": platform.mac_ver()[0] or None,
        },
        "toolchain": {
            "python": platform.python_version(),
            "node": read_version(["node", "--version"], root, run),
            "pnpmNode": read_version(["pnpm", "exec", "node", "--version"], root, run),
            "pnpm": read_version(["pnpm", "--version"], root, run),
            "cmake": read_version(["cmake", "--version"], root, run),
            "compiler": read_version(["c++", "--version"], root, run),
            "expectedNode": package["engines"]["node"],
            "expectedPackageManager": package["packageManager"],
        },
        "native": {
            "configured": bool(cache),
            "buildType": (
                cache.get("CMAKE_BUILD_TYPE")
                if cache.get("CMAKE_BUILD_TYPE")
                in ["Debug", "Release", "RelWithDebInfo", "MinSizeRel"]
                else None
            ),
            "sourceOverrides": [
                name
                for name in ["JUCE", "HTTPLIB"]
                if cache.get("FETCHCONTENT_SOURCE_DIR_" + name)
            ],
            "declaredSources": read_native_pins(root),
            "binaryObserved": describe_file(binary) if binary.is_file() else None,
        },
        "webFilesObserved": web_files,
        "observationLimits": {
            "binaryBuildCommitVerified": False,
            "browserPairing": "not-probed",
            "httpsPermissions": "not-probed",
            "audioDevice": "not-probed",
            "externalPlugins": "not-probed",
            "g0Passed": False,
        },
    }
