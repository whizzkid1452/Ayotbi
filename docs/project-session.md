# 프로젝트 모델과 엔진의 원자적 연결

P10의 `ProjectSession`은 편집·Undo·Redo·프로젝트 열기를 모델과 실행 엔진에 함께 반영한다. 트랙·클립·설정의 원본은 `Editor`, 재생 그래프와 플러그인은 준비된 `ProjectRuntime`이 소유한다.

## 영역과 책임

- 세션은 명령을 편집 API에 전달하고 엔진 준비 중 재진입을 거절한다.
- 편집 API는 후보의 무결성 확인 후 `SnapshotValidator`를 호출한다. 엔진 준비 실패도 같은 요청의 실패 결과로 기록하며 revision·Undo·Redo는 유지한다.
- Tracktion 런타임은 구조가 바뀌는 불변 후보를 별도 Edit로 만들고 자산·플러그인을 준비한다. P16의 믹서 전용 변경은 기존 실행 상태에 적용할 값을 사전 준비한다. UI는 Tracktion의 트랙·클립을 직접 수정하지 않는다.
- 전체 교체는 준비된 엔진의 프로젝트 ID·세대·revision을 확인하고 기존 재생을 정지한 뒤 모델과 런타임을 교체한다. 믹서 값 변경은 정확히 같은 후보 스냅샷인지 확인하고 모델 승인 뒤 제어 스레드에서 반영하며 재생을 정지하지 않는다.

## 실패와 수명

같은 요청의 재전송·변경 없는 명령은 기존 편집 API 결과를 사용하며 엔진을 다시 만들지 않는다. 실패한 엔진 준비의 재전송도 원래 실패를 유지한다. 새 시도에는 새 requestId를 사용한다.

프로젝트 열기는 새 세대의 모델·엔진을 모두 준비한 뒤 교체한다. 자산이나 플러그인이 없으면 기존 프로젝트와 이력을 유지한다. 새 프로젝트의 Undo는 이전 프로젝트와 분리된다. 플러그인 생성이 메시지 루프를 실행하더라도 중첩 편집·열기는 `session_busy`로 거절한다.

현재 런타임은 오디오·MIDI 트랙, 상수 템포의 WAV·노트와 등록된 VST3를 연결한다. 버스·오토메이션은 각 후속 단계에서 확장하며 지원하지 않는 모델은 부분 재생으로 숨기지 않는다. 구조가 바뀌는 명령의 준비가 성공하면 기존 재생은 정지한다. 연속 믹서 조작의 실시간 반영과 Undo 그룹은 [P16 믹서 안내](mixer.md)에 연결되어 있다.

## 관계와 구조도

모델은 후보 검증과 엔진 준비가 끝나기 전까지 변경하지 않는다. 새 런타임은 모델에서 파생되며 자체 Undo를 사용자 이력으로 사용하지 않는다. 파일 저장은 P08의 불변 스냅샷 경로를 그대로 사용한다.

```mermaid
flowchart LR
    INPUT["앱·진단 도구의 명령"] -->|execute| SESSION["ProjectSession: 제어 스레드"]
    SESSION -->|command| EDITOR["Editor: 모델·요청 결과·Undo 원본"]
    EDITOR ==>|candidate snapshot| PREPARE["엔진 준비와 세대·revision 검사"]
    PREPARE -->|build| ENGINE["새 Edit·플러그인 또는 기존 믹서 값 준비"]
    PREPARE -.->|failure: 원본 보존| EDITOR
    PREPARE ==>|success| COMMIT["모델 승인·실행 상태 반영"]
    COMMIT -->|snapshot| STORE["P08 스냅샷 저장"]
```

이 흐름은 [ProjectSession](../src/session/ProjectSession.cpp), [Editor의 준비 훅](../src/project/Editor.cpp), [Tracktion 런타임](../src/engine/TracktionProjectRuntime.cpp)에 구현하며 [Engine Probe](../src/engine_probe/Main.cpp)가 실제 WAV 렌더와 저장·재열기로 연결한다.

P10 구현 당시 2026년 11월 5일 macOS 15.2 arm64에서 headless CTest 8개와 전체 Debug 빌드·CTest 13개가 통과했다. 세션의 실패·재시도·Undo·열기·재진입 검사와 실제 WAV 렌더 연결을 포함한다. 실장치 채택 검증은 보류 상태다.
