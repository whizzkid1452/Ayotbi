# 브랜치별 작업 공간과 안전한 전환

**버전·이력 → 브랜치·작업 공간**에서 브랜치를 만들고 연다. 새 브랜치는 현재 Git 커밋에서 시작한다. 저장하지 않은 편집까지 새 분기에 넣으려면 먼저 프로젝트를 저장하고 버전으로 기록한다. 브랜치 이름은 직접 입력하며 한글·슬래시를 사용할 수 있다.

다른 브랜치를 열면 정지한 현재 모델과 플러그인 전체 상태를 현재 공간의 `project.json`에 저장한다. Git 커밋은 만들지 않는다. 대상의 문서·미디어를 읽고 별도의 엔진 실행 후보를 준비한 뒤에만 활성 위치와 화면을 바꾼다. 실패하면 현재 모델·세대·Undo를 유지한다. 보존을 위한 파일 저장 자체는 이미 완료됐을 수 있다.

## 저장 구조와 책임

곡의 기본 폴더에는 공유 Git 객체와 LFS 캐시가 있다. 각 분기는 Git의 연결 작업 트리로 자신의 문서·자산·색인·복구 DB를 갖는다. 대상 공간이 이미 있으면 그 공간에 저장한 미커밋 초안을 읽으며 HEAD의 파일로 초기화하지 않는다. 다른 도구의 작업 공간이나 출처가 불분명한 폴더는 자동으로 수정하지 않는다.

```text
song/
  .git/                       # 공통 커밋·참조·LFS 객체, 기본 공간 색인
  project.json                # 기본 브랜치의 저장한 초안
  assets/  plugin-states/
  .local/
    active-workspace.json     # 마지막으로 검증·활성화한 위치
    workspaces/
      branch-<이름의 SHA-256>/
        .git                  # 공통 Git의 작업 트리 관리 경로
        project.json          # 해당 분기의 저장한 초안
        assets/  plugin-states/
        .local/               # 해당 공간의 복구·녹음·소유 정보
```

각 `ProjectSession`의 실행 후보 생성기는 자신이 여는 `ProjectStore`에 고정된다. 분기 전환 후 편집·저장이 이전 공간의 자산을 잘못 읽지 않도록 한다. Git 참조는 커밋 이력, 공간의 `project.json`은 그 분기의 저장한 작업, 메모리 세션은 현재 편집·Undo의 기준이다. 기본 폴더를 다시 열면 검증한 활성 위치를 재개한다. 연결 공간 경로를 명시해서 열면 그 공간을 연다.

```mermaid
sequenceDiagram
    participant UI as 브랜치 화면
    participant C as 데스크톱 컨트롤러
    participant S as 현재 공간 저장소
    participant G as Git·LFS 입출력 작업
    participant E as 별도 실행 후보
    UI->>C: 브랜치 이름·조회한 커밋으로 열기
    C->>C: 재생·입력·기록 중단 조건 확인, 편집 잠금
    C->>S: 현재 편집·플러그인 전체 상태 저장
    Note over S: 현재 Git 참조는 유지
    C->>G: 대상 공간 준비·문서·미디어 검증
    G-->>C: 불변 문서·해시·대상 커밋
    C->>E: 대상 저장소를 사용하는 새 세션 준비
    alt 준비 실패
        E-->>C: 오류
        C-->>UI: 기존 편집·Undo·활성 위치 유지
    else 준비 성공
        C->>G: 문서·모델·미디어·참조 재검사
        G->>G: 활성 위치 원자적 저장
        G-->>C: 활성화 완료
        C->>C: 세션·저장소 교체, 새 Undo 세대
        C-->>UI: 대상 작업 공간·이력 표시
    end
```

성공한 전환은 프로젝트 열기와 같아서 Undo를 새로 시작한다. 이전 브랜치의 Undo 명령 원장을 재개한다는 의미는 아니다. 이전 공간의 저장한 편집·복구 자료는 보존한다. 공간에 사용자의 초안이 있으므로 자동 정리하지 않으며, 전환할 때 바이너리 사본이 필요한 디스크 여유를 검사한다.

## 검증과 실패 경계

- 새 공간은 `git worktree add --no-checkout`로 등록하고, 선언된 파일 목록·Git 규칙·LFS 포인터의 해시·크기를 검사해 내용을 가져온다. 음원과 전체 플러그인 상태만 사용한다.
- 공간 이름은 브랜치 이름의 해시다. 공통 저장소·프로젝트 ID·작업 트리 역방향 연결·현재 브랜치·소유 정보가 모두 맞아야 한다. 외부 폴더 경로를 활성 위치에 넣지 않는다.
- 준비 단계는 등록·자료 준비·완료를 기록한다. 같은 커밋의 소유한 미완료 공간은 이어서 준비할 수 있다. 준비 기준이 달라졌거나 파일·색인이 외부에서 바뀌면 보존하고 오류를 반환한다.
- 활성화 직전에 대상 파일의 실제 SHA-256, 읽어낸 모델, 미디어 내용, Git 참조를 다시 확인한다. 오래된 후보와 변경된 커밋은 거절한다. 앱의 저장·커밋과는 대상 쓰기 잠금을 공유한다.
- 네이티브 엔진 생성·전체 상태 수집이 메시지 루프를 재진입하더라도 진행 중인 세션을 다른 열기 완료가 교체하지 못하게 한다. 비동기 파일 읽기·저장 중 편집이 가능한 기존 동작은 유지한다.
- 큰 노트 맵은 중복 키·깊이 검사를 SAX로 먼저 수행한 뒤 DOM으로 읽는다. 중첩 객체마다 부모 전체를 순회하던 콜백 경로를 제거했다. 4MiB를 넘는 45,000개 노트 문서도 실제 Git 커밋과 공간 준비 검사에 포함한다. 프로젝트 JSON 한도는 64MiB다.

강제 종료가 Git의 `index.lock`을 남기면 자동 삭제하지 않는다. 후보를 보존하고 다른 Git 프로세스가 없다는 조건에서 표준 복구 절차를 적용한다. 연결 공간을 포함한 곡 폴더를 이동하면 Git의 작업 트리 연결 복구가 필요할 수 있다. Windows·Linux, 전원 차단·실디스크 부족·폴더 이동은 [후속 검증](validation-todo.md)에 남긴다.

## 화면 없는 명령

```sh
ayotbi-version branches /absolute/song
ayotbi-version branch-create /absolute/song variation-b main <조회한-커밋>
ayotbi-version workspace-prepare /absolute/song variation-b <조회한-커밋>
ayotbi-version active-workspace /absolute/song
```

`workspace-prepare`는 파일 후보만 만들며 `requiresRuntimeValidation: true`를 반환한다. 헤드리스 도구가 엔진 준비를 완료한 것처럼 활성화하지 않는다. `status`의 `savedSourceHash`와 `committedSourceHash`로 저장한 미커밋 작업을 구분한다.

구현은 [작업 공간 준비](../src/version/BranchWorkspace.cpp), [Git 연결 검증](../src/version/GitLayout.cpp), [앱 전환](../src/desktop/BranchController.cpp)에 있다. 연결 작업 트리의 공통 객체와 개별 HEAD·색인 구조는 [Git 공식 문서](https://git-scm.com/docs/git-worktree)를 따른다.
