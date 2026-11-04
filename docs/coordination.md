# Ayotbi 대화 요약과 결정 기록

기준일: 2026년 11월 4일. 이 문서는 사용자와 진행한 제품·구현 대화의 요약이다. 전체 대화 원문이나 내부 지침을 복제한 자료는 아니다.

## 읽기 순서

1. [제품 개발 계획](development-plan.md)
2. [36개 PR 구현 계획](implementation-plan.md)
3. 이 문서의 합의 사항·진행 상황·결정 대기 항목

## 사용자와 합의한 사항

- 기존 개발 계획을 참고해 구현 계획과 PR 계획을 만든다.
- 첫 출시인 0-4단계를 구체화한다. AI 실행과 확장은 후속 범위다.
- 협업 화면은 JUCE 데스크톱을 우선한다. 웹 리뷰는 후속 범위다.
- Tracktion Engine을 먼저 검증한다. 자체 프로젝트 모델 연결·성능·배포 조건이 맞으면 채택한다.
- 비공개 제품 배포를 전제로 한다.
- 첫 외부 서비스는 초대형 단일 서비스로 운영한다. 공개 가입·결제·팀별 설치는 후속 범위다.
- 계획을 Markdown 파일로 저장하고 실제 구현·검증·PR 등록을 진행하도록 요청받았다.
- 작업을 계속 진행하고, 끝나면 대기한다. Mac을 수동으로 잠자기에 넣으라는 요청은 아니다.
- 결정할 일이 생기면 Dot에 알리고, Dot도 대화 내용을 읽을 수 있도록 공유 자료를 유지한다.

## 용어 설명에서 확인한 기준

"프로젝트 코어가 영속 상태를 소유한다"는 것은 곡의 저장 대상 데이터를 프로젝트 모델에서 관리한다는 뜻이다. 화면에서 편집 API를 호출하면 모델이 바뀌고, 엔진이 그 값을 반영하며, 저장 계층이 모델의 값을 파일로 기록한다. C++20은 사용하는 언어 표준 버전이다.

## 작업 연결

- 저장소: https://github.com/whizzkid1452/Ayotbi (비공개)
- 계획 브랜치: feature/implementation-plan
- [계획과 협업 기록 PR #34](https://github.com/whizzkid1452/Ayotbi/pull/34): Draft 등록 완료. 36개 PR 식별자, 상대 링크, UTF-8, diff 검사를 통과했다.
- [P01 빌드 기반 PR #35](https://github.com/whizzkid1452/Ayotbi/pull/35): Draft 등록 완료. macOS 앱 빌드·CTest 2개, headless 빌드·CTest 1개, 실제 창 실행 확인. Windows·Linux·원격 CI는 미검증이다.
- [P02 장치 진단 PR #36](https://github.com/whizzkid1452/Ayotbi/pull/36): Draft 등록 완료. Tracktion v3.2.0과 JUCE 8.0.6 revision 고정. CoreAudio 48kHz·64/128/256 버퍼에서 입력 없는 5초 처리 검증, xrun 0회. 입력 모니터링·루프백·30분 부하·Windows는 미검증이다.
- [P05 프로젝트 모델 PR #37](https://github.com/whizzkid1452/Ayotbi/pull/37): Draft 등록 완료. 프로젝트 검증 104개와 headless CTest 2개 통과. ASan·UBSan에서도 통과했다.
- [P06 편집 트랜잭션 PR #38](https://github.com/whizzkid1452/Ayotbi/pull/38): Draft 등록 완료. 편집 검증 83개, 기존 모델 검증 104개와 CTest 3개 통과. ASan·UBSan에서도 통과했다. 메모리 요청 원장·Undo 보관량과 제어 스레드 계약을 문서화했다.
- [P07 저장·복구 PR #39](https://github.com/whizzkid1452/Ayotbi/pull/39): Draft 등록 완료. 저장 검증 102개, 실제 자식 프로세스 종료 및 OS 쓰기 실패 후 복구 확인. CTest 4개와 ASan·UBSan 통과. 전원 차단·실제 ENOSPC·Windows/Linux는 미검증이다.
- [P09 헤드리스 도구 PR #40](https://github.com/whizzkid1452/Ayotbi/pull/40): Draft 등록 완료. diff·초기 병합 검증 31개, 실제 CLI·공통 fixture 검증, CTest 6개와 ASan·UBSan 통과. 전체 음악 병합 정책은 P24-P26 범위다.
- [P03 플러그인 진단 PR #41](https://github.com/whizzkid1452/Ayotbi/pull/41): Draft 등록 완료. macOS CTest 5개 통과. 테스트 VST3·기본 AU의 새 인스턴스 상태 복원, 비정상 종료·SIGKILL·시간 초과·잘못된 보고서·실패 후 계속 실행을 확인했다.
- [P04 연결 실험 PR #42](https://github.com/whizzkid1452/Ayotbi/pull/42): Draft 등록 완료. 작업 경로: ../Ayotbi-worktrees/engine-validation, 브랜치: feature/engine-validation. 모델 -6dB 편집 비율 0.5011873, Undo 최대 샘플 차이 0, VST3 전체 상태 저장/재로드 출력 비율 0.25를 확인했다. macOS 통합 빌드·CTest 11개와 headless CTest 6개 통과. 실제 마이크 녹음은 미검증이다.
- #42의 base인 feature/engine-validation-base는 #40과 #41을 로컬 통합한 검토 기반 브랜치다. main 또는 GitHub PR을 병합하지 않았다. 선행 PR을 병합한 뒤 #42를 main으로 retarget해야 한다.
- 전체 36개 구현 계획은 아직 완료되지 않았다. P08 및 P10-P36은 남아 있고, P04 엔진 채택은 실제 녹음·루프백·Windows·30분 부하·배포 사용권의 근거가 더 필요하다. 사용자는 다른 로컬이 Dot이 실행 중인 Mac 서버라고 확인했다. macOS 버전·CPU 종류·접속 방법·장비 구성·보유 라이선스는 아직 확인되지 않았다. 별도 Windows 환경은 확인되지 않았다.
- 다른 컴퓨터에서 같은 코드를 검증하는 [실행 안내와 결과 양식](https://github.com/whizzkid1452/Ayotbi/blob/feature/engine-validation/docs/other-machine-validation.md)을 PR #42에 추가했다. 기준 commit은 3afb9b8f028e60eecff44c454e3e673eb3361ea8이다. 다른 컴퓨터에서 실행한 결과는 아직 없다.
- P03/P04의 엔진 채택 검증과 병행할 수 있는 엔진 독립 코어부터 진행한다. P10 이후 엔진 의존 기능은 채택 조건 확인 후 연결한다.
- Draft PR 생성은 승인받았다. 병합이나 유료 라이선스 구매를 승인받은 것으로 해석하지 않는다.

## 결정 대기 항목

| 항목 | 확인된 사실 | 다음 조치 |
| --- | --- | --- |
| Dot 전달 위치 | 사용자에 따르면 Dot은 다른 Mac 서버에서 실행 중임. 현재 도구에는 해당 Dot으로 직접 보내는 경로가 없으며, 이 Mac의 기본 SSH 설정 파일도 없음. Dot의 구체적인 실행 방식과 접근 주소는 미확인 | 서버의 SSH 주소·호스트 별칭 또는 Dot 대화 링크를 질문함. Dot이 읽었다는 확인 전에는 알림 완료로 표시하지 않음. 저장소의 feature/implementation-plan 브랜치 또는 PR #34로 공유 자료 확인 가능 |
| 원격 CI 실행 | 기존 PR #33에는 Actions 사용 한도·비용 때문에 원격 실행을 보류한 기록이 있음. 현재 예산은 미확인 | 로컬 검증과 원격 설정을 구분해 기록하고, 비용 상태를 확인한 뒤 원격 실행 정책 확정 |
| 외부 배포 라이선스 | 비공개 배포 방향만 확정. JUCE·Tracktion의 사용 권한 확보 여부는 미확인 | P04에서 고정한 버전의 조건과 실제 사용 권한 확인. 구매나 계약 수락은 별도 결정 |
| Linux 코어 검증 | Docker CLI는 있으나 로컬 Docker daemon/socket이 실행 중이지 않음. headless 코어는 macOS에서만 실행 확인 | Linux 런타임 또는 CI 실행 환경 확보 후 같은 fixture 검증 |
| 지원 장비와 접근 방법 | 현재 호스트는 macOS arm64. 다른 로컬은 Dot이 실행 중인 Mac 서버로 확인됨. 서버의 macOS 버전·CPU 종류·접속 방법·오디오 장비는 미확인 | 접근 경로 확인 후 환경에 맞는 검증 절차 선택. 다른 Mac의 결과를 Windows 검증으로 취급하지 않음. 실제 실행 결과 확보 전 원격 검증 완료로 표시하지 않음 |

## 기록 원칙

- 확인된 사실, 구현 결과, 아직 검증하지 않은 항목을 구분한다.
- 결정이 필요한 항목에는 선택지·추천안·영향·현재 상태를 덧붙인다.
- 다른 Mac 서버의 Dot이 이 문서를 자동으로 읽거나 알림을 받는다고 가정하지 않는다. Dot을 다른 Codex 대화와 동일한 대상으로 단정하지 않는다.
- 파일에 인증 정보, 내부 지침, 관련 없는 개인 정보를 기록하지 않는다.

## Dot 또는 다른 대화에 전달할 내용

이 대화와 자동으로 연결된 메시지 채널은 없다. 다른 대화에는 다음처럼 한 번 전달하면 된다.

> `/Users/user/Documents/code/whizzkid/Ayotbi/docs/coordination.md`와 같은 폴더의 `implementation-plan.md`를 읽어줘. PR #34-#42의 진행 상황과 결정 대기 항목이 있어. 실제 통합 코드와 테스트는 `/Users/user/Documents/code/whizzkid/Ayotbi-worktrees/engine-validation`의 `feature/engine-validation` 브랜치에 있어. P04는 아직 엔진 채택 조건을 통과하지 않았어.

다른 컴퓨터에서는 위 Mac의 로컬 경로를 사용할 수 없다. 저장소 접근 권한이 있는 대화에는 다음처럼 전달한다.

> 비공개 저장소 `whizzkid1452/Ayotbi`의 `feature/implementation-plan` 브랜치에서 `docs/coordination.md`와 `docs/implementation-plan.md`를 읽어줘. 검증 코드는 `feature/engine-validation` 브랜치에 있고, 그 브랜치의 `docs/other-machine-validation.md`에 고정 commit·OS별 실행 절차·결과 양식이 있어. 먼저 현재 컴퓨터의 OS와 사용 가능한 장비를 확인하고, 실행 결과와 실패 로그를 남겨줘. P04의 실제 녹음·루프백·지속 부하·사용권 확인은 아직 완료되지 않았어.

이 문서는 저장소 접근 권한이 있는 Dot 또는 다른 대화가 읽을 수 있는 공유 파일이다. 실제 열람·알림 수신은 확인하지 않았다.
