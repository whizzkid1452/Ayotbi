"""사용자가 지정한 설치 VST3 한 개를 시간 제한을 두고 검증한다."""
import argparse
import json
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("plugin", help="설치·인증된 스테레오 이펙트 .vst3 경로")
parser.add_argument("--report", default="build/evidence/plugin-report.json")
parser.add_argument("--timeout", type=int, default=30)
options = parser.parse_args()
root = Path(__file__).resolve().parents[1]
report = Path(options.report).resolve()
report.parent.mkdir(parents=True, exist_ok=True)
report.unlink(missing_ok=True)
binary = root / "build/native/AyotbiBridge_artefacts/Debug/Ayotbi Bridge.app/Contents/MacOS/Ayotbi Bridge"
try:
    result = subprocess.run(
        [str(binary), "--verify-plugin", str(Path(options.plugin).resolve()), "--report", str(report)],
        timeout=options.timeout, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
except subprocess.TimeoutExpired:
    raise SystemExit("플러그인 검증 시간 초과. 실행 프로세스를 종료했습니다.")
if not report.exists():
    raise SystemExit("검증 보고서가 없습니다. 브리지가 이미 실행 중인지 확인해 주세요.")
print(json.dumps(json.loads(report.read_text()), ensure_ascii=False, indent=2))
raise SystemExit(result.returncode)
