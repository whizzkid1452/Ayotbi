# Phase 0 환경·의존성 기록

## 직접 테스트 없이 수집할 결과

저장소 루트에서 실행한다. Python 3.10 이상과 설치된 Node·pnpm이 필요하다. 도구는 브리지·오디오 장치·브라우저·외부 플러그인을 실행하지 않으며 연결 코드·프로젝트·사용자 오디오·환경 변수·Git credential을 읽지 않는다.

```sh
pnpm check
pnpm evidence:phase0 --scope javascript
```

네이티브 의존성을 CMake로 준비했다면 전체 기록도 수집할 수 있다. 기존 빌드가 있는 이 작업 환경에서 전체 수집을 실행했다. 의존성이 없으면 네이티브 원문을 확인했다고 기록하지 않고 실패한다.

```sh
pnpm evidence:phase0
```

수집 범위는 `all`, `javascript`, `native`다. 결과는 Git에서 제외한 `build/evidence/phase0/<범위>/`에 저장한다. 수집이 성공하면 해당 범위의 이전 생성물을 교체한다. 이 경로에 수동 테스트 원본이나 개인 자료를 보관하지 않는다.

## 생성 파일의 의미

- `environment.json`: 코드 커밋·미커밋 여부·lockfile 해시, OS·아키텍처, Python·Node·pnpm이 사용하는 Node·pnpm·CMake·기본 C++ 컴파일러 버전, CMake의 입력 URL·선언한 아카이브 해시, 관찰한 네이티브 바이너리·웹 산출물의 해시·바이트 길이.
- `licenses.json`: 이 OS에 설치된 JavaScript 패키지의 이름·정확한 버전·선언 라이선스·운영/개발 구분, 고지 파일의 상대 경로·해시·바이트 길이, 네이티브 고지와 JUCE 상위 의존성 목록.
- `tests.json`: 존재하는 테스트 결과의 성공 여부·개수·저장소 상대 테스트 파일명. 절대 경로·실패 스택·응답 본문은 제외한다. 검사 보고서가 없으면 `collected: false`다.
- `notices/`: 설치 패키지의 LICENSE·COPYING·NOTICE와 JUCE·VST3·HTTP 라이브러리 고지, JUCE의 원본 SPDX 목록. 파일 내용은 변환하지 않고 복사한다.

환경에 기록한 커밋이 관찰한 기존 바이너리를 빌드한 커밋이라는 뜻은 아니다. 수집기는 둘의 연결을 증명하지 않으므로 `binaryBuildCommitVerified: false`를 남긴다. CI에서는 같은 작업에서 체크아웃·빌드·검사·수집을 수행한 로그와 산출물을 함께 확인한다. 수집만 다시 실행해 오래된 검사 결과를 새 검사로 인정하지 않는다.

Vitest의 원본 JSON은 `build/evidence/web-tests.raw.json`에 있으며 절대 경로가 포함될 수 있다. 네이티브 검사는 개인 응답 없이 개수와 사례 ID만 `build/evidence/native-tests.json`에 남긴다. CI에는 정해진 범위 폴더의 요약과 고지만 업로드한다. `build/evidence` 전체나 플러그인 검사 보고서는 업로드하지 않는다.

`observationLimits`의 브라우저 승인·HTTPS 권한·오디오 장치·외부 플러그인은 항상 `not-probed`, G0는 `false`다. 수집 성공과 직접 검증 성공을 구분한다.

## 이번에 확인한 기록

2026-10-19 이 Mac에서 Python 3.14.6·Node 26.4.0·pnpm 내부 Node 26.4.0·pnpm 11.25.0·CMake 4.0.3·기본 AppleClang 16.0.0을 확인했다. 설치된 JavaScript 패키지는 151개이며 운영 4개·개발 147개다. OS별 선택적 패키지가 다르므로 CI와 개수가 같아야 하는 기준은 아니다.

운영 패키지는 React 19.3.1, React DOM 19.3.1, Scheduler 0.28.0, Zod 4.6.7이며 설치 메타데이터의 선언 라이선스는 MIT다. JUCE 9.0.4의 원본 SPDX에는 63개 항목이 있다. 미사용 모듈·도구·예제도 포함하므로 실제 바이너리에 링크한 63개 의존성이라는 뜻은 아니다.

이번 설치에서 원문 고지가 없는 개발 패키지는 `@humanfs/types@0.15.0`, `@rolldown/binding-darwin-arm64@1.2.14`, `esrecurse@4.3.0`, `imurmurhash@0.1.4`, `keyv@4.5.4`, `natural-compare@1.4.0`이다. `reviewRequired: true`로 기록했다. 선언 라이선스가 알려져 있고 고지가 존재해도 법적 배포 허가로 판정하지 않으며 최상위 `distributionApproved`는 항상 `false`다.

## CI에서 확인

PR과 main 검사에서 웹은 `pnpm check` 후 JavaScript 범위를, macOS는 네이티브 빌드·통합 검사 후 native 범위를 수집한다. Actions의 `phase0-web-evidence`, `phase0-native-evidence` 산출물은 14일 동안 보관한다. 이 보관 기간이 지나면 필요한 버전에서 다시 실행하고 원래 실행 기록과 구분한다.

`pnpm check`에는 계약·웹 복구 검사 84개와 기록 도구 검사 13개가 포함된다. 네이티브 통합 검사 6개는 macOS CI의 별도 검사다. 일반 CI는 상용 플러그인을 설치하거나 G0 직접 검증을 대신하지 않는다.

## 기록 도구의 검사

`pnpm test:evidence`는 도구 출력에서 로컬 경로 제거, 설치 범위 밖의 경로 거절, 패키지 식별자·운영 의존성 누락 거절, 원문 바이트·해시 보존, 누락된 고지·검사 결과의 명시적 표시를 검사한다. 도구 버전과 라이선스 목록은 실제 CLI에서 읽으며 테스트는 임시 설치 폴더와 가짜 CLI 경계를 사용한다.
