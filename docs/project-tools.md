# 헤드리스 검증·diff·초기 병합 도구

`headless-debug` 빌드의 `ayotbi-project`는 JUCE·오디오 장치 없이 프로젝트 문서를 처리한다. 모든 입력 파일은 읽기만 하며 결과를 JSON으로 표준 출력에 쓴다.

```sh
build/headless-debug/ayotbi-project validate song/project.json
build/headless-debug/ayotbi-project diff before.json after.json
build/headless-debug/ayotbi-project music-diff before.json after.json
build/headless-debug/ayotbi-project merge base.json left.json right.json
```

모든 응답에 `protocolVersion: 1`이 포함된다. 종료 코드는 0 성공, 1 모델 검증 실패·병합 충돌, 2 사용법·파일 접근 오류다. `diff`는 차이가 있어도 비교 자체가 성공하면 0이다. 파일당 최대 크기는 64MiB다.

## 검증과 차이

`validate`는 프로젝트 스키마와 참조·범위를 검사한다. 외부 자산 파일은 열지 않는다. 자산까지 검증하는 저장 계층과 원격 수신 검증은 별도다.

`diff`는 같은 프로젝트 ID의 두 문서를 비교한다. 객체 맵은 안정적인 ID와 속성 경로로 비교하고, 트랙·플러그인 순서 같은 배열은 의미 있는 순서를 유지한 하나의 값으로 취급한다. 경로는 JSON Pointer이며 파라미터 이름의 `/`와 `~`를 각각 `~1`, `~0`으로 표현한다.

변경 값은 `{"present": true, "value": ...}`로 반환한다. 속성이 없어진 경우 `present: false`이며, 실제 null 값은 `present: true, value: null`이다. C++ 호출자는 `project/ProjectDiff.h`의 타입 API를 사용한다.

`music-diff`는 같은 문서를 객체 종류·ID·속성 단위로 비교하고 전후 단위와 연결 정보를 추가한다. [음악 객체 비교](music-diff.md)에 결과 계약과 실제 명령 예제가 있다. `diff`의 기존 응답은 그대로 사용할 수 있다.

## 초기 3방향 병합 정책

- 한쪽만 바꾼 값, 양쪽이 똑같이 바꾼 값은 채택한다.
- 서로 다른 기존 트랙·속성이나 별개 ID를 가진 객체 추가는 합친다.
- 같은 속성을 다르게 변경, 같은 ID의 서로 다른 객체 추가, 삭제와 수정을 충돌로 반환한다.
- 배열의 서로 다른 동시 변경은 자동으로 순서를 결정하지 않는다.
- 양쪽 모두 바뀐 상황에서 템포·박자·시간 해상도·샘플레이트 변경이 있으면 `time_context`다.
- 양쪽 라우팅 맵이 서로 다르게 바뀌면 `routing_context`다.
- 같은 플러그인의 전체 상태·식별자·포맷 변경과 다른 변경이 겹치면 `opaque_plugin_state`다. 불투명 상태와 파라미터 캐시를 임의로 합치지 않는다.

병합 후보를 프로젝트 검증기에 다시 통과시킨다. 서로 다른 맵에 같은 ID를 추가하거나 삭제한 객체를 다른 브랜치에서 참조하는 등, 각각 유효했던 입력이 합쳐져 무효해지는 경우도 거절한다. 충돌·무결성 오류가 있으면 `project` 결과를 반환하지 않는다. 성공 응답의 `project`를 실제 파일로 반영하려면 저장 계층을 통해 자산과 현재 문서 해시까지 확인해야 한다.

P09는 저장 형식이 독립 편집을 합칠 수 있는지 검증하는 초기 도구다. 시간·라우팅 정책은 보수적으로 충돌시킨다. 전체 음악 병합 정책·사용자 충돌 해결·Git 병합 커밋은 P24-P26에서 확장한다.

공통 입력과 기대 결과는 `tests/fixtures/project-tools/`에 있다. macOS arm64에서 C++ diff·병합 테스트와 실제 CLI 종료 코드·JSON 프로토콜·공통 fixture 비교를 검증했다. Windows·Linux 실행은 아직 검증하지 않았다.
