# VST3 스캔과 실행 프로세스 분리

플러그인 바이너리는 `Ayotbi Plugin Worker`에서만 로드한다. 브리지 오디오 엔진은 외부 플러그인 대신 파라미터 스냅샷과 고정 크기 오디오 큐를 가진 proxy를 사용한다. 스캔에서 문제가 생긴 플러그인이 브리지를 종료시키거나, 실행 중 멈춘 플러그인이 오디오 콜백을 무기한 붙잡지 않도록 분리한다.

## 실행 파일과 책임

한 worker 실행 파일을 `scan`과 `host` 모드로 사용한다. 스캐너는 요청한 VST3 하나의 설명을 반환한 뒤 종료하고, 각 실제 인스턴스는 자기 호스트 프로세스를 가진다. 기존 제한인 마스터와 트랙 합계 최대 4개는 그대로 적용한다. WAV 출력은 별도 인스턴스를 사용하므로 라이브 최대 4개와 출력용 최대 4개의 worker가 동시에 있을 수 있다.

`cmake --build build/native --target AyotbiBridge`는 `AyotbiPluginWorker`를 먼저 빌드하고 다음 위치에 복사한다.

```text
Ayotbi Bridge.app/Contents/Helpers/Ayotbi Plugin Worker
```

브리지와 WAV 검사 실행 파일은 `JUCE_PLUGINHOST_VST3=0`으로 빌드한다. 실제 VST3 호스팅 기능은 worker에만 포함한다. worker가 없으면 플러그인 열기에 실패한다. 같은 프로세스로 다시 로드하는 경로는 없다. `AYOTBI_PLUGIN_WORKER_PATH`는 독립 개발 검사에서 helper 경로를 지정할 때만 사용하는 서버 환경 설정이다. 웹에서 실행 파일이나 worker 모드를 고를 수 없다.

제조사 창, 실제 노출 파라미터, 제품 설명, opaque 상태와 VST3 처리기는 worker 소유다. 마스터, 트랙 랙, WAV 출력은 공통 생성 함수를 사용한다. 브리지에는 포인터나 플러그인 내부 객체를 전달하지 않는다. JUCE 9.0.4의 실제 소스와 [AudioPluginInstance 문서](https://docs.juce.com/master/classjuce_1_1AudioPluginInstance.html), [파라미터 문서](https://docs.juce.com/master/classjuce_1_1AudioProcessorParameter.html)를 기준으로 호스팅 경계를 연결했다.

## 오디오 전달과 지연

오디오 전달은 익명화한 0600 임시 메모리 파일의 공유 매핑으로 한다. 파일 이름은 생성 직후 지우며 부모와 자식이 상속한 descriptor로만 접근한다. 매핑에는 8개 슬롯, 슬롯당 최대 4,096프레임의 스테레오 float 버퍼와 lock-free 원자 상태를 둔다. 유효하지 않은 프레임 수, NaN/Infinity와 비정상 상태는 오류로 처리한다.

실시간 콜백은 이미 할당한 버퍼와 FIFO에 복사하고 즉시 반환한다. 소켓 RPC, 잠금 대기, sleep, 메모리 할당은 하지 않는다. 고정 2블록 지연을 proxy의 보고 지연에 포함해 기존 트랙 지연 보상이 비처리 트랙에도 같은 지연을 적용한다. 48 kHz·256프레임이면 인스턴스마다 전달 지연은 512프레임, 약 10.7ms다. 마스터를 추가하면 그 지연도 누적된다.

해당 시점에 출력이 준비되지 않았으면 대기하거나 같은 프로세스로 우회하지 않는다. host 오류를 표시하고 재생을 멈춘다. 이 선택은 과부하 환경에서 재생 중단으로 나타날 수 있으므로 실제 장치·버퍼·최대 플러그인 조합의 성능 검사를 별도로 수행해야 한다.

WAV 출력은 오디오 콜백 밖에서 동작하며 같은 worker의 완료를 블록당 최대 2초 기다린다. 실패한 출력은 기존 WAV를 바꾸기 전에 중단한다. 샘플, 라이브 transport, worker의 지연선과 상태는 출력용 인스턴스와 공유하지 않는다.

## 제어와 장애 처리

파라미터 값은 제한된 원자 메일박스로 전달한다. 파라미터 이름·인덱스·제품 버전은 실제 worker의 메타데이터를 사용하고 AI의 동일 대상 검사를 유지한다. 저장 형식에서 사용하는 stable parameter ID도 child의 `HostedAudioProcessorParameter::getParameterID()`를 그대로 전달한다. ID를 노출하지 않는 제품은 빈 ID로 반환하며 인덱스로 ID를 추측하지 않는다. 복원 뒤 ID·이름·순서가 달라지면 메타데이터 오류로 거절한다. 제조사 창 열기/닫기와 opaque 상태는 오디오 콜백 밖의 전용 소켓으로 전달한다.

- 제어 응답 기본 3초, 스캔·로드 10초, 오프라인 오디오 블록 2초
- 제어 프레임은 magic/version/길이를 검사하고 최대 16 MiB, JSON 중첩 64단계로 제한
- 플러그인 opaque 상태는 canonical JUCE 인코딩과 디코딩 후 4 MiB 한도를 검사
- 충돌·응답 없음·프로토콜 오류는 유한 시간 안에 child를 종료. 부모 종료로 소켓이 끊기면 child도 종료
- 공유 매핑은 child 종료 뒤에도 proxy가 사라질 때까지 유지해 콜백의 dangling pointer를 방지

마지막 정상 opaque 상태는 장애 뒤 원본을 보존하는 용도로만 남긴다. 복구됐다고 표시하거나 새 정상 상태로 저장하지 않는다. `pluginHostError`와 오류 코드가 있는 동안 재생을 멈추고 저장을 차단한다. 명시적으로 플러그인을 제거·재선택하거나 이전 체크포인트를 다시 여는 방식으로 복구한다. Undo, 잠금, AI 계획과 후보 선택은 기존 엔진 경계를 사용한다.

스캔·로드·실행 실패 기록은 프로젝트의 비공개 `host-events/failures.json`에 마지막 128개만 보관한다. 플러그인 이름, 오류 코드, 시각만 기록하며 오디오·파라미터 값·opaque 상태·인증정보는 넣지 않는다. 이 진단 파일은 프로젝트 ZIP에 포함하는 문서·원본 목록에 들어가지 않는다.

## 프로세스 분리와 보안 샌드박스

이 변경은 장애 영향 분리다. worker는 현재 사용자 권한으로 실행하며 플러그인의 파일·네트워크 접근을 OS 정책으로 차단하지 않는다. 라이선스 관리자와 제조사 UI도 같은 사용자 환경을 사용한다. 파일·네트워크 권한을 제한하는 macOS App Sandbox, 서명·공증, 권한별 sandbox profile을 구현했다고 설명하지 않는다.

외부 바이너리는 공유 매핑 내용을 오염시킬 수 있다. 부모는 슬롯 상태·크기·유한 오디오를 검사하지만 임의 플러그인이 같은 사용자 자원에 접근하는 위험까지 없애지는 않는다. 브리지의 페어링 토큰과 프로젝트 문서는 worker 제어 요청에 보내지 않는다.

## 검증

`plugin-host-supervisor`는 준비된 worker의 crash/hang/불량 프레임, 제어 deadline과 매핑 보존을 검사한다. `plugin-host-audio`는 테스트 전용 gain 처리기, 오디오 crash/hang/불량 프레임, 콜백의 유한 반환과 마지막 opaque 상태 보존을 검사한다. 테스트 처리기는 production 생성 함수의 대체 경로로 제공하지 않는다.

실제 설치 검사는 `AyotbiHostedPluginTests`에 VST3 경로를 지정하고 제조사 창을 검사할 때 `AYOTBI_HOST_TEST_EDITOR=1`을 설정해 별도 PID 처리, 파라미터·상태, 제조사 창, worker 강제 정지 시 deadline을 확인한다. ValhallaSupermassive와 UADx LA-2A Tube Compressor에서 오디오 변화와 제조사 창·강제 정지를 확인했다. Silver 제품은 별도 테스트용 같은 프로세스 참조에서도 원음이어서 이 환경에서의 실제 효과 지원을 확인했다고 계산하지 않는다. 실제 Valhalla 4개를 분리한 랙 검사에서 다섯 번째 제한, 파라미터 독립성, bypass, 제거, opaque 복원을 확인했다. Valhalla WAV 소비자는 별도 worker 상태를 복사해 48 kHz·24-bit·stereo 파일을 만들었고 원본 인스턴스의 파라미터를 유지했다.

`scripts/test-plugin-isolation.py`는 `AYOTBI_HOST_TEST_PLUGIN`으로 지정한 실제 설치 제품만 사용한다. 이번 검증은 `/Library/Audio/Plug-Ins/VST3/uaudio_teletronix_la-2a_tc.vst3`의 UADx LA-2A Tube Compressor로 다음 두 조건을 통과했다.

- 실행 child에 SIGKILL: 브리지·HTTP 응답 유지, project.json 바이트와 원본 blob SHA-256 불변, 새 편집·저장 차단, 명시적 제거 뒤 Undo로 새로운 worker 생성 및 상태 복원
- 실행 child에 SIGSTOP 뒤 상태를 캡처하는 편집 요청: 약 3초 제어 deadline 안에 실패, 리비전·gain 불변, project.json 바이트와 원본 blob SHA-256 불변

UADx LA-2A Tube Compressor의 실시간 proxy도 256프레임 100블록을 6ms 간격으로 처리해 오디오 변화 100블록과 콜백 최대 26µs를 관찰했다. 이는 테스트 시점의 한 실행 결과이며 장치별 성능 보장이 아니다.

이 검사는 테스트가 생성한 비공개 프로젝트에서 수행하며 실제 사용자 파일을 손상시키지 않는다. 설치 제품을 지정하지 않으면 성공으로 계산하지 않고 건너뛴다. 프로토콜 3·명령 복구·잠금 이력·후보 비교·5단계 화면을 합친 최신 브랜치에서 Bridge 49개, 실제 설치 제품을 포함한 AI 7개, CTest 11개와 웹 199개·증거 검사 14개를 통과했다. 이전 비동기 202 응답 fixture 불일치도 통합 브랜치에서 해소됐다. 최대 플러그인·실제 출력 장치에서 장시간 무중단 재생을 검증한 결과는 아니다.

## 복구와 고정의 통합 경계

프로토콜 3의 현재 projectId와 공통 명령 기록 검사를 먼저 수행한다. 따라서 worker가 죽어도 과거의 완료 명령은 같은 결과로 조회·재전송할 수 있고, 다른 프로젝트의 명령은 거절한다. 후보 선택이 넘기는 원래 명령 본문도 유지한다.

저장은 정상 opaque 상태를 한 번 캡처해 disk 문서와 마지막 정상 체크포인트에 함께 사용한다. 캡처 직후와 임시 파일의 원자 교체 직전에 host 실패를 다시 검사한다. 실제 디스크 저장 실패는 기존 읽기 전용 복구 정책을 유지한다. host 실패 중 정지는 파일이나 리비전을 바꾸지 않으며, 준비된 AI 계획도 중단된 host 위에 적용하지 않는다.

고정된 플러그인을 제거하거나 새로 선택하는 우회는 허용하지 않는다. 이 경우 브리지 재시작으로 같은 projectId·리비전·고정·정상 opaque 상태를 다시 불러오는 경로를 안내한다. 고정되지 않은 플러그인은 명시적 제거와 Undo로 새 worker를 만들 수 있다. 프로젝트의 고정 상태를 Undo로 해제하지 않는 기존 정책도 유지한다.

추가 교차 검사는 worker 사망 뒤 고정·projectId·기존 완료 명령의 재시작 복원, AI·후보 생성 거절, 저장 실패로 읽기 전용이 된 뒤 worker도 죽는 경우의 정지·편집 차단을 확인한다. stable parameter ID 전달은 UADx LA-2A Tube Compressor의 실제 ID(첫 파라미터 48)를 독립 테스트의 실제 SDK 참조와 모든 파라미터에서 대조했다. 이 참조는 명시적 테스트 옵션이며 production의 대체 호스팅 경로가 아니다.
