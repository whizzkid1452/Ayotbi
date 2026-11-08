# 공통 기준을 사용한 음악 편집 병합

같은 곡의 공통 기준, 현재 변경, 상대 변경을 `ayotbi-project merge`에 넘기면 검증한 프로젝트 후보나 충돌 목록을 받는다. 예를 들어 현재 쪽이 보컬 볼륨을 바꾸고 상대 쪽이 별도 노트의 음높이를 바꾸면 둘 다 반영한다. 같은 볼륨을 서로 다른 값으로 바꾸면 두 값을 보여주고 결정을 기다린다.

```sh
build/headless-debug/ayotbi-project merge tests/fixtures/project-tools/base.json tests/fixtures/project-tools/left.json tests/fixtures/project-tools/conflict.json
build/headless-debug/ayotbi-project merge tests/fixtures/project-tools/base.json tests/fixtures/project-tools/left.json tests/fixtures/project-tools/conflict.json tests/fixtures/project-tools/resolve-left.json
```

첫 명령은 `/tracks/a/gainDb` 충돌로 종료 코드 1을 반환한다. 두 번째 명령은 현재 쪽 값을 선택해 `-3.0`의 후보를 반환한다. 세 입력의 문서·프로젝트 ID를 검사하고, 결과도 같은 프로젝트 규칙으로 검증한다. 파일, 미디어, Git 참조, 앱 상태를 바꾸지 않는다.

## 판단 기준

| 편집 상황 | 결과 |
| --- | --- |
| 한쪽만 변경, 또는 양쪽이 같은 값으로 변경 | 그 값을 사용한다. 서로 다른 기존 객체·속성이나 별개 ID의 추가는 함께 반영한다. |
| 같은 속성의 다른 값, 같은 ID의 다른 추가, 삭제와 수정 | `same_property`, `concurrent_add`, `delete_modify`로 비교 값과 위치를 반환한다. |
| 트랙 순서·플러그인 체인 | 기준에 남은 ID와 새 항목의 앞뒤 관계로 가능한 순서를 구한다. 유일한 순서만 채택한다. 서로 다른 재배치, 삭제와 재배치, 같은 틈의 삽입 등 결정할 수 없는 경우 `order_context`로 표시한다. |
| 템포·박자 | 같은 맵에서 점 ID와 속성을 비교하고 결과를 tick 순으로 정렬한다. 시간 해상도·샘플레이트 변경과 맵 편집이 교차하거나 시간 문맥과 다른 쪽의 클립·패턴·오토메이션 변경이 겹치면 `time_context`로 함께 결정한다. 트랙 볼륨 등 독립 속성은 병합한다. |
| 라우팅 | 별도 게인 변경은 합친다. 연결 구조 변경의 이전·이후 트랙이 다른 변경의 트랙과 겹치면 `routing_context`로 그래프를 함께 결정한다. 합친 후보의 피드백 순환·출력 누락도 검사한다. |
| 클립 원본·패턴 길이·오토메이션 대상 | 원본 교체와 반대편의 범위 편집, 패턴 길이와 다른 쪽의 수정, 레인 대상과 다른 쪽의 수정을 별도의 문맥 충돌로 반환한다. |
| 플러그인 | 식별자·포맷과 동시 변경, 전체 상태 해시와 서로 다른 상태·파라미터 수정은 `opaque_plugin_state`다. 같은 플러그인의 전체 상태와 호스트 우회만 각각 바뀌면 합친다. 바이너리 내부를 해석하지 않는다. |
| 해시 자산 | 같은 해시의 메타데이터를 양쪽이 다르게 편집했다면 `asset_metadata`로 결정한다. |

모든 속성을 고른 뒤 모델을 검증한다. 예를 들어 서로 다른 ID의 템포 점이 같은 tick에 들어가거나, 서로 닿지 않는 것처럼 보인 라우트 변경이 기존 연결을 통해 순환을 만들 수 있다. 이때 문제의 경로·코드와 `integrity` 충돌을 반환한다. 충돌을 무시하거나 일부 문서만 결과로 공개하지 않는다.

## 충돌 선택과 재검증

응답의 `conflicts`에는 `path`, `reason`, `base`·`left`·`right`와 함께 `related` 및 `requiredOrder`가 있다. 값의 없음과 명시적 `null`은 `present`로 구분한다. 템포·박자 점 경로는 배열 번호 대신 저장 ID를 사용한다. 그룹 결정에는 `related`에 표시된 필드 전체가 함께 적용된다. 예를 들어 시간 문맥 선택은 충돌에 표시된 시간 설정과 관련 클립·패턴·레인 컬렉션을 같은 쪽으로 맞춘다. 그룹 외부의 독립 병합은 유지한다.

```json
{
  "resolutions": [
    { "path": "/tracks/a/gainDb", "side": "left" },
    { "path": "/trackOrder", "order": ["a", "new-right", "new-left", "b"] }
  ]
}
```

위 예제는 두 충돌이 실제로 반환된 상황의 형식이다. `side`는 `base`, `left`, `right` 중 하나다. `order`는 순서 충돌에만 사용하고, `requiredOrder`의 ID를 정확히 한 번씩 포함해야 한다. 한쪽 배열이 다른 쪽의 추가 항목을 누락하면 해당 배열을 그대로 채택하지 않는다. 같은 경로의 중복 선택이나 현재 충돌에 없는 경로는 오류다. 결정 파일은 1MiB까지 읽으며 중복 키와 알 수 없는 필드를 거절한다.

참조·전역 ID 등 여러 영역을 함께 검증했을 때 후보가 유효하지 않으면 `integrity`의 경로는 빈 문자열이다. 이 경우 `base`, `left`, `right` 중 **전체 문서 하나**를 명시적으로 선택할 수 있다. 이 선택은 독립 편집도 포함한 앞선 후보를 대체한다. 남은 충돌이 모두 해소되고 검증을 통과해야 결과 문서가 나온다. 기준 문서나 브랜치가 바뀌면 이전 선택을 재사용하기 전에 비교부터 다시 해야 한다.

```mermaid
flowchart LR
    A[공통 기준·현재·상대 저장 문서] ==>|"1. 프로젝트 JSON 세 개"| B[같은 곡과 스키마 검증]
    B ==>|"2. 검증한 Project 값"| C[객체 속성·순서·연결 문맥 병합]
    C -->|"3. 충돌 경로·세 값·관련 범위"| D[선택 요청]
    D -->|"4. 경로별 선택·직접 정한 순서"| C
    C ==>|"5. 병합 후보 Project"| E[참조·시간·라우팅 검증]
    E -->|"6. 무결성 문제와 전체 문서 선택"| D
    E ==>|"7. 검증한 후보 JSON"| F[헤드리스 응답]
```

병합은 [프로젝트 병합 코어](../src/project/ProjectMerge.cpp)와 [CLI](../src/tools/ProjectMain.cpp)에 있다. 디스크 미디어와 실행 플러그인 확인, 브랜치 참조 경합 보호, 두 부모 Git 커밋은 이 순수 모델 연산의 바깥에서 처리한다.
