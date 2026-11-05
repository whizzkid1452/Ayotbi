# Ayotbi 작업 인수인계 - Dot이 실행 중인 Mac

기준일: 2026년 11월 5일. 사용자가 직접 다른 Mac 서버로 이동해 작업을 이어가기 위한 전달 문서다. 네이티브 검증 이력은 11월 4일 기준이며 새 출시 순서와 웹 문서 분리를 반영했다. 전체 대화 원문은 아니며, 이 문서를 만들었다는 사실만으로 Dot이 읽었다고 표시하지 않는다.

## 1. 전달받은 뒤 할 일

전체 로드맵 → 웹 MVP → 웹 PR 계획 → 네이티브 계획 → 협업 기록 순서로 읽는다. 첫 외부 출시는 웹 오디오 피드백이다. 웹 작업은 W01부터 시작하고, 별도 네이티브 작업을 맡으면 아래 기준 코드로 검사를 재현한 뒤 P04 엔진 채택 검증과 P08 스냅샷 일관성을 이어간다. 네이티브 검증 완료를 웹 착수의 조건으로 두지 않는다.

사용자는 이 PC에서 직접 진행하기로 했다. 기존 작업 Mac에서 이 서버로 SSH 연결을 만들거나 접속 정보를 다시 받을 필요는 없다.

바로 확인할 자료:

| 자료 | 위치 |
| --- | --- |
| 비공개 저장소 | [whizzkid1452/Ayotbi](https://github.com/whizzkid1452/Ayotbi) |
| 제품 개발 계획 | [development-plan.md](https://github.com/whizzkid1452/Ayotbi/blob/feature/implementation-plan/docs/development-plan.md) |
| 웹 MVP 제품 요구사항 | [web-feedback-mvp.md](web-feedback-mvp.md) |
| 웹 PR 계획 W01-W10 | [web-feedback-pr-plan.md](web-feedback-pr-plan.md) |
| 네이티브 36개 PR 구현 계획 | [implementation-plan.md](https://github.com/whizzkid1452/Ayotbi/blob/feature/implementation-plan/docs/implementation-plan.md) |
| 대화 요약·결정 기록 | [coordination.md](https://github.com/whizzkid1452/Ayotbi/blob/feature/implementation-plan/docs/coordination.md) |
| OS별 실행 명령·로그 양식 | [other-machine-validation.md](https://github.com/whizzkid1452/Ayotbi/blob/feature/engine-validation/docs/other-machine-validation.md) |
| 엔진 채택 근거·남은 조건 | [engine-adoption.md](https://github.com/whizzkid1452/Ayotbi/blob/feature/engine-validation/docs/engine-adoption.md) |

계획 문서는 `feature/implementation-plan`, 기존 네이티브 통합 코드는 `feature/engine-validation`에 있다. 웹 W01-W10은 아직 계획이며 구현 브랜치가 생성되었다고 가정하지 않는다. 작업 전 원격·PR·현재 변경을 다시 확인한다. 다른 Mac의 절대 경로를 재사용하지 말고 이 PC에 새 작업 폴더를 만든다.

## 2. 사용자와 합의한 방향

- C++20·JUCE로 macOS Apple Silicon·Windows x64용 데스크톱 DAW를 만든다.
- 출시 순서는 웹 피드백 → 유료 리뷰 파일럿 → Git 협업 DAW → AI → 라이브 → 공개 SDK다. 서로 다른 컴퓨터에서 녹음·편집·Git·음악 diff·PR로 협업하는 시나리오는 후속 DAW 알파 목표로 유지한다.
- Tracktion Engine을 먼저 검증한다. 자체 프로젝트 모델 연결·성능·배포 조건을 확인한 뒤 채택한다. 현재 채택 검증은 끝나지 않았다.
- 곡의 저장 대상 데이터는 자체 프로젝트 모델이 소유한다. 모델은 메모리에 있고 저장 계층이 파일로 기록한다. Tracktion의 실행 상태는 모델에서 만들며 제품의 저장 원본으로 삼지 않는다.
- 웹은 Next.js App Router·TypeScript, Go API, PostgreSQL, S3 호환 저장소와 별도 미디어 작업 프로세스로 만든다. 웹 계정·권한·댓글·리뷰를 이후 DAW가 재사용한다.
- 초대 가입으로 시작하되 명시적으로 게시한 프로필·작품은 비로그인으로 열람·재생·댓글 조회할 수 있다. 회원은 공개 댓글을 작성하고 신고할 수 있다. 공개 댓글·내부 댓글·보드 권한은 분리한다.
- 새 업로드는 불변 버전을 만들고 이전 댓글·공개 선택을 자동 변경하지 않는다. 영상·결제·Git 동기화·AI·공개 가입·실시간 공동 편집은 웹 MVP 후속이다.
- 실제 구현·검증과 Draft PR 등록은 요청받았다. PR 병합, 라이선스 구매·계약 수락, 제품 배포는 승인받은 것으로 해석하지 않는다.
- 결정이 필요한 내용은 Dot이 읽을 수 있도록 기록한다. 선택지·추천안·영향·미확인 근거를 함께 남긴다.
- 작업을 마치면 대기한다. Mac을 잠자기 상태로 전환하라는 요청은 아니다.

## 3. 현재 PR과 코드 관계

아래 PR은 문서 갱신 시 확인한 시점에 모두 Draft다. 이 작업에서 main이나 GitHub PR을 병합하지 않았다. `P01`과 `W01` 같은 번호는 계획 식별자이며 GitHub PR 번호와 다르다. 네이티브 시험 결과는 기존 실행 이력으로 보존하며 이 문서 갱신에서 재실행하지 않았다.

| 계획 / PR | head 브랜치 | base 브랜치 | 구현 범위 |
| --- | --- | --- | --- |
| 계획 [#34](https://github.com/whizzkid1452/Ayotbi/pull/34) | feature/implementation-plan | main | 전체 로드맵·웹 MVP·웹 PR·네이티브 계획·협업 기록·인수인계 |
| P01 [#35](https://github.com/whizzkid1452/Ayotbi/pull/35) | feature/native-foundation | main | C++20·CMake·JUCE 앱과 고정 의존성 |
| P02 [#36](https://github.com/whizzkid1452/Ayotbi/pull/36) | feature/audio-device-probe | feature/native-foundation | 장치 선택·출력·입력 모니터링 진단 도구 |
| P05 [#37](https://github.com/whizzkid1452/Ayotbi/pull/37) | feature/project-model | feature/native-foundation | 프로젝트 모델·무결성 검사·정규화 JSON |
| P06 [#38](https://github.com/whizzkid1452/Ayotbi/pull/38) | feature/project-transactions | feature/project-model | 편집 명령·Undo/Redo·revision·요청 중복 처리 |
| P07 [#39](https://github.com/whizzkid1452/Ayotbi/pull/39) | feature/project-storage | feature/project-transactions | 내용 해시 자산·저널·저장 중단 복구 |
| P09 [#40](https://github.com/whizzkid1452/Ayotbi/pull/40) | feature/project-tools | feature/project-storage | headless validate·diff·초기 3방향 병합 CLI |
| P03 [#41](https://github.com/whizzkid1452/Ayotbi/pull/41) | feature/plugin-probe | feature/audio-device-probe | 별도 프로세스 플러그인 검사·전체 상태 복원 |
| P04 [#42](https://github.com/whizzkid1452/Ayotbi/pull/42) | feature/engine-validation | feature/engine-validation-base | 자체 모델·Undo·저장/재로드 후 WAV 렌더 실험 |

`feature/engine-validation-base`는 #40과 #41을 로컬 통합한 검토용 기반이다. #42는 그 위에 연결 실험을 추가했다. 따라서 **현재 기능을 함께 검증할 시작점은 `feature/engine-validation`**이다. 선행 PR 병합 후에는 최신 이력을 확인하고 #42의 base를 main으로 변경해야 한다.

전체 계획은 완료되지 않았다. P08과 P10-P36은 미착수이며 P04도 일부 실험만 통과했다. P09의 초기 병합 도구를 P24-P26의 전체 음악 병합 기능으로 취급하지 않는다.

## 4. 이 Mac에서 네이티브 기준을 재현하는 방법

이 절은 네이티브 검증용이다. 웹은 최신 계획 문서를 확인한 뒤 W01의 개발 환경과 검사를 별도로 구성한다.

먼저 `sw_vers`, `uname -m`, `cmake --version`, `ninja --version`, `c++ --version`으로 환경을 확인한다. 현재 macOS 데스크톱 preset은 Apple Silicon·macOS 14 이상을 대상으로 한다. Intel Mac이거나 데스크톱 실행 환경이 없으면 headless 검사부터 진행하고, 데스크톱 빌드 조건은 별도로 정한다.

저장소에 접근 가능한 계정으로, 아직 `Ayotbi-dot` 폴더가 없는 상위 디렉터리에서 아래 블록을 실행한다. 실패하면 다음 단계로 넘어가지 않는다.

```sh
(
  set -e
  git clone --branch feature/engine-validation --single-branch https://github.com/whizzkid1452/Ayotbi.git Ayotbi-dot
  cd Ayotbi-dot
  git switch --detach b33ea1be6808202105b7c8ab2ec93e4072ea56e4
  git status --short
  git rev-parse HEAD
)
```

`git status --short`는 비어 있어야 하고 commit 출력은 지정한 값과 같아야 한다. 위 블록은 별도 셸에서 실행되므로 끝난 뒤 `cd Ayotbi-dot`으로 이동한다.

이 commit은 검증 안내까지 포함한 전달 기준이다. 실제 macOS 통합 검사를 실행한 commit은 `3afb9b8f028e60eecff44c454e3e673eb3361ea8`이며, 전달 기준까지의 차이는 문서 3개뿐이다. 실행 코드 변경이 없음을 확인했다. `other-machine-validation.md`의 재현 기준 commit과 다른 이유는 이 문서 추가분 때문이다.

이후 checkout의 `docs/other-machine-validation.md`에 있는 해당 OS의 명령으로 configure·build·CTest를 실행하고 `.local/validation`에 로그를 남긴다. Apple Silicon 데스크톱 구성은 CTest 11개, headless 구성은 6개다. 원래 Mac에서 통과한 수이며 이 Mac의 통과를 보장하는 값은 아니다.

기준 검사가 끝난 뒤 수정하려면 작업용 브랜치를 새로 만든다. 예를 들어 사용하지 않은 이름이라면 다음과 같이 시작할 수 있다.

```sh
git switch -c feature/mac-server-validation
```

고정 commit 이후 원격 변경이 있다면 먼저 차이를 확인한다. 기준 재현 결과와 후속 수정 결과를 구분해 기록하고, 기존 공유 브랜치를 강제로 덮어쓰지 않는다.

## 5. 이미 확인한 결과와 한계

기존 검증 환경은 macOS 14.8.7 arm64, Apple Clang 15, CMake 4.4.3, Ninja 1.13.2다.

| 항목 | 확인한 결과 | 해석 범위 |
| --- | --- | --- |
| 통합 검사 | macOS Debug 전체 빌드·CTest 11개 통과 | 기존 Mac의 기준 코드 결과 |
| 코어 검사 | headless CTest 6개 통과, 코어 검사 6개는 ASan·UBSan에서도 통과 | JUCE 전체 11개 검사를 sanitizer로 실행한 것은 아님 |
| 모델·편집·저장·병합 | 각각 104·83·102·31개 내부 검증, 별도 CLI 검사 | CTest 개수와 내부 검증 개수는 다름 |
| CoreAudio 출력 | 48kHz·64/128/256 버퍼에서 입력 없는 빈 트랙을 각 5초 실행, 보고된 xrun 0회 | 실제 녹음·전체 지연·30분 지원 부하 시험 아님 |
| 플러그인 | 테스트 VST3·기본 AU의 새 인스턴스 상태 복원, 자식 프로세스 실패·시간 초과 처리 | 모든 상용 플러그인이나 Windows 호환성 검증 아님 |
| 모델과 렌더 | -6dB 편집 출력 비율 0.5011873, Undo 후 최대 샘플 차이 0 | 합성 WAV와 제한된 모델을 사용한 실험 |
| 플러그인 저장·재로드 | 전체 상태 복원 후 출력 비율 0.25, 오래된 파라미터 캐시가 덮어쓰지 않음 | 일반 저장 조정 계층 P08은 아직 없음 |

현재 CTest는 오디오 장치를 열지 않는다. 장치 목록 조회 이후 실제 입력·모니터링은 `docs/audio-probe.md`에 따라 명시적으로 실행한다. 현재 Audio Probe는 파일 녹음 도구가 아니며, Engine Probe의 합성 WAV 등록은 마이크 녹음 완료 시험을 대신하지 않는다.

## 6. 이어서 진행할 순서

웹 트랙:

1. **W01 기반:** 웹·Go·DB·객체 저장소의 로컬 실행과 API 계약 검사를 구성한다. 기능이 이미 구현된 것으로 가정하지 않는다.
2. **W02/W03:** 초대·프로젝트·권한과 소개·가이드·SEO를 각각 진행한다.
3. **W04-W09:** [웹 PR 계획](web-feedback-pr-plan.md)의 선행 관계에 따라 업로드·재생·내부 댓글·보드·공개 작품·공개 댓글을 구현하고 각 PR에서 검증한다.
4. **W10 베타 준비:** 전체 흐름·권한·공개 취소·복구·실제 청취와 운영 절차를 확인한다. 베타 준비와 배포·실사용 결과를 구분한다.

네이티브 트랙:

1. **환경과 기준 검사 확인:** 이 Mac의 OS·CPU·도구와 빌드 결과를 기록한다. 실패하면 첫 오류를 재현하고 원인을 수정한 작은 Draft PR부터 만든다.
2. **P04 검증 보완:** 사용 가능한 오디오 인터페이스·루프백 구성을 확인한다. 실제 녹음 완료 파일 등록, 녹음 지연 측정·보정, 기준 트랙·플러그인 부하의 30분 시험은 구현과 실측이 더 필요하다. 단순 장시간 빈 트랙 실행으로 완료 처리하지 않는다.
3. **P08 구현:** P03·P06·P07을 기반으로 플러그인 전체 상태와 프로젝트 스냅샷을 같은 세대·revision에 맞춰 수집·저장하는 흐름을 구현한다. 전체 상태와 파라미터의 복원 순서, 정지 상태 저장 조건, 오래된 비동기 결과 거절을 확인한다. 이미 있는 P04의 단일 플러그인 실험을 완성된 P08로 표시하지 않는다.
4. **채택 결정 후 제품 연결:** P04·P06·P08 조건을 확인한 뒤 P10의 제품용 모델-엔진 연결로 진행한다. 이후 작업은 36개 PR 계획의 선행 관계를 따른다. 채택 조건이 맞지 않으면 근거를 기록해 계획을 조정하고 자체 엔진 개발로 임의 전환하지 않는다.

현재 구현은 제어 스레드에서 모델을 편집하고, 파일·JSON 작업을 오디오 콜백에서 수행하지 않는 구조다. 플러그인의 전체 상태 파일을 복원 기준으로 사용한다. 저장 계층은 미디어의 내용 해시를 확인하지만 오디오 파일의 실제 디코딩과 메타데이터 검증까지 대신하지 않는다. 이런 경계는 제품 연결을 추가할 때 유지한다.

남은 결정과 환경 항목:

| 항목 | 현재 상태 | 이어서 확인할 내용 |
| --- | --- | --- |
| Mac 서버 | Dot이 실행 중인 Mac이라는 점만 사용자 확인 | macOS 버전·CPU·도구·장비와 실제 검사 결과 |
| Windows | 별도 실행 환경 미확인 | WASAPI·ASIO·VST3를 검증할 Windows 환경. Mac 결과로 대체 불가 |
| 라이선스 | 비공개 배포 방향만 확정, JUCE·Tracktion 사용권 보유 여부 미확인 | 제품 소유 주체·보유 종류·적용 버전과 고정 의존성 조건 |
| 원격 CI | 사용량·비용 문제로 수동 실행 설정, 이번 작업에서는 미실행 | 현재 사용량 정책 확인 후 실행 여부 결정 |

## 7. 결과와 결정 남기기

검사 원본 로그는 `.local/validation`에 두고, 공유할 결과 요약은 관련 PR과 `docs/coordination.md`에 남긴다. `.local`은 Git에서 제외되므로 폴더만 만들고 공유가 끝났다고 판단하지 않는다. 관련 없는 개인 정보·인증 정보·라이선스 키는 공유 자료에 포함하지 않는다.

다음 양식으로 실제 확인한 결과를 전달한다.

```text
검증한 commit / 사용한 작업 브랜치:
OS / CPU / 컴파일러 / CMake / Ninja:
실행한 preset / 추가 옵션:
configure / build / CTest 종료 코드:
등록 검사 수 / 통과 / 실패 / 미실행:
실장치 검사 조건과 측정 범위:
구현한 내용 / 관련 Draft PR:
첨부한 로그와 재현 명령:
남은 작업:
결정이 필요한 항목 / 선택지 / 추천안 / 근거와 영향:
```

실행하지 못한 항목은 실패와 구분한다. PR에는 변경 목적·검증·남은 한계를 기록하고 실제 관련 대화의 `session Id`를 마지막 줄에 남긴다. 기존 PR에 참여하면 기존 세션 ID를 유지하고 현재 대화의 실제 ID를 추가한다. 전달 문서 작성, Dot의 열람, 그 Mac에서의 검증 완료를 각각 구분해 기록한다.
