# Ayotbi

웹에서 의도를 말하고 샘플을 편집하는 AI DAW. 로컬 Audio Bridge로 사용자가 설치·인증한 외부 플러그인을 활용하고, 제작·공연·모바일·SDK·커뮤니티로 확장한다.

현재 **macOS 브리지와 웹 편집기의 Phase 1 제작 기능 및 Phase 2 기능 구현·통합 검증 단계**다. 샘플 편집·16패드·8마디 패턴·8트랙 믹싱·Undo·백업·WAV 출력, 소리 고정·세 후보 비교, 플러그인 워커 분리와 문서 v2 이동을 구현했다. 실제 AI 공급자 호출과 한국어 150문장 평가는 아직 실행하지 않았다.

2026-10-25의 HTTPS·UAD 실제 청취 확인에 이어 자동 회귀와 일부 화면·설치 플러그인 검사를 수행했다. Chrome 로컬 접근 권한의 거절·철회, 장시간 실장치 품질, Apple 서명·공증, 예비 5명·최종 20명 사용자 검증이 남아 있다. **G0 전체 통과와 비공개 MVP 출시 완료로 표시하지 않는다.**

- **[2026-10-26 구현·검증 현황과 실행 안내](docs/MVP_DELIVERY_2026-10-26.md)**: 현재 기능, 근거 커밋, 수동 테스트와 남은 출시 조건.
- [프로젝트 문서 v2](docs/MVP_PROJECT_V2.md), [개인 백업](docs/PROJECT_BACKUP.md): 서로 다른 파일 형식과 명시적 이동·복구 경계.
- [플러그인 프로세스 분리](docs/PLUGIN_PROCESS_ISOLATION.md), [명령·저장 복구](docs/BRIDGE_RECOVERY.md), [소리 고정](docs/INTENT_LOCKS.md).
- [AI 편집 계획](docs/AI_EDIT_PLANS.md), [AI 평가 실행기](docs/AI_PLAN_EVALUATION.md): 구현·모의 검사와 미실행 실모델 평가의 구분.
- [개발 프리뷰 패키징](docs/DEVELOPMENT_PREVIEW.md): 앱·웹·워커 묶음과 무결성 검사. 일반 사용자 설치 승인과 구분.

Phase 0 당시 환경과 직접 검증 기록은 이력으로 보존한다. 현재 실행 계약·테스트 수는 위 전달 문서와 실제 소스의 버전을 우선한다.

- [Phase 0 개발과 검증](docs/PHASE0_DEVELOPMENT.md), [당시 의존성·플러그인·개인정보 범위](docs/PHASE0_DEPENDENCIES.md)
- [당시 직접 테스트 순서](docs/PHASE0_TESTING.md), [당시 실행 계약](docs/PHASE0_PROTOCOL.md)
- [환경·의존성 기록과 CI 산출물](docs/PHASE0_EVIDENCE.md), [연결 선택 근거](docs/PHASE0_DECISIONS.md)
- [2026-10-25 HTTPS·UAD 직접 검증 결과](docs/G0_VALIDATION_2026-10-25.md)

## 개발 기준 문서

**[최종 제품 목표·전체 개발 플랜](docs/AI_DAW_FINAL_PLAN.md)**을 현재 개발 기준으로 사용한다. 최종 목표, 제품 구조, 웹·브리지 연결, MVP, 전체 Phase별 TODO, 검증·출시 조건을 함께 관리한다.

- [초창기의 철학 원문](docs/AI_DAW_FINAL_PLAN.md#0-초창기의-철학)
- [최종 제품 목표](docs/AI_DAW_FINAL_PLAN.md#1-3-최종-제품의-목표)
- [전체 로드맵과 Phase별 TODO](docs/AI_DAW_FINAL_PLAN.md#10-전체-로드맵과-phase별-todo)
- [병렬 개발 구조도와 작업 선행 조건](docs/PARALLEL_DEVELOPMENT_PLAN.md)
- [웹·브리지 시스템 구조](docs/AI_DAW_FINAL_PLAN.md#4-시스템-구조)
- [12주 MVP 일정](docs/AI_DAW_FINAL_PLAN.md#8-12주-mvp-개발-일정)
- [검증·출시 조건](docs/AI_DAW_FINAL_PLAN.md#9-검증과-출시-조건)

## 제품 개발 단계

- **Phase 0:** 웹·브리지 연결과 UAD 호스팅의 기술·고객 검증.
- **Phase 1:** 기본 샘플 제작·저장·출력 엔진과 웹 편집.
- **Phase 2:** 챗 편집·잠금·변형 후보를 포함하는 비공개 MVP.
- **Phase 3:** Windows·편곡·자동화·검색·동기화·유료 베타.
- **Phase 4:** 브리지 없이 사용하는 웹 제작 모드.
- **Phase 5:** Stage·Performance Capsule·MIDI·Push 등 공연 도구.
- **Phase 6:** iOS·Android 제작과 기기 간 프로젝트 이어하기.
- **Phase 7:** 공개 레시피·DSP·컨트롤러 SDK와 창작 커뮤니티.
- **Phase 8:** 유료 마켓·정산·교육·팀·사업 운영 확장.

각 Phase의 체크박스는 계획한 제품 작업이다. 완료 여부는 구현·테스트·실기기·사용자 결과를 확인한 뒤 갱신한다. 일정과 비용·가격은 검증할 가정이다.

## 참고 자료

- [제품·사업·기술 조사 보고서](docs/AI_DAW_RESEARCH_REPORT.md): 공식 자료, 경쟁 사례, 라이선스, 가격·원가 가정.
- [초기 전체 구현 계획](docs/AI_DAW_IMPLEMENTATION_PLAN.md): 초기 대안과 장기 기능 검토 이력.
- [이전 MVP 개발 초안](docs/AI_DAW_MVP_DEVELOPMENT_PLAN.md): 독립 macOS 편집 앱을 우선하던 이전 계획.

현재 방향과 이전 초안이 다르면 최종 제품 목표·전체 개발 플랜을 따른다. 기존 네이티브 플러그인은 브리지가 실행하며, 웹 단독 모드의 웹용 플러그인과 지원 범위를 구분한다.
