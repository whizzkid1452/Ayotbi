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
3. 첫 파라미터를 0.25로 설정하고 48kHz·128 샘플 블록 8개를 오프라인 처리한다. 입력은 고정 0.25, MIDI는 비어 있다.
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

테스트 VST3는 시스템 플러그인 폴더에 설치하지 않는다. CTest가 빌드 산출물 경로로 직접 로드한다. Windows VST3 실행, 제3자 상용 플러그인, AUv3와 실시간 장치 처리·플러그인 UI는 미검증이다.
