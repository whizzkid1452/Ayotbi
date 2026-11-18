# 프로젝트 모델과 JSON 스냅샷 v1

프로젝트 코어는 C++20 값 타입으로 곡의 저장 대상 데이터를 표현한다. JUCE·Tracktion·오디오 장치·파일 시스템에 의존하지 않는다. JSON 변환은 코어의 입출력 경계이며 내부 편집은 C++ 타입을 사용한다.

## 공개 API

정의는 [Project.h](../src/project/Project.h)에 있다.

| API | 결과 |
| --- | --- |
| validateProject | 경로·코드·메시지를 가진 검증 오류 목록. 빈 목록이면 모델 제약을 만족 |
| readProjectJson | Project 또는 검증 오류 목록. 구문·타입·참조 검증을 모두 통과해야 Project 반환 |
| writeProjectJson | 정규화된 UTF-8 JSON 문자열 또는 검증 오류 목록. 잘못된 상태를 조용히 저장하지 않음 |

읽기·쓰기 결과는 std::variant로 구분한다. 런타임 revision·요청 ID·Undo 기록은 영속 프로젝트 데이터에 포함하지 않는다. 편집 저장소의 동시성·트랜잭션은 P06에서 추가한다.

## 데이터와 단위

| 데이터 | 표현과 제약 |
| --- | --- |
| 프로젝트 | schemaVersion 1~6, 프로젝트 ID·이름, ticksPerQuarter, sampleRateHz, masterGainDb. v5 선택 필드 musicalKey는 기준음 0~11과 음계 이름을 기록 |
| ID | 객체마다 안정적인 문자열 ID. 프로젝트 안에서 중복 금지. 1-128자의 영문·숫자·밑줄·hyphen을 사용해 파일명으로도 다룰 수 있음 |
| 음악 시간 | Ticks와 JSON의 positionTicks·lengthTicks 등으로 표현. signed int64. 기본 분해능은 4분음표당 960 tick |
| 원본 오디오 시간 | Samples와 sourceOffsetSamples·sourceLengthSamples 등으로 표현. 원본 파일 샘플레이트 기준 signed int64 |
| 템포·박자 | tick 0에서 시작하는 시간순 목록. 위치 중복·역순 금지. v1 템포 변경은 구간별 고정값으로 해석 |
| 트랙 | audio·midi·bus. gainDb는 dB, pan은 -1부터 1, muted·solo는 bool. 선택 필드 enabled는 기본 true이며 꺼진 트랙의 출력과 센드를 차단한다. 선택 필드 colour는 0~15의 트랙 색 팔레트 번호이며, 없으면 trackOrder의 위치로 색을 정한다. 순서는 trackOrder에 명시 |
| 오디오 | SHA-256 자산 참조, 원본 범위, 시작 tick, 샘플 단위 페이드, 클립 gainDb. v6의 선택 필드 sourceBpm과 transposeSemitones로 파일 원본을 보존하며 템포 추종·전조를 제어 |
| MIDI | 패턴과 노트에 안정적인 ID. 노트 위치는 패턴 내부 tick. MIDI 클립은 패턴의 범위를 참조 |
| 플러그인 | VST3·AU 식별자, 선택적인 전체 상태 해시, 0-1 정규화 파라미터 캐시. 인스턴스는 정확히 한 트랙의 체인에 속함 |
| 라우팅 | 트랙마다 output 경로 하나. destinationTrackId가 null이면 master, 트랙을 가리키면 bus. send는 pre/post-fader를 구분. 피드백 순환 금지 |
| 오토메이션 | 트랙 gain·pan 또는 플러그인 파라미터를 참조. 포인트마다 ID와 전역 tick. 같은 대상의 lane 중복과 같은 tick의 포인트 중복 금지 |

객체를 ID 키의 map으로 저장한다. 트랙 순서·플러그인 체인·시간순 템포 및 박자는 의미 있는 순서이므로 유지한다. Ticks와 Samples는 서로 암묵 변환되지 않는다. tick과 샘플 간 템포 기반 변환은 실행 데이터 준비 계층의 후속 작업이다.

모든 숫자는 유한해야 한다. 시간 범위 검증은 덧셈 오버플로를 피하며, 샘플 수와 tick을 double을 거쳐 읽지 않는다. 오디오·MIDI 클립은 해당 종류의 트랙과 존재하는 자산·패턴을 참조해야 한다. 노트의 pitch는 0-127, note-on velocity는 1-127이다.

## 샘플 템포 추종과 전조

오디오 클립을 선택하고 **템포 추종·전조…**를 연다. 원본 BPM을 입력하면 원본 파일의 길이를 비트로 해석해 프로젝트 템포 변화에 맞춘다. BPM을 비우면 원본 재생 길이를 사용한다. 전조는 -48~48 반음을 적용하며 원본 WAV는 보존한다. 파형과 편집은 원본 샘플 좌표를 사용하고 SoundTouch로 재생과 WAV 출력에서 속도와 음정을 각각 적용한다.

## 정규화와 읽기 실패

- 객체 키는 정렬하고, UTF-8·2칸 들여쓰기·LF·마지막 개행 하나로 출력한다.
- 타입이 정해진 숫자로 읽어 같은 필드의 0과 0.0을 같은 표현으로 정규화한다. 음수 0도 양수 0으로 정규화한다.
- JSON의 중복 키, 알 수 없는 필드·enum, 분수로 쓴 정수, 정수 범위 초과, 64단계 초과 중첩을 거절한다. 지원하지 않는 데이터를 버리고 저장하는 동작을 피한다.
- 스키마 1~6을 지원한다. 조성을 추가한 편집은 v5, 오디오 샘플의 템포 추종·전조를 추가한 편집은 v6으로 올린다. 이전 스키마의 프로젝트는 그대로 읽는다. 범위를 벗어난 버전은 unsupported_schema로 반환한다.
- 플러그인 전체 상태 복원 우선순위와 자산 파일 존재·내용 해시 검증은 P07·P08 저장 계층에서 처리한다. P05의 해시 검사는 참조 형식 검사다.

JSON 라이브러리는 nlohmann/json 3.12.0의 commit `55f93686c01528224f448c19128836e7df245f72`와 아카이브 SHA-256을 고정한다. [해당 버전의 MIT 라이선스](https://github.com/nlohmann/json/blob/55f93686c01528224f448c19128836e7df245f72/LICENSE.MIT)

## 검증

```sh
cmake --preset headless-debug
cmake --build --preset headless-debug
ctest --preset headless-debug
```

project-model 검사는 모든 데이터 종류의 왕복, 반복 저장의 바이트 일치, 순서·한국어·64비트 시간 보존, 잘못된 참조·범위·JSON·라우팅 순환을 확인한다. 1,500개 버스 연결도 재귀 없이 검증한다. 이 단계는 실제 곡 파일 저장·플러그인 복원·오디오 재생을 구현한 단계가 아니다.
