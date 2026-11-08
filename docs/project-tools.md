# 헤드리스 검증·diff·병합 도구

`headless-debug` 빌드의 `ayotbi-project`는 JUCE·오디오 장치 없이 프로젝트 문서를 처리한다. 모든 입력 파일은 읽기만 하며 결과를 JSON으로 표준 출력에 쓴다.

```sh
build/headless-debug/ayotbi-project validate song/project.json
build/headless-debug/ayotbi-project diff before.json after.json
build/headless-debug/ayotbi-project music-diff before.json after.json
build/headless-debug/ayotbi-project merge base.json left.json right.json
build/headless-debug/ayotbi-project merge base.json left.json right.json resolutions.json
```

모든 응답에 `protocolVersion: 1`이 포함된다. 종료 코드는 0 성공, 1 모델 검증 실패·병합 충돌, 2 사용법·파일 접근 오류다. `diff`는 차이가 있어도 비교 자체가 성공하면 0이다. 파일당 최대 크기는 64MiB다.

## 검증과 차이

`validate`는 프로젝트 스키마와 참조·범위를 검사한다. 외부 자산 파일은 열지 않는다. 자산까지 검증하는 저장 계층과 원격 수신 검증은 별도다.

`diff`는 같은 프로젝트 ID의 두 문서를 비교한다. 객체 맵은 안정적인 ID와 속성 경로로 비교하고, 트랙·플러그인 순서 같은 배열은 의미 있는 순서를 유지한 하나의 값으로 취급한다. 경로는 JSON Pointer이며 파라미터 이름의 `/`와 `~`를 각각 `~1`, `~0`으로 표현한다.

변경 값은 `{"present": true, "value": ...}`로 반환한다. 속성이 없어진 경우 `present: false`이며, 실제 null 값은 `present: true, value: null`이다. C++ 호출자는 `project/ProjectDiff.h`의 타입 API를 사용한다.

`music-diff`는 같은 문서를 객체 종류·ID·속성 단위로 비교하고 전후 단위와 연결 정보를 추가한다. [음악 객체 비교](music-diff.md)에 결과 계약과 실제 명령 예제가 있다. `diff`의 기존 응답은 그대로 사용할 수 있다.

## 3방향 병합

공통 기준과 양쪽의 변경을 비교한다. 독립 변경은 합치고 순서·시간·연결 맥락이 달라 결정을 내려야 하는 부분은 충돌로 반환한다. [음악 병합과 선택 계약](music-merge.md)에 병합 기준, 결정 파일, 오류 결과의 의미를 기록했다. 충돌이나 무결성 오류가 남으면 `project`를 반환하지 않는다. 파일 저장과 Git 커밋은 별도로 수행한다.

공통 입력과 기대 결과는 `tests/fixtures/project-tools/`에 있다. macOS arm64에서 C++ diff·병합 테스트와 실제 CLI 종료 코드·JSON 프로토콜·공통 fixture 비교를 검증했다. Windows·Linux 실행은 아직 검증하지 않았다.
