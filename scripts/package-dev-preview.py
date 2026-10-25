"""로컬 개발 프리뷰만 만든다. 서명·공증·업로드·인증 정보 수집을 수행하지 않는다."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import plistlib
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
APP_NAME = "Ayotbi Bridge.app"
APP_EXECUTABLE = f"{APP_NAME}/Contents/MacOS/Ayotbi Bridge"
WORKER_EXECUTABLE = f"{APP_NAME}/Contents/Helpers/Ayotbi Plugin Worker"
FORMAT = "ayotbi.dev-preview"
MAX_ARCHIVE_BYTES = 1024 * 1024 * 1024
MAX_PAYLOAD_BYTES = 2 * MAX_ARCHIVE_BYTES
SUPPORTED_PROTOCOL_VERSIONS = (3, 4)
BUILD_ENVIRONMENT_NAMES = ("PATH", "HOME", "TMPDIR", "LANG", "LC_ALL", "TZ", "DEVELOPER_DIR", "SDKROOT", "MACOSX_DEPLOYMENT_TARGET", "SOURCE_DATE_EPOCH")


class PreviewError(ValueError):
    pass


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def json_text(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, indent=2) + "\n"


def _macho_runtime_metadata(source, file_size):
    names = {0x01000007: "x86_64", 0x0100000C: "arm64"}

    def read_at(offset, length):
        if offset < 0 or length < 0 or offset + length > file_size:
            raise PreviewError("Mach-O 실행 파일의 범위를 벗어난 메타데이터입니다.")
        source.seek(offset)
        value = source.read(length)
        if len(value) != length:
            raise PreviewError("Mach-O 실행 파일이 잘렸습니다.")
        return value

    def version(value):
        result = (value >> 16, (value >> 8) & 255, value & 255)
        if result[0] < 10:
            raise PreviewError("실행 파일의 최소 macOS 버전이 잘못됐습니다.")
        return result

    def thin(offset, length, expected_cpu=None):
        if length < 32:
            raise PreviewError("64비트 Mach-O 실행 파일이 필요합니다.")
        header = read_at(offset, 32)
        endian = {b"\xcf\xfa\xed\xfe": "<", b"\xfe\xed\xfa\xcf": ">"}.get(header[:4])
        if endian is None:
            raise PreviewError("지원하는 64비트 Mach-O 실행 파일이 아닙니다.")
        cpu, _, kind, count, command_bytes, _, _ = struct.unpack_from(endian + "7I", header, 4)
        if cpu not in names or kind != 2 or (expected_cpu is not None and cpu != expected_cpu):
            raise PreviewError("CPU 아키텍처 또는 실행 파일 형식이 잘못됐습니다.")
        if count > 4096 or command_bytes > 1024 * 1024 or 32 + command_bytes > length:
            raise PreviewError("Mach-O load command 크기 한도를 넘었습니다.")
        commands = read_at(offset + 32, command_bytes)
        cursor = 0
        build_version = legacy_version = None
        for _ in range(count):
            if cursor + 8 > len(commands):
                raise PreviewError("Mach-O load command가 잘렸습니다.")
            command, size = struct.unpack_from(endian + "2I", commands, cursor)
            if size < 8 or size % 4 or cursor + size > len(commands):
                raise PreviewError("Mach-O load command의 범위가 잘못됐습니다.")
            if command == 0x32:  # LC_BUILD_VERSION
                if size < 24 or build_version is not None:
                    raise PreviewError("LC_BUILD_VERSION이 없거나 중복됐습니다.")
                platform, minimum, _, tools = struct.unpack_from(endian + "4I", commands, cursor + 8)
                if platform != 1 or tools > 128 or size != 24 + 8 * tools:
                    raise PreviewError("macOS LC_BUILD_VERSION 구조가 잘못됐습니다.")
                build_version = version(minimum)
            elif command == 0x24:  # LC_VERSION_MIN_MACOSX fallback
                if size != 16 or legacy_version is not None:
                    raise PreviewError("LC_VERSION_MIN_MACOSX 구조가 잘못됐습니다.")
                legacy_version = version(struct.unpack_from(endian + "I", commands, cursor + 8)[0])
            cursor += size
        if cursor != command_bytes or (build_version is None and legacy_version is None):
            raise PreviewError("실행 파일의 최소 macOS 버전을 확인하지 못했습니다.")
        if build_version is not None and legacy_version is not None and build_version != legacy_version:
            raise PreviewError("실행 파일의 최소 macOS 버전 선언이 서로 다릅니다.")
        return names[cpu], build_version if build_version is not None else legacy_version

    magic = read_at(0, 4)
    fat_formats = {b"\xca\xfe\xba\xbe": (">", 20), b"\xca\xfe\xba\xbf": (">", 32),
                   b"\xbe\xba\xfe\xca": ("<", 20), b"\xbf\xba\xfe\xca": ("<", 32)}
    if magic in fat_formats:
        endian, stride = fat_formats[magic]
        count = struct.unpack(endian + "I", read_at(4, 4))[0]
        if not 1 <= count <= 8:
            raise PreviewError("Universal 실행 파일의 아키텍처 수가 잘못됐습니다.")
        entries = read_at(8, count * stride)
        slices = []
        for index in range(count):
            cpu = struct.unpack_from(endian + "I", entries, index * stride)[0]
            offset, length = struct.unpack_from(endian + ("2Q" if stride == 32 else "2I"), entries, index * stride + 8)
            if offset < 8 + count * stride or length < 32 or offset + length > file_size:
                raise PreviewError("Universal 실행 파일의 slice 범위가 잘못됐습니다.")
            slices.append((offset, length, cpu))
        ordered = sorted(slices)
        if any(first[0] + first[1] > second[0] for first, second in zip(ordered, ordered[1:])):
            raise PreviewError("Universal 실행 파일의 slice가 겹칩니다.")
        parsed = [thin(offset, length, cpu) for offset, length, cpu in slices]
    else:
        parsed = [thin(0, file_size)]
    if len({name for name, _ in parsed}) != len(parsed):
        raise PreviewError("실행 파일의 CPU 아키텍처가 중복됐습니다.")

    def text(value):
        major, minor, patch = value
        return f"{major}.{minor}" + (f".{patch}" if patch else "")

    return {"architectures": sorted(name for name, _ in parsed),
            "minimumMacOS": text(max(value for _, value in parsed)),
            "minimumMacOSByArchitecture": {name: text(value) for name, value in sorted(parsed)}}


def macho_runtime_metadata(path):
    with path.open("rb") as source:
        return _macho_runtime_metadata(source, path.stat().st_size)


def macho_architectures(path):
    return macho_runtime_metadata(path)["architectures"]


def validate_runtime_pair(bridge, worker):
    if bridge["architectures"] != worker["architectures"]:
        raise PreviewError("Bridge와 plugin worker의 CPU 아키텍처가 다릅니다.")
    if bridge["minimumMacOSByArchitecture"] != worker["minimumMacOSByArchitecture"]:
        raise PreviewError("Bridge와 plugin worker의 최소 macOS 버전이 다릅니다.")


def safe_files(root):
    if root.is_symlink() or not root.is_dir():
        raise PreviewError("실제 빌드 폴더가 필요합니다.")
    for path in sorted(root.rglob("*")):
        if path.is_symlink() or (not path.is_file() and not path.is_dir()):
            raise PreviewError("심볼릭 링크나 특수 파일은 개발 프리뷰에 넣지 않습니다.")
        if path.is_file():
            if path.name.startswith(".env") or path.suffix.lower() in (".pem", ".key", ".p12", ".pfx") or path.name in ("pairing.json", "project.pending.json"):
                raise PreviewError("인증 정보 또는 실행 상태 파일을 프리뷰에 넣을 수 없습니다.")
            if path.stat().st_mode & (stat.S_ISUID | stat.S_ISGID):
                raise PreviewError("특수 실행 권한을 가진 파일은 허용하지 않습니다.")
            yield path


def inspect_inputs(app, web):
    list(safe_files(app))
    list(safe_files(web))
    bridge = app / "Contents/MacOS/Ayotbi Bridge"
    worker = app / "Contents/Helpers/Ayotbi Plugin Worker"
    for executable in (bridge, worker):
        if not executable.is_file() or executable.stat().st_mode & 0o111 == 0:
            raise PreviewError("Bridge와 Contents/Helpers/Ayotbi Plugin Worker 실행 파일이 모두 필요합니다.")
    bridge_runtime, worker_runtime = macho_runtime_metadata(bridge), macho_runtime_metadata(worker)
    validate_runtime_pair(bridge_runtime, worker_runtime)
    try:
        info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    except (OSError, plistlib.InvalidFileException) as error:
        raise PreviewError("앱 버전 정보를 읽지 못했습니다.") from error
    if info.get("CFBundleExecutable") != "Ayotbi Bridge" or not info.get("CFBundleShortVersionString"):
        raise PreviewError("앱 실행 파일과 버전 정보가 일치하지 않습니다.")
    if not (web / "index.html").is_file() or not any((web / "assets").glob("*.js")):
        raise PreviewError("완성된 웹 빌드가 필요합니다.")
    for name in ("signalsmith-linear.txt", "signalsmith-stretch.txt"):
        if not (app / "Contents/Resources/licenses" / name).is_file():
            raise PreviewError("앱의 필수 라이선스 고지가 빠졌습니다.")
    return {"architectures": bridge_runtime["architectures"], "appVersion": info["CFBundleShortVersionString"],
            "bundleId": info.get("CFBundleIdentifier"), "minimumMacOS": bridge_runtime["minimumMacOS"]}


def source_protocol_version(repo):
    source = (repo / "packages/protocol/src/bridge-protocol.ts").read_text()
    matches = re.findall(r"export const PROTOCOL_VERSION\s*=\s*(\d+)\s*;", source)
    if len(matches) != 1 or int(matches[0]) not in SUPPORTED_PROTOCOL_VERSIONS:
        raise PreviewError("지원하는 bridge protocol 소스로 빌드해 주세요.")
    return int(matches[0])


def assemble_preview(app, web, output, provenance, protocol_version=None):
    protocol_version = source_protocol_version(ROOT) if protocol_version is None else protocol_version
    if type(protocol_version) is not int or protocol_version not in SUPPORTED_PROTOCOL_VERSIONS:
        raise PreviewError("지원하는 bridge protocol 소스로 빌드해 주세요.")
    details = inspect_inputs(app, web)
    output = Path(output)
    if output.suffix.lower() != ".zip":
        raise PreviewError("출력 파일은 .zip 확장자로 선택해 주세요.")
    if output.exists() or output.with_suffix(".zip.sha256").exists():
        raise PreviewError("기존 결과물을 덮어쓰지 않습니다. 새 출력 경로를 선택해 주세요.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ayotbi-preview-") as temporary:
        payload = Path(temporary)
        shutil.copytree(app, payload / APP_NAME)
        shutil.copytree(web, payload / "web")
        (payload / "README_KO.md").write_text(RUN_GUIDE, encoding="utf-8")
        entries = []
        total = 0
        for path in safe_files(payload):
            size = path.stat().st_size
            total += size
            if total > MAX_PAYLOAD_BYTES:
                raise PreviewError("개발 프리뷰 파일 크기 한도를 넘었습니다.")
            entries.append({"path": path.relative_to(payload).as_posix(), "bytes": size,
                            "sha256": digest(path), "mode": stat.S_IMODE(path.stat().st_mode)})
        manifest = {"format": FORMAT, "schemaVersion": 1, "stage": "private-development-preview",
                    "protocolVersion": protocol_version, "app": details, "source": provenance,
                    "executables": [APP_EXECUTABLE, WORKER_EXECUTABLE], "files": entries,
                    "externalGates": {"developerIdSigning": "not-verified", "appleNotarization": "not-verified",
                                      "fiveUserValidation": "not-performed", "twentyUserValidation": "not-performed",
                                      "realModelEvaluation": "not-performed"}}
        (payload / "manifest.json").write_text(json_text(manifest), encoding="utf-8")
        pending = output.with_suffix(output.suffix + ".pending")
        if pending.exists():
            raise PreviewError("이전 임시 결과물을 먼저 확인하거나 새 출력 경로를 선택해 주세요.")
        try:
            with zipfile.ZipFile(pending, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
                for path in safe_files(payload):
                    item = zipfile.ZipInfo(path.relative_to(payload).as_posix(), date_time=(1980, 1, 1, 0, 0, 0))
                    item.create_system = 3
                    item.compress_type = zipfile.ZIP_DEFLATED
                    item.external_attr = (stat.S_IFREG | stat.S_IMODE(path.stat().st_mode)) << 16
                    with path.open("rb") as source, archive.open(item, "w") as target:
                        shutil.copyfileobj(source, target, 1024 * 1024)
            verify_archive(pending)
            os.link(pending, output)
        finally:
            pending.unlink(missing_ok=True)
    checksum = digest(output)
    with output.with_suffix(".zip.sha256").open("x", encoding="utf-8") as checksum_file:
        checksum_file.write(f"{checksum}  {output.name}\n")
    return manifest


def verify_archive(path):
    if path.stat().st_size > MAX_ARCHIVE_BYTES:
        raise PreviewError("개발 프리뷰 아카이브 크기 한도를 넘었습니다.")
    with zipfile.ZipFile(path) as archive:
        files = archive.infolist()
        names = [entry.filename for entry in files]
        if len(names) > 10000 or len(names) != len(set(names)) or sum(entry.file_size for entry in files) > MAX_PAYLOAD_BYTES:
            raise PreviewError("중복 항목 또는 파일 개수·크기 한도를 넘었습니다.")
        for entry in files:
            value = PurePosixPath(entry.filename)
            if value.is_absolute() or value.as_posix() != entry.filename or ".." in value.parts or any(character in entry.filename for character in ("\\", "\x00", "\r", "\n")) or stat.S_IFMT(entry.external_attr >> 16) not in (0, stat.S_IFREG):
                raise PreviewError("아카이브 경로 또는 파일 형식이 안전하지 않습니다.")
        if "manifest.json" not in names or archive.getinfo("manifest.json").file_size > 8 * 1024 * 1024:
            raise PreviewError("프리뷰 파일 목록이 없거나 너무 큽니다.")
        try:
            manifest = json.loads(archive.read("manifest.json"))
        except (ValueError, RecursionError) as error:
            raise PreviewError("프리뷰 파일 목록을 읽지 못했습니다.") from error
        if not isinstance(manifest, dict) or manifest.get("format") != FORMAT or manifest.get("schemaVersion") != 1 or (type(manifest.get("protocolVersion")) is not int or manifest["protocolVersion"] not in SUPPORTED_PROTOCOL_VERSIONS):
            raise PreviewError("지원하는 개발 프리뷰 형식이 아닙니다.")
        entries = manifest.get("files")
        if not isinstance(entries, list) or any(not isinstance(entry, dict) or
            not isinstance(entry.get("path"), str) or not isinstance(entry.get("bytes"), int) or entry["bytes"] < 0 or
            not isinstance(entry.get("mode"), int) or not 0 <= entry["mode"] <= 0o777 or
            not isinstance(entry.get("sha256"), str) or not re.fullmatch("[a-f0-9]{64}", entry["sha256"]) for entry in entries):
            raise PreviewError("프리뷰 파일 목록의 필드가 잘못됐습니다.")
        expected = [entry["path"] for entry in entries]
        if len(expected) != len(set(expected)) or set(names) != set(expected) | {"manifest.json"}:
            raise PreviewError("파일 목록과 아카이브 내용이 다릅니다.")
        for entry in manifest["files"]:
            item = archive.getinfo(entry["path"])
            value = hashlib.sha256()
            with archive.open(item) as source:
                for chunk in iter(lambda: source.read(1024 * 1024), b""):
                    value.update(chunk)
            if item.file_size != entry["bytes"] or value.hexdigest() != entry["sha256"] or stat.S_IMODE(item.external_attr >> 16) != entry["mode"]:
                raise PreviewError("아카이브 파일의 크기·SHA256·실행 권한이 다릅니다.")
        for required in (APP_EXECUTABLE, WORKER_EXECUTABLE, "web/index.html", "README_KO.md"):
            if required not in expected:
                raise PreviewError("필수 앱·worker·웹·안내 파일이 빠졌습니다.")
        for executable in (APP_EXECUTABLE, WORKER_EXECUTABLE):
            if stat.S_IMODE(archive.getinfo(executable).external_attr >> 16) & 0o111 == 0:
                raise PreviewError("앱 또는 worker 실행 권한이 없습니다.")
        runtimes = []
        for executable in (APP_EXECUTABLE, WORKER_EXECUTABLE):
            with archive.open(executable) as source:
                runtimes.append(_macho_runtime_metadata(source, archive.getinfo(executable).file_size))
        validate_runtime_pair(*runtimes)
        app = manifest.get("app")
        if not isinstance(app, dict) or app.get("architectures") != runtimes[0]["architectures"] or app.get("minimumMacOS") != runtimes[0]["minimumMacOS"]:
            raise PreviewError("파일 목록의 최소 macOS 버전·아키텍처가 실제 실행 파일과 다릅니다.")
        return manifest


def build_environment():
    # 인증 변수, VITE_*와 NODE_OPTIONS는 값도 읽거나 전달하지 않는다.
    return {name: os.environ[name] for name in BUILD_ENVIRONMENT_NAMES if name in os.environ}


def require_no_web_environment_files(repo):
    for folder in (repo, repo / "apps/web"):
        for name in (".env", ".env.local", ".env.production", ".env.production.local"):
            path = folder / name
            if path.exists() or path.is_symlink():
                raise PreviewError("웹 빌드용 환경 파일이 없는 소스에서 프리뷰를 빌드해 주세요.")


def run(arguments, repo):
    subprocess.run(arguments, cwd=repo, check=True, env=build_environment())


def capture(arguments, repo):
    return subprocess.check_output(arguments, cwd=repo, text=True, env=build_environment()).strip()


def build_preview(args):
    repo = args.repo.resolve()
    if sys.platform != "darwin":
        raise PreviewError("앱 빌드는 macOS 개발 환경에서 실행해 주세요.")
    if capture(["git", "status", "--porcelain", "--untracked-files=normal"], repo):
        raise PreviewError("커밋한 소스에서 프리뷰를 빌드해 주세요. 변경 사항이 남아 있습니다.")
    require_no_web_environment_files(repo)
    source_commit = capture(["git", "rev-parse", "HEAD"], repo)
    package = json.loads((repo / "package.json").read_text())
    node = capture(["node", "--version"], repo).removeprefix("v")
    pnpm = capture(["pnpm", "--version"], repo)
    if node != package["engines"]["node"] or package["packageManager"] != "pnpm@" + pnpm:
        raise PreviewError("package.json에 고정한 Node와 pnpm 버전이 필요합니다.")
    protocol_version = source_protocol_version(repo)
    build = repo / "build/dev-preview-native"
    run(["pnpm", "install", "--frozen-lockfile"], repo)
    run(["pnpm", "build"], repo)
    run(["cmake", "-S", str(repo), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release", *args.cmake_arg], repo)
    run(["cmake", "--build", str(build), "--target", "AyotbiBridge", "--clean-first", "--parallel", "3"], repo)
    app = build / "AyotbiBridge_artefacts/Release" / APP_NAME
    provenance = {"commit": source_commit, "dirty": False,
                  "configuration": "Release", "node": node, "pnpm": pnpm,
                  "cmake": capture(["cmake", "--version"], repo).splitlines()[0],
                  "macOSSDK": capture(["xcrun", "--show-sdk-version"], repo),
                  "compiler": capture(["c++", "--version"], repo).splitlines()[0],
                  "buildEnvironmentPolicy": "allowlisted-no-auth-or-vite-injection",
                  "webEnvironmentFiles": "absent",
                  "packagerSha256": digest(Path(__file__)),
                  "lockfileSha256": digest(repo / "pnpm-lock.yaml")}
    if capture(["git", "status", "--porcelain", "--untracked-files=normal"], repo) or capture(["git", "rev-parse", "HEAD"], repo) != source_commit:
        raise PreviewError("빌드 중 소스가 변경돼 프리뷰 생성을 중단했습니다.")
    assemble_preview(app, repo / "apps/web/dist", args.output.resolve(), provenance, protocol_version)
    print("개발 프리뷰 묶음과 SHA256 검증 완료:", args.output.resolve())


RUN_GUIDE = """# Ayotbi 개발 프리뷰\n\n이 묶음은 로컬 개발 확인용입니다. 일반 사용자 설치 승인이나 Apple 서명·공증을 완료한 배포판이 아닙니다. macOS가 실행을 차단하면 중단하고 서명·공증된 빌드를 요청하세요. 보안 설정을 끄거나 경고를 우회하는 절차는 포함하지 않습니다.\n\n1. 압축을 풀고 `manifest.json`의 소스 커밋, CPU 아키텍처, 앱 버전을 확인합니다. 원본 ZIP 옆의 `.sha256`과 파일 해시도 대조할 수 있습니다.\n2. 직접 빌드한 개발 환경에서 `Ayotbi Bridge.app`을 macOS 기본 열기 동작으로 실행합니다. `Contents/Helpers/Ayotbi Plugin Worker`는 앱에 포함되어 있어야 합니다. 별도 설치하지 않습니다.\n3. 압축을 푼 폴더에서 `python3 -m http.server 5173 --bind 127.0.0.1 --directory web`로 웹 파일을 제공합니다. Chrome에서 `http://localhost:5173`을 엽니다. 외부 주소로 서버를 노출하지 않습니다.\n4. 브리지의 연결 코드를 웹에 입력하고 로컬 접근 허용 요청을 확인합니다. 사용이 끝나면 브리지를 닫고 웹 서버를 중지합니다. 프로젝트 원본과 세션은 이 묶음에 포함하지 않습니다.\n\nAI 기능에는 별도 AI 계획 서버와 공급자 설정이 필요합니다. 이 묶음은 API 키를 포함하지 않으며 실제 공급자 응답이나 모델 품질 검증을 완료했다는 의미가 아닙니다. 사용자 5명·20명 검증, 실제 모델 평가, Apple 배포 서명·공증은 별도 외부 완료 조건입니다.\n"""


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="서명하지 않은 macOS 로컬 개발 프리뷰 빌드와 파일 무결성 검증")
    parser.add_argument("--repo", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, default=ROOT / "build/releases/Ayotbi-development-preview.zip")
    parser.add_argument("--cmake-arg", action="append", default=[])
    parser.add_argument("--verify", type=Path)
    args = parser.parse_args()
    try:
        if args.verify:
            verify_archive(args.verify)
            print("프리뷰 파일 목록·SHA256·실행 권한 검증 완료")
        else:
            build_preview(args)
    except (PreviewError, OSError, ValueError, KeyError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        print("개발 프리뷰 생성·검증 실패:", str(error), file=sys.stderr)
        raise SystemExit(1)
