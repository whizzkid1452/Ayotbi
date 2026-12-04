# 네이티브 앱 빌드와 검증

## 준비

- CMake 3.25 이상, Ninja, Git, C++20 컴파일러.
- macOS: Apple Silicon, macOS 14 이상을 초기 빌드 대상으로 사용한다. Apple Clang과 macOS SDK가 필요하다. 배포 지원 범위 확정은 실장치 검증 이후다.
- Windows: x64 Native Tools Command Prompt for VS 2022에서 실행한다. C++ 데스크톱 개발 도구와 Windows SDK가 필요하다.
- 첫 데스크톱 configure는 공식 GitHub 저장소에서 고정된 의존성 아카이브를 내려받아 SHA-256을 검증한다. 이후 동일 빌드 디렉터리를 재사용할 수 있다.

| 의존성 | 고정 버전 | commit |
| --- | --- | --- |
| Tracktion Engine | v3.2.0 | 0a5f4e6a5f53d09c89b414a44386a12df7fa1ec6 |
| JUCE | 8.0.6, 위 Tracktion 릴리스의 하위 모듈 | 19edd538429c93d277bf95b55aaa7e3eb545f951 |
| SQLite | 3.54.1 공식 amalgamation, 정적 링크 | 아카이브 SHA-256은 `cmake/Dependencies.cmake`에서 검증 |

의존성 revision과 아카이브 해시는 `cmake/Dependencies.cmake`에서 관리한다. 개발 브랜치의 최신 코드를 자동으로 가져오지 않는다. 현재 앱 시작 검사와 별도 진단 도구에서 장치 연결·플러그인 복원·프로젝트 모델의 렌더 반영을 검증한다. 다른 컴퓨터에서 같은 코드와 검사 결과를 남기는 방법은 [다른 컴퓨터 검증 안내](other-machine-validation.md)를 따른다.

P13의 MIDI 장치 갱신 패치는 CMake가 고정 소스에 적용하고 결과 파일의 해시를 검증한다. 자세한 이유와 제거 조건은 [녹음의 엔진 패치](audio-recording.md#고정-엔진-패치)를 참고한다. P14의 [가상 MIDI 입력 위치 패치](midi-recording.md#가상-입력의-샘플-위치-패치)도 적용하며, 빌드 정보에는 두 패치의 결합 해시를 포함한다.

## macOS

저장소 루트에서 실행한다.

```sh
cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
open build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app
```

배포된 사맛디 API를 사용하려면 `macos-debug`를 구성한 뒤 저장소 루트에서 아래 타깃을 실행한다.

```sh
cmake --build --preset macos-debug --target dev-staging
```

이 타깃은 어엿비를 빌드하고 `https://samat.studio`에 연결하도록 실행한다. `도구 → 협업 계정…`에서 사맛디 계정으로 로그인한다. 렌더 게시와 프로젝트 푸시는 사맛디 운영 서버에 반영된다.

## Windows

x64 Native Tools Command Prompt에서 저장소 루트로 이동한 뒤 실행한다.

```bat
cmake --preset windows-debug
cmake --build --preset windows-debug
ctest --preset windows-debug
build\windows-debug\Ayotbi_artefacts\Debug\Ayotbi.exe
```

브랜치 작업 폴더와 스냅샷을 포함해 경로가 260자 이상인 프로젝트를 사용하려면 Windows의 [긴 경로 설정](https://learn.microsoft.com/windows/win32/fileio/maximum-file-path-limitation)을 활성화한다. Windows 빌드는 실행 파일에 긴 경로 지원 매니페스트를 포함하며, Native CI에서도 해당 Windows 설정을 활성화한다.

## 장치와 GUI 의존성 없는 도구 빌드

이 경로는 JUCE·Tracktion을 내려받거나 연결하지 않는다. 프로젝트 코어의 nlohmann/json·PicoSHA2와 복구 저장소의 SQLite를 고정 버전·해시로 가져온다. 별도의 SQLite 개발 패키지는 필요하지 않다. Linux 서버에서도 같은 코어를 검증할 수 있는 빌드 경로다.

```sh
cmake --preset headless-debug
cmake --build --preset headless-debug
ctest --preset headless-debug
build/headless-debug/ayotbi-build-info
```

Windows에서는 실행 파일에 `.exe`를 붙인다. 도구 출력의 의존성 revision은 프로젝트의 고정 설정이며, headless 빌드에 해당 라이브러리를 연결했다는 뜻은 아니다.

## 검사 범위와 원격 실행

- `build-info`: 빌드 정보 JSON·버전·고정 revision과 잘못된 인자의 실패 상태를 확인한다.
- `project-model`: 프로젝트 데이터의 왕복·정규화·무결성과 잘못된 입력의 거절을 확인한다.
- `project-editor`: 편집 명령·Undo/Redo·요청 중복 처리와 revision 검사를 확인한다.
- `project-storage`: 내용 해시 저장·문서 교체·저장 중단 후 복구를 확인한다.
- `project-recovery`: SQLite 복구 후보·미완료 기록·기존 파일과 Undo 보존·캐시 보호·잘못된 데이터와 링크 거절·SIGKILL 복구를 확인한다. 실제 연결 SQLite 버전도 검사한다.
- `recovery-workflow`: 수동·주기 자동 저장, 앱 제어기 재생성 후 복구, 후보 실패 시 세션 보존, 오토메이션 Undo, 요청 원장 전환·닫기 방지, MIDI 내보내기를 확인한다.
- `project-diff`, `project-cli`: 속성 변경·3방향 병합과 실제 명령줄 입출력을 확인한다.
- `desktop-startup`: JUCE 초기화·작업 공간 생성·종료를 검사한다. 오디오 장치나 마이크를 열지 않는다.
- `midi-edit`: 노트 생성·다중 편집·공유 패턴·퀀타이즈·범위·정수 경계·Undo를 검사한다.
- `desktop-workflow`: 비동기 가져오기·저장·열기, 오디오 클립과 피아노롤의 실제 편집 이벤트·미리보기·Undo를 검사한다.
- `mixer-workflow`: 가상 출력의 실제 샘플로 라이브 값 반영·스무딩·볼륨·팬·음소거·솔로·미터·과부하와 저장 재열기를 검사한다.
- `routing-edit`: 버스·출력·센드 명령, 순환 거절, 삭제 무결성, 경로별 솔로·음소거와 Undo를 장치 없이 검사한다.
- `routing-workflow`: 12개 실제 스테레오 WAV 렌더로 볼륨 전후 센드·출력 게인·중첩 버스·솔로·음소거·마스터 센드·삭제·Undo·재열기를 검사한다. 물리 장치를 등록하지 않는다.
- `automation-edit`: 안정적인 포인트·파라미터 ID, 범위 교체·삭제·기록 수집·Undo와 오류 경로를 검사한다.
- `automation-workflow`: 실제 볼륨·팬·VST3의 두 번째 파라미터를 8회 렌더하고, 기록 미리 듣기·취소·범위 반영·Undo·재연결·저장 복원을 확인한다. 물리 장치를 열지 않는다.
- `latency-plan`: 병렬·중첩·센드 경로의 지연 추정, 우회 유지, 정수 한계, 기존 JSON 호환성과 Undo를 검사한다.
- `pdc-workflow`: 제어 가능한 VST3와 가상 48kHz 출력으로 병렬 버스·센드 정렬, 동적 지연 변경·dry 지연 우회·동일 인스턴스 유지·저장 재열기·실제 WAV 렌더를 확인한다. 오디오·MIDI 입력 중 변경 시 자동 편집 없이 중단하고 원본 WAV·SMF를 다시 읽어 확인한다.
- `midi-workflow`: 기본 VST3 악기의 별도 검사·목록·미디 녹음·입력 시점·Undo·저장 재생·원본 백업·입력 해제 후 노트 정리를 실제 가상 입출력으로 검사한다.
- `audio-recording-workflow`: 시스템 장치 없이 가상 입출력으로 녹음·루프백 위치·중단 파일 복구·오류 정지·입력 모니터링을 검사한다.
- `engine-model-probe`: 합성 WAV로 모델 편집·Undo·플러그인 전체 상태의 저장/재로드 후 렌더를 확인한다. 장치를 열지 않으며 [엔진 채택 기록](engine-adoption.md)에 실험 범위를 기록한다.
- `plugin-probe`: 테스트 VST3의 상태 복원과 자식 프로세스 실패·시간 초과를 검사한다. macOS 전용 `audio-unit-probe`는 기본 AU의 복원을 검사한다.
- `audio-probe-startup`: Tracktion 생성·종료와 장치 미개방, 잘못된 명령의 실패 처리를 확인한다. 실제 장치 측정은 [오디오 진단 안내](audio-probe.md)를 따른다.
- 빌드·시작 검사는 청취·녹음·루프백 지연·플러그인 호환성·서명/공증 검증을 대체하지 않는다.
- 전체 네이티브 Debug 검사는 수동 `Native` 워크플로우를 유지한다. `main`에 반영되면 `Desktop release candidate`는 Linux 헤드리스 검사를 거쳐 macOS·Windows 설치 후보를 생성한다. GitHub Actions의 기존 사용량 차단 정책을 변경하지 않으며 실행하지 않은 환경은 통과로 기록하지 않는다.

## 배포 조건

JUCE와 Tracktion은 각각 별도의 라이선스 조건을 가진다. 이 저장소에 소스 의존성을 고정하거나 로컬 빌드했다고 비공개 배포 권한이 확보되는 것은 아니다. 외부 바이너리 배포 전에 고정한 revision의 라이선스와 실제 계약·사용 권한을 확인한다.

- [고정 JUCE 라이선스](https://github.com/juce-framework/JUCE/blob/19edd538429c93d277bf95b55aaa7e3eb545f951/LICENSE.md)
- [고정 Tracktion 라이선스](https://github.com/Tracktion/tracktion_engine/blob/0a5f4e6a5f53d09c89b414a44386a12df7fa1ec6/LICENSE.md)

### UI 글꼴

대구광역시 중구청의 대구북성로 Light·ExtraBold를 앱에 포함합니다. [공공누리 제1유형 출처표시 및 서체 이용 안내](../licenses/Daegu-Bukseongro.md)를 패키지에 동봉합니다. 웹폰트를 TrueType으로 복원하고 실제 윤곽선이 없는 한글 8,392자의 문자 매핑만 제거해 기본 한글 폰트가 표시하도록 했습니다. 시간 및 숫자 표시는 고정폭으로 유지합니다. 로고는 농심 [안성탕면체](https://brand.nongshim.com/ansung/fonts/index) Bold 벡터 그래픽이며 폰트 파일은 포함하지 않습니다.
