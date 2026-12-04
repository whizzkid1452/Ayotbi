# 어엿비 (Ayotbi)

**곡을 만들고, 실험하고, 변경 이력을 공유하는 Git 기반 데스크톱 DAW**

어엿비는 녹음·편곡·믹싱 기능을 갖춘 디지털 오디오 워크스테이션(DAW)입니다. 완성된 음원만 주고받는 대신, 곡의 편집 상태를 버전으로 관리하고 다른 작업자의 변경을 음악 단위로 비교할 수 있습니다. 한국어 자연어 편집도 동일한 편집 명령 경로를 통해 제공합니다.

**C++20 · JUCE · Tracktion Engine · Git/LFS · SQLite · TypeScript · LangChain**

![어엿비의 편곡 타임라인과 오디오 트랙](docs/assets/readme/arrangement.png)

[핵심 기능](#핵심-기능) · [기술 구조](#기술-구조) · [로컬 실행](#로컬-실행) · [검증 현황](#검증-현황)

## 왜 만들었나요?

음악을 공동 제작할 때 프로젝트 파일을 복사해서 전달하면 어떤 트랙의 볼륨이 바뀌었는지, 어느 클립이 수정됐는지 알기 어렵습니다. 여러 사람이 서로 다른 편곡을 시도하면 변경을 합치는 일도 수작업으로 처리해야 합니다.

어엿비는 소프트웨어 개발에서 쓰는 브랜치·커밋·비교·병합 흐름을 음악 제작에 적용합니다. 단순히 프로젝트 파일의 텍스트를 비교하지 않고 트랙, 클립, MIDI 노트, 플러그인, 오토메이션의 변경을 구분합니다.

## 핵심 기능

| 기능 | 할 수 있는 일 |
| --- | --- |
| 녹음·편곡 | 오디오·MIDI 녹음, 샘플 탐색, 파형 타임라인, 구간별 BPM·박자표, 클립 이동·복사와 드래그로 새 트랙 생성, 분할·트림·페이드·피크 정규화, 루프·펀치 녹음 |
| MIDI 편집 | 피아노롤, 노트 이동·길이·벨로시티 편집, 퀀타이즈, 외부 건반 스텝 입력 |
| 믹싱 | 볼륨·팬·뮤트·솔로, 버스·센드, 오토메이션, VST3 플러그인, 플러그인 지연 보상 |
| 저장·복구 | 자동 저장, 미완료 녹음 복구, 실행 취소·다시 실행, 전체 곡·선택 범위 WAV 및 스템 출력 |
| 버전 관리 | Git 커밋·브랜치, 브랜치별 작업 공간, 음악 객체 비교, 3방향 병합과 충돌 선택 |
| 협업 | 원격 동기화, 커밋 단위 변경 리뷰와 WAV A/B 비교, 사맛디로 믹스 게시 |
| AI 편집 | 트랙·클립 게인 조회, 트랙 게인·음소거·솔로와 클립 게인 변경을 미리 보고 승인 후 적용 |

### 1. Git으로 음악 작업 관리

곡의 구조를 안정적인 ID가 있는 프로젝트 문서로 표현하고 WAV 등 미디어는 Git LFS로 관리합니다.

- 커밋을 만들고 과거 버전에서 새로운 편곡을 분기할 수 있습니다.
- 서로 다른 음악 객체 또는 속성의 독립 변경은 병합 후보에 함께 반영합니다.
- 같은 속성에 서로 다른 값이 들어오면 충돌을 표시합니다. 예를 들어 한 사람이 마스터 볼륨을 -3 dB, 다른 사람이 -6 dB로 바꿨다면 사용자가 값을 선택합니다.
- 병합 후보의 프로젝트 규칙과 참조 무결성을 검사한 뒤 기록합니다. 기존 브랜치와 미커밋 작업을 보존하는 별도 작업 공간을 사용합니다.

![공통 기준과 두 브랜치의 마스터 볼륨 충돌을 비교하는 초기 병합 화면](docs/assets/readme/merge-conflict.png)

[음악 객체 비교](docs/music-diff.md) · [3방향 병합](docs/music-merge.md) · [브랜치 작업 공간](docs/project-branches.md)

### 2. 자연어로 편집하고 승인 후 적용

"선택한 보컬을 3dB 내려줘"처럼 요청하면 편집 전후의 값을 표시합니다. 적용을 누르기 전에는 프로젝트를 수정하지 않습니다. 적용한 변경은 기존 실행 취소 이력에서도 되돌릴 수 있습니다.

![한국어 요청으로 보컬 게인을 0 dB에서 -3 dB로 변경하기 전 미리 보는 AI 편집 패널](docs/assets/readme/ai-preview.png)

LangChain과 선택한 모델은 문장을 구조화된 편집 의도로 해석합니다. 현재 프로젝트의 ID·값 조회, 명령 검증, 변경 적용은 로컬 C++ 편집 세션이 담당합니다. 모델과 실행 방식은 AI 편집 보조 사용법에 정리했습니다. 미리보기 이후 revision이 바뀐 요청은 다시 검증해야 합니다.

현재 지원하는 편집 범위는 트랙 게인·음소거·솔로, 오디오 클립 게인입니다. 위 화면은 고정 모델 응답을 사용한 개발 빌드 검증 예시입니다.

[AI 편집 보조 사용법](tools/ai-edit/README.md) · [로컬 앱 제어와 편집 계약](docs/app-control.md)

### 3. 제작과 리뷰를 연결

버전별 변경 내용을 비교하고 렌더된 WAV를 A/B로 청취할 수 있습니다. 믹스 검토가 필요하면 저장된 렌더를 [사맛디(Samtdi)](https://github.com/whizzkid1452/Samtdi)에 새 음원 또는 수정본으로 게시할 수 있습니다. 웹에서 남긴 피드백은 해당 음원 버전에 연결됩니다.

[커밋 리뷰](docs/collaboration-review-ui.md) · [리뷰 렌더](docs/collaboration-review-renders.md) · [사맛디 게시 구현](https://github.com/whizzkid1452/Ayotbi/pull/165)

> 위 화면은 개발 단계에서 실제 앱으로 촬영한 데모이며, 빌드에 따라 세부 UI가 다를 수 있습니다.

## 기술 구조

편집 모델을 오디오 엔진과 분리했습니다. UI, 로컬 제어 CLI, AI 편집이 같은 명령 검증과 Undo/Redo 경로를 사용합니다.

```mermaid
flowchart TD
    UI["JUCE 데스크톱 UI"] --> S["ProjectSession"]
    AI["자연어 편집 / CLI"] --> S
    S --> M["프로젝트 모델 · 명령 검증"]
    M --> E["Tracktion 실행 엔진"]
    M --> P["스냅샷 저장 · SQLite 복구"]
    P --> G["Git · LFS"]
    G --> R["원격 협업 · 커밋 리뷰"]
    E --> W["WAV 렌더"]
    W --> T["사맛디 음원 게시"]
```

| 영역 | 기술·역할 |
| --- | --- |
| 데스크톱 | C++20, JUCE 8, Tracktion Engine 3.2: UI, 재생, 장치, 플러그인 호스팅 |
| 편집 코어 | 검증된 프로젝트 후보와 revision, 요청 중복 처리, Undo/Redo, 런타임 준비 후 상태 반영 |
| 저장 | 프로젝트 JSON, SHA-256 기반 자산, SQLite 복구 데이터 |
| 버전 관리 | Git, Git LFS, 음악 객체 기반 diff·merge |
| AI 보조 | Node.js, TypeScript, LangChain, OpenAI, Zod |
| 협업 서비스 | Go, PostgreSQL, S3 호환 저장소, Git Smart HTTP, OIDC |

### 코드 둘러보기

| 경로 | 역할 |
| --- | --- |
| [`src/desktop`](src/desktop/) | 타임라인, 피아노롤, 믹서, 소스 제어, AI 패널 |
| [`src/project`](src/project/) · [`src/session`](src/session/) | 프로젝트 모델, 편집 명령, 음악 diff·merge, 편집 세션 |
| [`src/engine`](src/engine/) · [`src/render`](src/render/) | Tracktion 연결, 오디오 실행 상태, 렌더 작업자 |
| [`src/storage`](src/storage/) · [`src/version`](src/version/) | 스냅샷·복구, Git과 브랜치 작업 공간 |
| [`src/control`](src/control/) · [`tools/ai-edit`](tools/ai-edit/) | 로컬 앱 제어와 자연어 편집 |
| [`services/collaboration`](services/collaboration/) · [`tests`](tests/) | 협업 서버 및 회귀·통합 검사 |

## 로컬 실행

Apple Silicon macOS 14 이상을 초기 개발 대상으로 합니다. CMake 3.25+, Ninja, C++20 컴파일러(Apple Clang), Git과 Git LFS가 필요합니다.

저장소 루트에서 실행합니다. 첫 configure에서 고정한 의존성을 내려받고 해시를 검증합니다.

```sh
cmake --preset macos-debug
cmake --build --preset macos-debug
open build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app
```

합성 오디오가 포함된 데모로 앱을 실행하려면 다음 명령을 사용합니다.

```sh
build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app/Contents/MacOS/Ayotbi --demo
```

macOS에서 배포된 사맛디 API를 사용하는 개발 앱은 `cmake --build --preset macos-debug --target dev-staging`으로 실행합니다.

GUI·오디오 장치 없이 프로젝트 코어만 빌드하거나 Windows에서 빌드하려면 [플랫폼별 빌드 안내](docs/building.md)를 참고하세요. 개발 빌드의 AI 도구에는 Node.js 22.13 이상이 필요합니다. macOS 설치본의 Auto (Qwen) 사용 조건과 GPT·Claude 설정은 [AI 편집 보조 사용법](tools/ai-edit/README.md)을 참고하세요.

## 검증 현황

```sh
ctest --preset macos-debug
cmake --preset headless-debug
cmake --build --preset headless-debug
ctest --preset headless-debug
npm ci --prefix tools/ai-edit
npm test --prefix tools/ai-edit
```

기존 구현 기록상 2026-11-24 통합본의 macOS Debug CTest **46/46**, 헤드리스 CTest **21/21**이 통과했습니다. AI 패널 PR에서는 macOS CTest 46개와 고정 모델 응답을 사용한 AI 테스트 34개가 통과했습니다. 실제 장치 검증과 실제 모델 품질·비용·지연 측정은 별개입니다. [구현 기록](docs/implementation-progress.md) · [AI 패널 검증](https://github.com/whizzkid1452/Ayotbi/pull/174)

현재 소스 버전은 [CMakeLists.txt](CMakeLists.txt)에 기록합니다. macOS 베타 패키징을 구현했으며 물리 오디오·MIDI 장치, Windows 실환경, 배포 서명·공증과 라이선스 확인은 남아 있습니다. 공개 배포가 완료됐다는 의미는 아닙니다. [패키징 안내](docs/release-packaging.md) · [검증 투두](docs/validation-todo.md)

## 개발 문서

| 주제 | 문서 |
| --- | --- |
| 프로젝트 데이터와 편집 | [프로젝트 형식](docs/project-format.md) · [편집 API](docs/project-editor.md) · [실행 세션](docs/project-session.md) |
| 저장과 안정성 | [프로젝트 저장](docs/project-storage.md) · [자동 저장·복구](docs/auto-recovery.md) · [플러그인 스냅샷](docs/plugin-snapshots.md) |
| 오디오 제작 | [타임라인](docs/audio-timeline.md) · [녹음](docs/audio-recording.md) · [미디 편집](docs/piano-roll.md) · [믹서](docs/mixer.md) · [라우팅](docs/routing.md) · [오토메이션](docs/automation.md) · [WAV 출력](docs/wav-export.md) · [오디오 클립 편집](docs/audio-clip-editing.md) · [기본 단축키](docs/logic-key-commands.md) |
| 협업 서버 | [계정](docs/collaboration-identity.md) · [원격 동기화](docs/desktop-remote-sync.md) · [백업·복원](docs/collaboration-operations.md) |
| 릴리스 | [빌드 안내](docs/building.md) · [패키징](docs/release-packaging.md) · [진행 기록](docs/implementation-progress.md) |

## 라이선스 및 배포

JUCE와 Tracktion Engine은 오픈소스 및 상업용 라이선스 옵션을 제공합니다. 저장소 공개 여부와 별개로 외부 배포 시에는 선택한 라이선스의 조건을 준수해야 합니다. 자세한 내용은 [빌드 안내의 라이선스 항목](docs/building.md#배포-조건)을 참고하세요.
