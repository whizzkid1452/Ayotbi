# GitHub Actions 검증 범위와 사용량

`Check`는 모든 PR과 `main` push에서 계속 실행한다. PR 검증은 병합 전 변경을,
`main` 검증은 실제 병합 결과와 직접 push를 검사하므로 둘 중 하나를 제거하지 않는다.
같은 PR에서 새 실행이 시작되면 이전 실행을 취소한다. PR diff에는 이전 커밋의 변경도
포함되므로 최신 실행이 검증 범위를 이어받는다. 반면 `main` push는 각 실행을 독립된
그룹으로 유지한다. 뒤따르는 문서 push가 이전 네이티브 push의 검증을 취소하거나
대기열에서 밀어내지 않도록 하기 위해서다. 서로 다른 PR도 취소 그룹을 공유하지 않는다.

## 변경 경로별 실행

| 변경                                                               | web                                           | native                                  |
| ------------------------------------------------------------------ | --------------------------------------------- | --------------------------------------- |
| `README.md`, `docs/**/*.md`만 변경                                 | 기존 전체 저장소 포맷 검사                    | Ubuntu에서 영향 없음 표시, macOS 미할당 |
| `apps/web/**`와 위 문서만 변경                                     | 기존 `pnpm check` 전체 + JavaScript 증거 수집 | Ubuntu에서 영향 없음 표시, macOS 미할당 |
| 네이티브·공통 프로토콜·빌드 설정·의존성·검증 스크립트·그 밖의 경로 | 기존 웹 검증 전체                             | 기존 macOS 검증 전체                    |
| 변경 범위가 비어 있거나 확인 불가                                  | 기존 웹 검증 전체                             | 기존 macOS 검증 전체                    |

`docs/` 안의 JSON 증거와 이미지, 테스트 fixture, 새 경로는 문서 예외에 포함하지 않는다.
`apps/ai-plan-api/**`도 보수적으로 양쪽을 검사한다. 네이티브 변경에서 웹 검사를
생략하지 않으므로 프리뷰 패키징·공통 계약과 포맷 검사도 유지된다.

검사 범위는 `.github/scripts/ci_scope.py`가 로컬 Git diff로 정한다.
PR은 merge-base부터 head까지, push는 before부터 after까지의 모든 변경을 읽는다.
이름 변경을 삭제·추가로 처리하고 NUL로 파일명을 구분한다. API의 변경 파일 페이지나
300개 경로 제한에 의존하지 않는다. 최초 push·조회 불가·알 수 없는 이벤트는 전체 검사로 돌아간다.

워크플로 수준의 `paths-ignore`를 쓰지 않는다. 기존 `web`, `native` 체크 이름은
그대로 유지하며, `changes` 작업 자체가 실패하면 두 작업도 Ubuntu에서 실패한다.
영향 없음으로 처리한 네이티브 작업은 실제 테스트가 통과했다고 기록하지 않는다.
검증을 수행한 경우에만 기존 증거 산출물을 같은 이름·경로·14일 보관 기간으로 올린다.

## macOS에서 유지하는 범위

아래 명령은 모두 기존과 동일하다.

```sh
cmake -S . -B build/native -DCMAKE_BUILD_TYPE=Debug
cmake --build build/native --parallel 4
ctest --test-dir build/native --output-on-failure
python3 scripts/test-native-bridge.py
python3 scripts/test-ai-plans.py
python3 scripts/collect-phase0-evidence.py --scope native
```

브리지 테스트와 AI 계획 회귀는 실제 `Ayotbi Bridge.app/Contents/MacOS/Ayotbi Bridge`를
실행한다. 빌드도 Plugin Worker를 앱의 `Contents/Helpers`에 복사하며, 증거 수집은
동일 앱 바이너리와 네이티브 의존성을 관찰한다. 이 경로는 macOS에 유지한다.
일부 순수 C++ CTest는 이식 가능하지만, Linux로 옮기기만 하면 대상 macOS의 회귀
범위가 줄어든다. 이번 변경은 전체 CTest를 유지하고 무관한 웹·문서 변경에서만
macOS 작업을 분리한다. 크로스 플랫폼 CMake와 브리지 실행 경로의 이식은 별도 작업이다.

의존성 캐시는 기존 `build/native/_deps` 범위를 유지하되 macOS 버전·CPU 아키텍처·
`CMakeLists.txt` 해시로 구분한다. 네 개 FetchContent 의존성의 핀 변경이 키에 반영된다.
완성 앱이나 테스트 성공 결과를 캐시로 재사용하지 않는다. 작업 제한 시간은
변경 분류 5분·웹 15분·네이티브 45분으로 두어 멈춘 실행의 소비를 제한한다.

## 예상 절감과 한계

[기존 성공 실행 40215510457](https://github.com/whizzkid1452/Ayotbi/actions/runs/40215510457)에서
작업 시작부터 종료까지 웹은 51초, 네이티브는 12분 8초였다. 네이티브의 브리지
회귀 단계만 8분 30초였다. 이 표본을 적용하면 문서·웹 화면 변경 **실행 한 건당
약 12분의 macOS 작업을 제거**한다. 문서 변경에서는 웹 테스트·빌드·증거 수집도 생략하고
포맷 검사만 유지한다. 대신 짧은 Ubuntu 변경 분류 작업과 `native` 결과 표시 작업이 추가된다.

예를 들어 무관한 변경 실행 10건이면 표본 기준 약 121분의 macOS 실행을 피한다.
이는 OS별 과금·무료 제공량 환산 전의 러너 실행 시간 추정이다. 새로운 실행의 소요 시간,
캐시 상태, 분 단위 반올림과 계정 청구 규칙에 따라 실제 제공량 절감은 달라진다.
네이티브·공통 변경에는 분류 작업만큼 오버헤드가 추가되며 전체 검증 비용은 유지된다.
취소로 아끼는 양은 이전 실행의 남은 시간에 따라 달라지고 이미 소비한 시간은 반환되지 않는다.

## 로컬 검증과 한도 소진 시 운영

```sh
python3 .github/scripts/test_ci_scope.py
pnpm install --frozen-lockfile
pnpm check
pnpm evidence:phase0 --scope javascript
actionlint .github/workflows/check.yml
git diff --check
```

분류 회귀는 삭제·이름 변경·여러 커밋·350개가 넘는 변경·조회 실패를 포함한다.
전체 네이티브 명령은 macOS 개발 환경에서 별도로 실행할 수 있다.

2026-10-26 확인한 기존 실패 실행
[40219286225](https://github.com/whizzkid1452/Ayotbi/actions/runs/40219286225)는
`web`과 `native` 모두 실행 단계가 0개다. 계정 한도·결제 문제로 시작되지 않은 상태를
애플리케이션 테스트 실패 또는 성공으로 간주하지 않는다. 계정 예산은 확인되지 않았다.

이 최적화 PR의 HEAD 커밋에는 `[skip ci]`를 넣어 새 유료 실행 가능성을 차단한다.
계정 결제 설정과 워크플로 활성화 상태는 변경하지 않으며 실행·재실행·수동 실행도 요청하지 않는다.
따라서 이 PR의 원격 CI는 미검증 상태이며 필수 체크가 Pending으로 남을 수 있다.
로컬 검증 성공으로 원격 성공 상태를 대체하거나 자동 병합하지 않는다.
무료 제공량이 복원되고 추가 청구가 발생하지 않는 상태를 확인한 후, skip 표식 없는
후속 커밋으로 실제 PR 검증을 실행해야 한다. 사용자 안내의 초기화 예정일은 2026-11-01이다.
