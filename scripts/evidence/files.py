"""공개 가능한 산출물의 해시와 빌드 설정만 읽는다."""

import hashlib
import json
from pathlib import Path
import re


def describe_file(path: Path) -> dict:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
            size += len(chunk)
    return {"sha256": digest.hexdigest(), "byteLength": size}


def write_json(path: Path, value: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )


def read_cmake_cache(root: Path) -> dict[str, str]:
    cache = root / "build/native/CMakeCache.txt"
    if not cache.is_file():
        return {}
    values = {}
    for line in cache.read_text(encoding="utf-8").splitlines():
        match = re.match(r"([^/#][^:]*):[^=]+=(.*)", line)
        if match:
            values[match[1]] = match[2]
    return values


def read_native_sources(root: Path) -> dict[str, Path]:
    cache = read_cmake_cache(root)
    return {
        "juce": Path(
            cache.get("JUCE_SOURCE_DIR") or root / "build/native/_deps/juce-src"
        ),
        "httplib": Path(
            cache.get("httplib_SOURCE_DIR") or root / "build/native/_deps/httplib-src"
        ),
        **{
            name: Path(cache.get(name + "_SOURCE_DIR") or root / ("build/native/_deps/" + name + "-src"))
            for name in ["signalsmith-linear", "signalsmith-stretch"]
        },
    }


def read_native_pins(root: Path) -> list[dict]:
    source = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    pattern = r"FetchContent_Declare\(([\w-]+)\s+URL\s+(https://\S+)\s+URL_HASH SHA256=([a-f0-9]{64})\)"
    return [
        {"name": name, "archiveUrl": url, "declaredArchiveSha256": digest}
        for name, url, digest in re.findall(pattern, source)
    ]
