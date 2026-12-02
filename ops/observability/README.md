# 맥미니에서 어엿비 AI 편집 진단 보기

맥미니의 Alloy가 진단 파일을 읽고 Loki에 보냅니다. Grafana에서 작업별 지연과 편집 결과를 확인합니다. 세 서비스는 로그인 사용자 권한으로 실행하며 루프백으로 연결합니다.

## 시작

Apple Silicon 맥미니에서 저장소 루트를 기준으로 실행합니다. Homebrew와 Xcode Command Line Tools의 Python 3이 필요합니다.

```sh
brew install grafana loki grafana/grafana/alloy
python3 ops/observability/local.py install
python3 ops/observability/local.py status
```

최초 실행 후 Loki 준비에 시간이 걸릴 수 있습니다. 상태 조회에서 Grafana, Loki, Alloy가 모두 HTTP 200을 반환하면 [Grafana](http://127.0.0.1:3000)에 접속합니다. 초기 계정은 `admin`이고 비밀번호는 `~/Library/Application Support/Ayotbi/Observability/grafana-admin-password`에 저장됩니다. 최초 로그인 후 변경한 비밀번호는 Grafana에 유지됩니다.

앱 진단의 기본 경로는 `~/Library/Logs/Ayotbi/assistant/`입니다. Ollama 로그는 `~/.ollama/logs/ayotbi-serve.log`를 읽습니다. Ollama를 다른 경로 또는 시간대에서 실행하면 설치 명령에 `--ollama-log /절대/경로`와 `--ollama-timezone Asia/Seoul`을 넘깁니다. Ollama에서 설정된 시간대를 사용해야 서버 로그와 앱의 UTC 시각을 비교할 수 있습니다.

## 요청 한 건 찾기

Grafana Explore에서 데이터 소스로 `Ayotbi Logs`를 선택하고 다음 쿼리의 요청 ID를 바꿉니다.

```logql
{service_name="ayotbi", environment="local"} | json | trace_id="REQUEST-ID"
```

`stage="action"`의 종료 이벤트가 클릭부터 화면 반영까지 걸린 시간입니다. `model_request`가 모델 왕복 시간을, `model_validation`이 응답 검증 결과를 기록합니다. `task_id`로 조회하면 미리보기, 적용, 실행 취소를 한 작업으로 볼 수 있습니다. 시작만 있는 경우 앱 또는 워커가 결과를 기록하기 전에 종료된 요청일 수 있습니다.

Ollama 자체 로그에는 같은 요청 ID가 없습니다. `component="ollama"`에서 본 실행기 준비 시간과 HTTP 상태는 요청 시각을 대조하는 데 씁니다. 앱에서 기록한 모델 호출 시간을 요청별 처리 시간으로 사용합니다.

## 중지와 복구

```sh
python3 ops/observability/local.py status
python3 ops/observability/local.py stop
```

`stop`은 이 설정으로 등록한 로그인 에이전트를 해제합니다. 앱은 로컬 진단 파일에 계속 기록합니다. 다시 시작할 때 `install`을 실행하면 기존 Loki 데이터와 Alloy 읽기 위치를 재사용합니다. 앱 파일은 7일 또는 총 50 MB 중 먼저 도달한 한도에 맞춰 순환합니다. Loki도 7일 만료를 설정하며 `status`로 Loki와 Alloy 사용량과 디스크 여유를 확인할 수 있습니다. 이 맥에서 Loki의 쓰기 제한은 볼륨에 약 512 MiB가 남는 시점에 적용됩니다. 여유 공간이 그 아래면 Loki의 수집이 지연되며 앱은 로컬 JSONL에 계속 기록합니다.

## 대시보드와 알림

Grafana의 `Ayotbi` 폴더에 실패와 요청 상세, 응답 속도, 수집 상태 대시보드가 있습니다. 최근 실패 로그를 펼쳐 요청 상세 또는 작업 결과 링크를 누릅니다. Grafana Alerting에서 모델 시간 초과, 적용 결과 불명, 수집 점검 누락의 알림 상태를 확인합니다. 모델 시간 초과는 최근 10분 2건부터 감지합니다. 적용 결과 불명은 최근 10분 1건부터, 수집 점검 누락은 3분간 점검 이벤트가 없을 때 감지합니다.
