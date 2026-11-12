# 플러그인 상태와 프로젝트 스냅샷 저장

P08은 프로젝트 모델과 실행 중인 플러그인의 전체 상태를 같은 활성화 세대·revision으로 묶어 저장한다. 현재 실제 호출부는 `Ayotbi Engine Probe`다. 데스크톱의 저장 버튼·변경 관찰·백그라운드 작업 관리는 P10 이후 앱 연결 범위다.

## 핵심 영역과 책임

- `Editor`: 편집 상태와 Undo·Redo를 소유하고 불변 `ProjectSnapshot`을 제공한다.
- `PluginSnapshotSource`: 엔진이 반영한 프로젝트 ID·세대·revision과 정지 상태, 플러그인 전체 상태·파라미터를 제공한다.
- `SnapshotSave`: 모델과 실행 상태가 같은 시점인지 검사하고 저장할 문서 사본을 조립한다.
- `ProjectStore`: 플러그인 바이트를 내용 해시 파일로 완성한 뒤 프로젝트 문서를 원자적으로 교체한다.

## 수집과 저장 계약

`captureProjectSnapshot(editor, source)`는 플러그인 API가 요구하는 제어 스레드에서 호출한다. 각 플러그인 호출 전후에 모델의 불변 스냅샷과 엔진의 세대·revision을 확인한다. 수집 중 편집·프로젝트 전환·엔진 재활성화가 일어나면 결과를 버린다. 플러그인 ID마다 정확히 하나의 상태가 필요하며 포맷·실제 식별자가 모델과 다르면 거절한다.

`stoppedOnly` 플러그인은 재생·녹음·정지 처리가 모두 끝난 상태에서만 수집한다. 현재 Tracktion 어댑터는 모든 플러그인에 이 보수적 정책을 적용한다. 정지 전에 상태를 가져오거나 재생을 임의로 멈추지 않는다. 호스트가 해당 플러그인의 실행 중 수집을 확인한 경우에만 별도 소스에서 `whileRunning`을 명시할 수 있다.

플러그인 하나는 최대 64MiB, 한 번의 수집 결과는 합계 256MiB로 제한한다. 파라미터는 유한한 0-1 정규화 값이며 ID가 필요하다. 0바이트 전체 상태도 유효한 결과로 취급한다. 실패한 플러그인만 기존 값으로 대체해 부분 저장하지 않는다.

`saveProjectSnapshot(captured, activeAtDispatch, store, expectedDocumentHash)`에는 작업을 보낼 때 제어 스레드에서 다시 읽은 활성 스냅샷을 전달한다. 수집 이후 다른 revision이나 세대가 됐다면 파일을 쓰기 전에 거절한다. 이후에는 불변 입력만 사용하므로 파일 I/O를 작업 스레드로 보낼 수 있다. Engine Probe도 이 저장 단계를 별도 작업 스레드에서 실행한다.

저장 도중 새 편집이 생겨도 저장 문서는 수집한 revision 전체를 나타낸다. 저장 완료 뒤에는 제어 스레드에서 `SavedProjectSnapshot::matches(editor.snapshot())`를 확인해야 한다. false인 결과로 새 프로젝트나 새 편집을 저장 완료 상태로 표시하면 안 된다. 디스크 문서 경합은 기존 `expectedDocumentHash` 검사로 거절한다.

## 상태 소유권과 복원

저장은 편집 명령을 실행하지 않는다. 수집한 상태 해시와 파라미터는 저장용 문서 사본에만 넣으며 살아 있는 모델·revision·Undo·Redo는 변경하지 않는다. 실패 전 만들어진 내용 해시 파일이 남을 수 있지만, 완성되지 않은 프로젝트 문서는 공개하지 않는다. 자산 수명 관리는 후속 정리 계층의 범위다.

복원 시 전체 상태 해시가 있으면 상태 파일을 적용하고 해당 시점에 수집한 파라미터 캐시는 읽기용으로 보존한다. 전체 상태가 없는 플러그인은 모델의 `parameters`로 초기화한다.

저장 이후 명시적으로 편집한 값은 `parameterOverrides`에 기록한다. 전체 상태를 적용한 뒤 이 값만 추가로 반영하면, 이전 문서에 남은 파라미터 캐시는 그대로 읽고 새 편집은 실행 엔진 교체 후에도 복원할 수 있다. 상태 해시가 같은 파라미터 변경은 기존 플러그인 인스턴스에 적용한다. Undo로 덮어쓴 값이 빠지면 새 실행 후보를 준비해 원래 전체 상태 또는 기본값을 복원한다. 새 전체 상태를 저장할 때는 그 상태에 반영된 값을 다시 덮어쓰지 않도록 저장용 사본에서 `parameterOverrides`를 비운다.

Engine Probe는 오래된 캐시가 남은 상태를 다시 열어 렌더하고, 새 값 적용·Undo·Redo·저장과 열기에서 각각 들리는 게인이 기준 값과 일치하는지 확인한다.

플러그인 UI·오토메이션이 만든 변경을 편집 API에 전달하는 책임은 제품용 모델·엔진 연결에 있다. 이번 어댑터가 그 변경을 독립적인 원본 모델로 보관하지 않는다. 입력을 관찰하기 전에 임의로 엔진 revision을 최신 값으로 바꾸면 이 계약이 성립하지 않는다.

## 관계와 구조도

편집 원본, 실행 상태, 저장 사본을 나눠 보여준다. 수집 시점 확인은 제어 스레드에서, 파일 기록은 불변 사본으로 수행한다. 현재 존재하지 않는 작업 큐나 UI 저장 흐름은 구조도에 추가하지 않는다.

```mermaid
flowchart LR
    CALL["Engine Probe의 저장 요청"] -->|read| MODEL["Editor: 편집 상태와 Undo 원본"]
    CALL -->|capture| CAPTURE["모델·엔진 시점 확인과 전체 상태 수집"]
    MODEL -->|snapshot| CAPTURE
    RUNTIME["Tracktion 실행 상태·플러그인"] -->|read| PORT["메시지 스레드의 플러그인 상태 어댑터"]
    PORT -->|state| CAPTURE
    CAPTURE ==>|immutable snapshot| STORE["작업 스레드의 저장 사본 조립·기록"]
    STORE ==>|atomic publish| FILES["project.json과 내용 해시 상태 파일"]
    FILES -->|load| RESTORE["새 Edit에 전체 상태 우선 복원"]
    STORE -.->|matches: 저장 완료 시점 확인| MODEL
```

중심 흐름은 같은 편집 시점의 모델과 플러그인 상태를 수집해 별도 저장 사본으로 기록하는 것이다. 근거 코드는 [SnapshotSave](../src/storage/SnapshotSave.h), [Tracktion 어댑터](../src/engine/TracktionPluginStateSource.cpp), [실제 연결부](../src/engine_probe/Main.cpp)다.

## 자동 검사와 보류한 검증

코어 검사는 저장·재로드, 바이너리 상태, Undo·Redo 보존, 오래된 수집·저장 결과, 정지 정책, 잘못된 플러그인·누락 상태·수집 실패·문서 경합을 다룬다. 렌더 연결 검사는 실제 테스트 VST3의 수집·파일 저장·새 인스턴스 복원과 WAV 결과를 확인한다.

2026년 11월 5일 이 Mac의 macOS 15.2 arm64·Apple Clang 16·CMake 4.0.3·Ninja 1.13.2에서 headless CTest 7개와 전체 macOS Debug 빌드·CTest 12개가 통과했다. 새 스냅샷 검사는 내부 확인 57개를 실행했다. 이 결과는 장치를 열지 않는 자동 검사이며 실제 녹음·청취 결과와 구분한다.

실장치·청취·30분 지원 부하·Windows와 출시 검증은 [검증 투두](validation-todo.md)에 남긴다. 이 문서의 구현 계약을 통과했다고 P04 전체 엔진 채택 검증을 완료로 표시하지 않는다.
