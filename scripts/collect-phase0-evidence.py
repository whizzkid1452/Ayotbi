"""Phase 0 환경·의존성 기록. 브리지 실행·권한 승인·오디오 검증은 수행하지 않는다."""

import argparse
from pathlib import Path
import shutil
import tempfile

from evidence.environment import collect_environment
from evidence.files import write_json
from evidence.licenses import collect_javascript_licenses, collect_native_licenses
from evidence.tests import collect_test_summary


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--scope", choices=["all", "javascript", "native"], default="all"
    )
    options = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    output = root / "build/evidence/phase0" / options.scope
    environment = collect_environment(root)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix=".collect-", dir=output.parent
    ) as temporary:
        staged = Path(temporary) / "report"
        licenses = {
            "formatVersion": 1,
            "source": environment["source"],
            "distributionApproved": False,
        }
        if options.scope in ["all", "javascript"]:
            licenses["javascript"] = collect_javascript_licenses(root, staged)
        if options.scope in ["all", "native"]:
            licenses["native"] = collect_native_licenses(root, staged)
        write_json(staged / "environment.json", environment)
        write_json(staged / "licenses.json", licenses)
        write_json(staged / "tests.json", collect_test_summary(root, options.scope))
        # 성공한 수집만 교체하여 이전 실행의 고지 파일이 새 목록에 섞이지 않게 한다.
        if output.exists():
            shutil.rmtree(output)
        staged.rename(output)
    print("환경·의존성 기록: " + output.relative_to(root).as_posix())
    print("직접 검증·배포 허가·G0 판정은 별도 조건")


if __name__ == "__main__":
    main()
