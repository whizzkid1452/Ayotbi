# 오디오 장치 수직 검증 도구

P02의 `Ayotbi Audio Probe`는 Tracktion 엔진을 실제 장치에 연결하고 설정·처리 시간을 JSON으로 출력한다. 앱의 프로젝트 편집 화면과 분리된 개발용 도구다.

## 빌드와 장치 목록

저장소 루트에서 [빌드 안내](building.md)에 따라 앱을 빌드한다. macOS 실행 파일은 다음 경로에 있다.

```sh
"build/macos-debug/AyotbiAudioProbe_artefacts/Debug/Ayotbi Audio Probe.app/Contents/MacOS/Ayotbi Audio Probe" --list
```

Windows에서는 `build/windows-debug/AyotbiAudioProbe_artefacts/Debug/Ayotbi Audio Probe.exe`를 사용한다. 목록의 `type`, `outputs`, `inputs`에 나온 이름을 그대로 사용한다. `--list`는 장치를 열지 않는다. `--self-test`는 엔진 생성·종료만 확인하며 장치를 열지 않는다.

## 출력 장치 측정

다음의 `OUTPUT_NAME`은 목록에서 확인한 출력 장치 이름으로 교체한다.

```sh
"build/macos-debug/AyotbiAudioProbe_artefacts/Debug/Ayotbi Audio Probe.app/Contents/MacOS/Ayotbi Audio Probe" \
  --type CoreAudio --output "OUTPUT_NAME" --sample-rate 48000 --buffer-size 128 --seconds 5
```

빈 트랙 하나를 재생한다. 입력 장치를 지정하지 않으면 마이크를 열지 않는다. 장치가 요청한 샘플레이트·버퍼를 지원하지 않거나 실행 중 설정이 바뀌면 실패한다. 기간은 1-1800초이며, 64·128·256 샘플 버퍼를 각각 측정할 수 있다.

## 입력과 모니터링

입력은 `--input "INPUT_NAME"`으로 명시한다. 입력의 첫 번째 채널을 연다. 출력으로 듣는 기능은 `--monitor`를 추가해야 켜지고, 테스트 트랙의 볼륨은 -12dB로 시작한다. 모니터링 시 헤드폰을 사용해 스피커와 마이크 사이의 피드백을 피한다. macOS 마이크 권한이 필요하다. 이 단계는 파일 녹음 기능이 아니다.

## Windows ASIO

기본 Windows 빌드는 WASAPI를 사용한다. 사용 권한을 확인한 Steinberg ASIO SDK가 있으면 configure 때 `-DAYOTBI_ASIO_SDK_PATH="SDK 경로"`를 추가한다. 경로 아래 `common/iasiodrv.h`가 있어야 한다. SDK는 저장소에 포함하지 않으며 ASIO 드라이버와 실장치 검증은 별도로 수행한다.

## 결과 해석

- 정상 실행의 `status`는 `completed`이며 엔진이 처리한 블록 수가 0이면 실패한다.
- `meanProcessingSeconds`·`maxProcessingSeconds`는 Tracktion 내부 처리 블록 구간이다. 입력부터 출력까지의 전체 지연이나 콜백 외부 OS 스케줄링 지연을 의미하지 않는다.
- `blockDeadlineSeconds`는 실제 설정된 버퍼/샘플레이트로 계산한다.
- `reportedXruns`는 JUCE 장치 관리자가 보고한 횟수 차이다. 지원하지 않는 값은 null이며 실제 청취 검사나 모든 드롭아웃의 관측을 대신하지 않는다.
- 입력·출력 지연 샘플 수는 장치 보고값이다. 실제 녹음 지연 보정에는 P04의 루프백 측정이 필요하다.
- 고정한 Tracktion 태그는 v3.2.0이지만 해당 소스의 getVersion은 v3.1.0을 반환한다. 보고 문자열과 고정 commit을 함께 기록하고 재현 기준은 commit으로 삼는다.
- 잘못된 명령은 종료 코드 2, 장치·엔진 오류는 1, 정상 실행은 0이다. 오류도 JSON의 `status`, `error`로 출력한다.
- 도구는 실행마다 별도 임시 폴더를 사용하고 정상 종료 시 정리한다. 사용자의 DAW 설정이나 프로젝트 파일을 바꾸지 않는다.

빈 트랙 측정은 기본 장치 연결 검사다. 플러그인·녹음·UI·저장·업로드 부하가 포함된 30분 지원 검증으로 확대 해석하지 않는다. 상위 지연 분포·실제 루프백·Windows 실장치 검증은 후속 검증 기록에 남긴다.

## 2026년 11월 4일 로컬 측정

macOS 14.8.7 arm64, MacBook Air 내장 스피커, CoreAudio, 48kHz, Debug 빌드, 빈 오디오 트랙 1개, 입력·모니터링 끔. 각 조건을 약 5초 실행했다. 전체 루프백 지연 측정은 수행하지 않았다.

| 버퍼 | 처리 블록 수 | 평균 내부 처리 시간 | 최대 내부 처리 시간 | 보고된 xrun |
| --- | --- | --- | --- | --- |
| 64 samples | 3,794 | 0.0374ms | 0.1645ms | 0 |
| 128 samples | 1,897 | 0.0646ms | 0.1407ms | 0 |
| 256 samples | 951 | 0.0986ms | 0.2153ms | 0 |

이 결과는 출력 장치의 짧은 연결 시험이다. Windows·ASIO·입력 모니터링·30분 지속 시험은 미검증이며 출시 성능 기준을 통과한 것으로 표시하지 않는다.
