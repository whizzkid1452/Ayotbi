# 별도 프로세스 플러그인 진단

`Ayotbi Plugin Probe`는 VST3와 macOS Audio Unit을 후보별 자식 프로세스에서 스캔하고 최소 오프라인 호스팅을 시험한다. 오디오 입출력 장치를 열지 않는다. 사용자에게 설치된 모든 플러그인을 자동으로 로드하지 않고 명시한 후보만 실행한다.

```sh
PROBE='build/macos-debug/AyotbiPluginProbe_artefacts/Debug/Ayotbi Plugin Probe.app/Contents/MacOS/Ayotbi Plugin Probe'
"$PROBE" --list --format AudioUnit
"$PROBE" --scan --format AudioUnit --candidate 'AudioUnit:Effects/aufx,lmtr,appl'
"$PROBE" --scan --format VST3 --candidate '/absolute/path/Plugin.vst3' --timeout-ms 10000
"$PROBE" --self-test
```

`--candidate`를 여러 번 지정하면 순서대로 처리한다. 기본 제한 시간은 후보당 10초이며 100-60,000ms를 지정할 수 있다. 최대 후보 수는 256개다. 결과 JSON은 표준 출력에 쓰므로 필요하면 파일로 보관한다. `failedCandidates`와 후보별 상태·오류가 실패 목록이다. 종료 코드는 모두 통과 0, 후보 실패 1, 잘못된 인자 2다. 실패 후보를 자동으로 재시도하지 않는다.

## 작업 경계

1. 부모 프로세스가 자체 실행 파일을 worker 모드로 시작한다. 셸 문자열을 실행하지 않는다.
2. worker가 후보의 플러그인 설명을 찾고 첫 인스턴스를 만든다.
3. Bypass를 제외하고 자동화할 수 있는 첫 파라미터를 변경한다. 연속형은 현재 값에서 먼 사분위 값을 선택하고 단계형은 해당 값과 가장 가까운 유효 단계로 맞춘다. 그런 파라미터가 없으면 초기 상태를 사용한다. 48kHz·128 샘플 블록 8개를 오프라인 처리한다. 입력은 고정 0.25, MIDI는 비어 있다.
4. 전체 상태와 관찰한 파라미터를 수집한 뒤 인스턴스를 파괴한다.
5. 새 인스턴스에 전체 상태를 복원하고 같은 입력을 처리한다. 이전 파라미터 캐시를 덮어쓰지 않는다.
6. 비정상 오디오 값, 복원 후 파라미터 차이, 상태 크기·지연·출력 peak를 보고한다.

복원 파라미터 차이가 0.00001보다 크면 실패다. 시간에 따라 변하는 파라미터를 가진 플러그인에는 이 검사가 보수적으로 실패할 수 있다. 짧은 고정 입력 시험은 실제 음악·MIDI·긴 꼬리·재생 중 저장·GUI 호환성 검증을 대신하지 않는다. AUv3처럼 비동기 생성만 가능한 형식은 현재 제외한다.

worker는 결과를 별도 임시 파일에 기록하고 종료한다. 부모는 결과 크기 8MiB와 구조를 검사한다. macOS에서는 `posix_spawn`·`waitpid`로 실제 종료 코드와 신호를 구분한다. 정상 JSON을 쓴 뒤 신호로 종료된 worker도 실패다. Windows는 JUCE ChildProcess를 사용한다. 제한 시간을 넘으면 종료하고 다음 후보를 계속 검사한다.

이 프로세스 분리는 스캔 실패를 앱과 분리하는 장치다. 플러그인의 파일·네트워크 권한을 제한하는 OS 샌드박스나 재생 엔진의 실시간 플러그인 격리는 아니다. 실패 목록의 영속 캐시와 사용자 재검사 화면은 이후 앱 계층에서 연결한다.

## 확인한 결과

macOS 14.8.7 arm64 Debug에서 다음을 확인했다.

- 빌드 디렉터리의 자체 VST3 `Ayotbi Test Gain`: 상태 197바이트, 복원 후 파라미터 차이 0, 입력 0.25·gain 0.25에서 출력 peak 0.0625.
- 기본 AU `AUPeakLimiter`: 새 인스턴스의 전체 상태 복원과 파라미터 차이 0, 유효한 비무음 오프라인 출력.
- 비정상 종료, 유효한 보고서 작성 후 SIGKILL, 시간 초과, 잘못된 JSON을 거절하고 다음 worker가 정상 실행됨.
- 없는 VST3 후보를 실패 목록에 기록한 뒤 유효한 테스트 플러그인의 스캔·복원을 계속 수행함.

CTest는 빌드한 테스트 VST3를 직접 로드한다.

## 설치된 타사 VST3의 편집·전달 시험

2026년 11월 20일 macOS 15.2 arm64에서 같은 곡을 장치가 있는 세션, 없는 세션, 다시 설치 목록을 읽은 세션으로 전달했다. 정상 트랙의 게인을 바꿔 저장한 뒤 원래 플러그인의 상태·자동화·배선을 확인했다. 데스크톱에서 네이티브 편집기를 열고 보고 지연을 비교했다. 48 kHz·스테레오 96,000프레임의 기준 스템은 같은 저장본으로 두 번 출력한 뒤 복원본과도 비교했다.

| 효과 | 스캔·프로젝트 복원 | 네이티브 창·보고 지연 | 기준 스템과 복원본 |
| --- | --- | --- | --- |
| Kilohearts kHs Gain 2.4.3 | 통과 | 열림 · 0샘플 | 모든 PCM 샘플 일치 |
| Kilohearts kHs Filter 2.4.3 | 통과 | 열림 · 0샘플 | 모든 PCM 샘플 일치 |
| ValhallaFreqEcho 1.2.8 | 통과 | 열림 · 0샘플 | 편집 전 같은 저장본의 두 출력부터 샘플 차이가 있어 동일성 판정 보류 |

kHs Gain의 Bypass는 두 단계만 지원한다. 기존 검사에서 0.25를 기록하면 상태 복원 때 0으로 돌아와 후보를 거부했다. 이제 파라미터 비교에 실패할 때는 가장 차이가 큰 파라미터의 식별자·이름과 전후 값을 보고한다. 이 Mac에 설치된 FabFilter Micro 번들은 x86_64만 포함해 arm64 호스트의 스캔 대상 형식으로 인식되지 않았다.

Debug 앱에서 다음 명령으로 같은 시험을 실행할 수 있다. 실제 플러그인은 설치된 번들 경로를 전달하며, 시험용 곡과 카탈로그는 임시 디렉터리에 만든다.

```sh
APP='build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app/Contents/MacOS/Ayotbi'
"$APP" --plugin-handoff-workflow-test '/Library/Audio/Plug-Ins/VST3/Kilohearts/kHs Gain.vst3'
```

Windows VST3, AUv3, 장시간 실시간 재생과 물리 장치 검증은 [실환경 검증 목록](validation-todo.md)에서 추적한다.
