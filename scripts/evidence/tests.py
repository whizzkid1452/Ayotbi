"""검사 결과에서 경로·실패 로그를 제외한 집계만 추린다."""

import json
from pathlib import Path

from .files import write_json


def write_unittest_summary(result, path: Path) -> None:
    write_json(
        path,
        {
            "formatVersion": 1,
            "testsRun": result.testsRun,
            "success": result.wasSuccessful(),
            "failures": [case.id() for case, _ in result.failures],
            "errors": [case.id() for case, _ in result.errors],
            "skipped": [case.id() for case, _ in result.skipped],
        },
    )


def collect_test_summary(root: Path, scope: str) -> dict:
    summary = {}
    if scope in ["all", "javascript"]:
        path = root / "build/evidence/web-tests.raw.json"
        if path.is_file():
            raw = json.loads(path.read_text(encoding="utf-8"))
            files = []
            for result in raw["testResults"]:
                source = Path(result["name"]).resolve()
                if not source.is_relative_to(root.resolve()):
                    raise ValueError("테스트 결과의 소스 경로가 저장소 밖에 있음")
                files.append(
                    {
                        "file": source.relative_to(root.resolve()).as_posix(),
                        "status": result["status"],
                        "tests": len(result["assertionResults"]),
                    }
                )
            summary["javascript"] = {
                "success": raw["success"],
                "tests": raw["numTotalTests"],
                "passed": raw["numPassedTests"],
                "failed": raw["numFailedTests"],
                "pending": raw["numPendingTests"],
                "files": files,
            }
        else:
            summary["javascript"] = {"collected": False}
    python_suites = []
    if scope in ["all", "javascript"]:
        python_suites.append(("collector", "collector-tests.json"))
    if scope in ["all", "native"]:
        python_suites.append(("native", "native-tests.json"))
    for name, filename in python_suites:
        path = root / "build/evidence" / filename
        if path.is_file():
            raw = json.loads(path.read_text(encoding="utf-8"))
            summary[name] = {
                "success": raw["success"],
                "tests": raw["testsRun"],
                "failures": len(raw["failures"]),
                "errors": len(raw["errors"]),
                "skipped": len(raw["skipped"]),
            }
        else:
            summary[name] = {"collected": False}
    return summary
