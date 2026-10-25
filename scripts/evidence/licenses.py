"""설치 메타데이터·원문 고지를 기록하며 배포 허가를 판정하지 않는다."""

import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from .files import describe_file, read_native_pins, read_native_sources

NOTICE_NAME = re.compile(r"^(licen[cs]e|copying|notice)(?:[._-].*)?$", re.IGNORECASE)


def read_pnpm_licenses(root: Path, production: bool) -> dict:
    arguments = ["pnpm", "licenses", "list", "--json"]
    if production:
        arguments.append("--prod")
    result = subprocess.run(
        arguments, cwd=root, capture_output=True, text=True, timeout=60, check=True
    )
    return json.loads(result.stdout)


def copy_notice(source: Path, output: Path, relative: Path) -> dict:
    destination = output / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)
    return {"file": relative.as_posix(), **describe_file(destination)}


def collect_javascript_licenses(
    root: Path, output: Path, read=read_pnpm_licenses
) -> dict:
    production = {
        (row["name"], version)
        for rows in read(root, True).values()
        for row in rows
        for version in row["versions"]
    }
    packages = {}
    for rows in read(root, False).values():
        for row in rows:
            for folder in row["paths"]:
                package_folder = Path(folder).resolve()
                if not package_folder.is_relative_to((root / "node_modules").resolve()):
                    raise ValueError("패키지 경로가 워크스페이스 설치 범위 밖에 있음")
                metadata = json.loads(
                    (package_folder / "package.json").read_text(encoding="utf-8")
                )
                name, version = metadata["name"], metadata["version"]
                if name != row["name"] or version not in row["versions"]:
                    raise ValueError("라이선스 목록과 설치된 패키지 식별자가 다름")
                key = name + "@" + version
                if key in packages:
                    continue
                notice_key = hashlib.sha256(key.encode()).hexdigest()[:24]
                notices = []
                for path in sorted(package_folder.iterdir()):
                    if (
                        path.is_file()
                        and not path.is_symlink()
                        and NOTICE_NAME.fullmatch(path.name)
                    ):
                        notices.append(
                            copy_notice(
                                path,
                                output,
                                Path("notices/npm") / notice_key / path.name,
                            )
                        )
                license_id = row.get("license") or "UNKNOWN"
                packages[key] = {
                    "name": name,
                    "version": version,
                    "declaredLicense": license_id,
                    "scope": (
                        "production" if (name, version) in production else "development"
                    ),
                    "notices": notices,
                    "reviewRequired": not notices
                    or license_id.upper() in ["UNKNOWN", "UNLICENSED"],
                }
    if not production.issubset(
        {(package["name"], package["version"]) for package in packages.values()}
    ):
        raise ValueError("운영 의존성이 전체 설치 목록에서 누락됨")
    return {
        "collection": "installed packages on this OS; optional packages may differ",
        "packages": [packages[key] for key in sorted(packages)],
        "productionCount": sum(
            package["scope"] == "production" for package in packages.values()
        ),
    }


def collect_native_licenses(root: Path, output: Path) -> dict:
    sources = read_native_sources(root)
    required = {
        "juce": (
            sources["juce"] / "LICENSE.md",
            Path("notices/native/juce-LICENSE.md"),
        ),
        "juceInventory": (
            sources["juce"] / "JUCE.spdx.json",
            Path("notices/native/JUCE.spdx.json"),
        ),
        "vst3": (
            sources["juce"]
            / "modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt",
            Path("notices/native/vst3-LICENSE.txt"),
        ),
        "httplib": (
            sources["httplib"] / "LICENSE",
            Path("notices/native/httplib-LICENSE"),
        ),
    }
    for pin in read_native_pins(root):
        if pin["name"] in ["signalsmith-linear", "signalsmith-stretch"]:
            name = pin["name"]
            required[name] = (sources[name] / "LICENSE.txt", Path("notices/native/" + name + "-LICENSE.txt"))
    missing = [name for name, (source, _) in required.items() if not source.is_file()]
    if missing:
        raise ValueError(
            "네이티브 의존성의 고지 원문을 먼저 준비해야 함: " + ", ".join(missing)
        )
    notices = {
        name: copy_notice(source, output, relative)
        for name, (source, relative) in required.items()
    }
    inventory = json.loads(required["juceInventory"][0].read_text(encoding="utf-8"))
    packages = [
        {
            "name": package["name"],
            "version": package.get("versionInfo"),
            "declaredLicense": package.get("licenseDeclared"),
        }
        for package in inventory["packages"]
    ]
    return {
        "declaredSources": read_native_pins(root),
        "notices": notices,
        "juceUpstreamPackages": packages,
        "collection": "JUCE upstream inventory includes unused modules; not a linked-binary inventory",
    }
