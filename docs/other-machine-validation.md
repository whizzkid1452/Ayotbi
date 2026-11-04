# 다른 컴퓨터에서 Ayotbi 검증하기

현재 Mac에서 확인한 코드를 다른 컴퓨터에서 빌드하고, 실패 원인을 비교할 수 있는 결과를 남기는 절차다. 사용자는 다른 로컬이 Dot이 실행 중인 Mac 서버라고 확인했다. 해당 서버의 macOS 버전·CPU 종류·접속 방법·오디오 장비·라이선스 보유 여부와 실제 실행 결과는 아직 확인하지 않았다. 아래 macOS 데스크톱 절차는 Apple Silicon용이므로 CPU 종류를 먼저 확인한다. 별도 Windows 환경은 아직 확인되지 않았다.

## 1. 같은 코드 준비

비공개 저장소 `whizzkid1452/Ayotbi`에 접근할 수 있는 Git 계정이 필요하다. 새 작업 폴더를 만들 상위 디렉터리에서 실행한다. `Ayotbi-validation`은 아직 존재하지 않는 이름이어야 한다.

```sh
git clone --branch feature/engine-validation --single-branch https://github.com/whizzkid1452/Ayotbi.git Ayotbi-validation
cd Ayotbi-validation
git switch --detach 3afb9b8f028e60eecff44c454e3e673eb3361ea8
git status --short
git rev-parse HEAD
```

위 commit은 macOS에서 통합 검사를 통과한 코드다. 마지막 출력이 지정한 commit과 일치하고 `git status --short`가 비어 있어야 한다. 검증 절차 문서는 이후 문서 커밋에서 추가했으므로 이 고정 checkout에는 없을 수 있다. 안내는 GitHub에서 열어 두고 명령은 checkout 루트에서 실행한다.

후속 수정이 필요한 경우 별도 브랜치에서 작업하고, 기준 commit의 결과와 수정 후 결과를 각각 기록한다. 이 절차는 PR 병합이나 원격 CI 실행을 포함하지 않는다.

## 2. OS에 맞는 검사 실행

CMake 3.25 이상, Ninja, C++20 컴파일러가 필요하다. 최초 configure는 고정된 의존성 아카이브를 내려받는다. 빌드 설정은 [빌드 안내](building.md), 정확한 옵션은 `CMakePresets.json`을 기준으로 한다.

### Windows x64

Visual Studio 2022의 C++ 데스크톱 개발 도구와 Windows SDK를 준비한다. **x64 Native Tools Command Prompt for VS 2022**를 열어 checkout 루트로 이동한다. 아래 예제는 PowerShell이 아닌 해당 명령 프롬프트 문법이다.

```bat
mkdir .local\validation
git rev-parse HEAD > .local\validation\commit.txt
ver > .local\validation\os.txt
echo %VSCMD_ARG_TGT_ARCH% >> .local\validation\os.txt
cmake --version > .local\validation\cmake-version.txt
ninja --version > .local\validation\ninja-version.txt
cmake --preset windows-debug > .local\validation\configure.log 2>&1
echo %ERRORLEVEL%
```

configure 종료 코드가 `0`인지 확인한다. 실패하면 `configure.log`를 확인하고 빌드로 넘어가지 않는다. 성공한 경우 다음 명령을 실행한다.

```bat
cmake --build --preset windows-debug > .local\validation\build.log 2>&1
echo %ERRORLEVEL%
```

빌드 종료 코드도 `0`일 때 검사를 실행한다.

```bat
ctest --preset windows-debug --output-log .local\validation\ctest.log --output-junit .local\validation\ctest.xml
echo %ERRORLEVEL%
```

현재 구성에서 Windows 검사 수는 10개다. 이 수는 CMake 등록 기준이며 Windows에서 10개가 통과했다는 기록은 아니다. 기본 빌드는 WASAPI용이다. ASIO SDK와 드라이버가 있는 경우의 별도 설정은 [오디오 진단 안내](audio-probe.md#windows-asio)를 따른다.

### macOS Apple Silicon

macOS 14 이상과 Apple Clang·macOS SDK가 필요하다. checkout 루트에서 실행한다. 이 셸 블록은 명령이 실패하면 다음 단계로 진행하지 않는다.

```sh
(
  set -e
  mkdir -p .local/validation
  git rev-parse HEAD > .local/validation/commit.txt
  sw_vers > .local/validation/os.txt
  uname -m >> .local/validation/os.txt
  c++ --version > .local/validation/compiler-version.txt
  cmake --version > .local/validation/cmake-version.txt
  ninja --version > .local/validation/ninja-version.txt
  cmake --preset macos-debug > .local/validation/configure.log 2>&1
  cmake --build --preset macos-debug > .local/validation/build.log 2>&1
  ctest --preset macos-debug --output-log .local/validation/ctest.log --output-junit .local/validation/ctest.xml
)
```

현재 macOS 검사 수는 11개다. Windows 검사에 macOS 기본 AU 복원 검사 1개가 더해진다. 기존 Mac에서는 통과했지만 다른 컴퓨터의 결과는 별도로 기록한다.

### Linux 또는 장치 없는 코어 검사

Linux 데스크톱 앱은 현재 빌드 대상이 아니다. 다음 경로는 장치·GUI 없이 프로젝트 모델·편집·저장·diff/병합 도구를 검증한다. C++20 표준 라이브러리를 포함한 컴파일러, CMake와 Ninja가 필요하다.

```sh
(
  set -e
  mkdir -p .local/validation
  git rev-parse HEAD > .local/validation/commit.txt
  uname -srm > .local/validation/os.txt
  c++ --version > .local/validation/compiler-version.txt
  cmake --version > .local/validation/cmake-version.txt
  ninja --version > .local/validation/ninja-version.txt
  cmake --preset headless-debug > .local/validation/configure.log 2>&1
  cmake --build --preset headless-debug > .local/validation/build.log 2>&1
  ctest --preset headless-debug --output-log .local/validation/ctest.log --output-junit .local/validation/ctest.xml
)
```

현재 headless 검사 수는 6개다. 이 경로는 macOS에서도 사용할 수 있다. 같은 checkout에서 여러 preset을 비교할 때는 기존 `.local/validation` 결과를 다른 이름의 폴더에 보관한 뒤 실행한다.

## 3. 장치 검사와 남은 구현 구분

위 CTest는 마이크나 출력 장치를 열지 않는다. 데스크톱 빌드가 성공하면 다음 명령으로 장치 이름을 확인할 수 있다. `--list`도 장치를 열지 않는다.

Windows 명령 프롬프트:

```bat
"build\windows-debug\AyotbiAudioProbe_artefacts\Debug\Ayotbi Audio Probe.exe" --list > .local\validation\audio-devices.json
```

macOS 셸:

```sh
"build/macos-debug/AyotbiAudioProbe_artefacts/Debug/Ayotbi Audio Probe.app/Contents/MacOS/Ayotbi Audio Probe" --list > .local/validation/audio-devices.json
```

실제 출력·입력·모니터링은 [오디오 진단 안내](audio-probe.md)의 명령에 목록에서 확인한 장치 이름을 넣어 별도로 실행한다. 실행마다 JSON 결과, 종료 코드, 장치·드라이버, 샘플레이트, 버퍼 크기, 실행 시간을 기록한다.

현재 도구로 가능한 범위와 추가로 필요한 작업은 다음과 같다.

| 항목 | 현재 가능한 검사 | 남은 작업 |
| --- | --- | --- |
| 장치 연결 | 빈 트랙 출력, 명시적으로 선택한 입력의 모니터링, 내부 처리 시간과 보고된 xrun | 실장치별 실행과 기록 |
| 플러그인 | 테스트 VST3와 macOS 기본 AU의 오프라인 복원 | 실제 사용 플러그인과 장치가 연결된 상태의 검증 |
| 프로젝트 연결 | 합성 WAV 등록, 편집·Undo·상태 복원 후 WAV 출력 | 실제 녹음 완료 파일을 모델에 등록하는 경로 구현과 검증 |
| 녹음 지연 | 장치가 보고하는 지연 조회 | 루프백 시험 구성, 측정·보정 경로 구현과 실측 |
| 지속 부하 | 빈 트랙 진단 실행은 최대 1,800초 | 기준 트랙·플러그인 부하 정의와 30분 시험 구성 |

따라서 CTest 통과와 빈 트랙의 장시간 실행만으로 P04 엔진 채택 조건을 통과했다고 표시하지 않는다. [엔진 채택 기록](engine-adoption.md)의 남은 항목을 따로 확인한다.

## 4. 결과 전달

`.local/validation`은 Git에서 제외된다. 테스트를 실행한 대화나 PR #42에 아래 기록과 필요한 로그를 전달한다. 전체 대화나 파일이 다른 대화에 자동으로 전달되는 것은 아니다. 로그를 공유할 때 사용자 경로 등 불필요한 개인 정보를 제거하고, 인증 정보나 라이선스 키는 포함하지 않는다.

```text
검증한 commit:
OS / 아키텍처:
컴파일러 / CMake / Ninja:
실행한 preset 및 추가 configure 옵션:
configure / build / CTest 종료 코드:
등록된 검사 수 / 통과 / 실패 / 미실행:
실패한 검사명과 첫 오류:
장치·드라이버 / 샘플레이트 / 버퍼 / 실행 시간(실장치 검사 시):
입력·모니터링 사용 여부:
첨부 로그: configure.log, build.log, ctest.log, ctest.xml
남은 항목과 재현 방법:
```

검사를 실행하지 못한 경우는 실패와 구분해 원인을 남긴다. 라이선스 보유 여부는 테스트 결과에서 추정하지 않는다. 실제 사용권 확인에는 제품 소유 주체, 보유 종류와 적용 버전이 필요하며 비밀 키는 필요하지 않다.

다른 대화에서 작업을 이어갈 때는 [PR #34의 협업 기록](https://github.com/whizzkid1452/Ayotbi/blob/feature/implementation-plan/docs/coordination.md)도 함께 읽는다. 구현 코드의 기준은 이 문서에서 지정한 `feature/engine-validation`의 commit이다.
