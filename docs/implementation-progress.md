# 첫 출시 구현 진행 기록

최신 디자인·기능 로드맵의 진행 상황과 기존 36개 구현 PR의 기록을 담는다. 이전 기록의 기준은 [36개 구현 PR 계획](https://github.com/whizzkid1452/Ayotbi/blob/5a3f05c1493adebe112523c6e0c14869ba85638d/docs/implementation-plan.md)이다. 실장치·출시 검증은 [검증 투두](validation-todo.md)에 유지한다.

## 2026-11-24 디자인·기능 로드맵

[기능 통합 main `d95d3a8`](https://github.com/whizzkid1452/Ayotbi/tree/d95d3a81555c18b2ee33e3429a614bf210437fbe)에 로드맵 기능 PR 23개를 병합했다. 첫 마일스톤의 구현 PR 10개를 모두 반영했다. 요구사항별 상태는 [Notion 기능 스펙](https://app.notion.com/p/41c73b56612a818aaec8e42f75739f8d)에 기록한다.

| 계획 | main 반영 범위 | PR |
| --- | --- | --- |
| 01-03 | 공통 디자인·편곡 셸·프로젝트 시작과 복구 | [#147](https://github.com/whizzkid1452/Ayotbi/pull/147) · [#148](https://github.com/whizzkid1452/Ayotbi/pull/148) · [#149](https://github.com/whizzkid1452/Ayotbi/pull/149) |
| 04-05 | 저장된 샘플 검색·드롭 위치, 연결 클립 트림·페이드 | [#150](https://github.com/whizzkid1452/Ayotbi/pull/150) · [#152](https://github.com/whizzkid1452/Ayotbi/pull/152) |
| 06-10 | 입력 설정·펀치·테이크, WAV 드럼 키트, 수동 Warp, 출력·청취와 키보드 인수 흐름 | [#153](https://github.com/whizzkid1452/Ayotbi/pull/153) · [#154](https://github.com/whizzkid1452/Ayotbi/pull/154) · [#155](https://github.com/whizzkid1452/Ayotbi/pull/155) · [#151](https://github.com/whizzkid1452/Ayotbi/pull/151) · [#156](https://github.com/whizzkid1452/Ayotbi/pull/156) |
| C1-C3 | 누락 VST3 영향과 정상 트랙 편집·저장·복원, 원음·처리음·리턴 스템 | [#157](https://github.com/whizzkid1452/Ayotbi/pull/157) · [#158](https://github.com/whizzkid1452/Ayotbi/pull/158) · [#161](https://github.com/whizzkid1452/Ayotbi/pull/161) |
| H1 | 타사 VST3 검사 오류 수정과 네이티브 창·상태 검증 | [#159](https://github.com/whizzkid1452/Ayotbi/pull/159) |
| R1-R4 | 오디오·MIDI 동시 녹음, 완주·부분 루프 테이크, 직전 연주 복원, 외부 건반 스텝 입력 | [#166](https://github.com/whizzkid1452/Ayotbi/pull/166) · [#162](https://github.com/whizzkid1452/Ayotbi/pull/162) · [#160](https://github.com/whizzkid1452/Ayotbi/pull/160) · [#167](https://github.com/whizzkid1452/Ayotbi/pull/167) |
| A1 | 로컬 앱 제어 CLI 1차와 편집·Undo·요청 결과 조회 | [#163](https://github.com/whizzkid1452/Ayotbi/pull/163) |
| U4·U6·U7 | 믹서·라우팅·장치, 자동화 상세, 트랙 고정·바운스 | [#168](https://github.com/whizzkid1452/Ayotbi/pull/168) · [#169](https://github.com/whizzkid1452/Ayotbi/pull/169) · [#164](https://github.com/whizzkid1452/Ayotbi/pull/164) · [#170](https://github.com/whizzkid1452/Ayotbi/pull/170) |

### 최종 코드 검증

- [x] macOS Debug CTest 46/46과 헤드리스 Debug CTest 21/21을 통과했다. 병합 단계마다 원격 `main`의 소스 트리를 검증한 통합본과 대조했다.
- [x] 가상 오디오·MIDI로 샘플 배치, 드럼·오디오 녹음, 한 박 보정, 재열기, WAV·스템 출력과 청취 후 편집 복귀를 검증했다. 동시 녹음과 MIDI 루프·스텝 입력, 누락 VST3 경로도 회귀 검사에 포함했다.
- [x] 최종 앱에서 1100×620, 1440×864, 1460×760, 2560×1440의 UI 스냅샷을 생성했다.
- [ ] 실물 마이크·MIDI 건반과 VoiceOver, 두 PC의 누락 VST3 복원, Windows·WASAPI와 배포 서명·공증 검증이 남아 있다. [검증 투두](validation-todo.md)

A1의 저장·렌더·협업 명령 이식과 자연어 패널은 후속 범위다. GitHub Native 워크플로가 비활성 상태여서 위 검사 수치는 로컬 실행 결과를 기록했다.

## 공개한 구현

| 단계 | 구현 | PR | 상태 |
| --- | --- | --- | --- |
| P01-P03 | 빌드·장치·플러그인 진단 | #35, #36, #41 | 기존 Draft |
| P04 | 모델·Undo·플러그인 복원·WAV 연결 실험 | #42 | 구현 일부 완료, 실장치 채택 검증 보류 |
| P05-P07 | 모델·편집·저장 복구 | #37-#39 | 기존 Draft |
| P08 | 같은 revision의 플러그인 스냅샷 | [#43](https://github.com/whizzkid1452/Ayotbi/pull/43) | 구현·자동 검사 완료 |
| P09 | 문서 검증·diff·초기 병합 | #40 | 기존 Draft |
| P10 | 모델·엔진 세션과 편집·Undo·열기 | [#44](https://github.com/whizzkid1452/Ayotbi/pull/44) | 구현·자동 검사 완료 |
| P11 | 비동기 오디오 가져오기·파형·타임라인 | [#45](https://github.com/whizzkid1452/Ayotbi/pull/45) | 구현·자동 검사 완료 |
| P12 | 클립 이동·분할·트림·페이드 | [#46](https://github.com/whizzkid1452/Ayotbi/pull/46) | 구현·자동 검사 완료 |
| P13 | 오디오 녹음·모니터링·복구 | [#47](https://github.com/whizzkid1452/Ayotbi/pull/47) | 구현·자동 검사 완료 |
| P14 | MIDI 입력·기본 악기·녹음·원본 보존 | [#48](https://github.com/whizzkid1452/Ayotbi/pull/48) | 구현·자동 검사 완료 |
| P15 | 피아노롤·노트 편집·퀀타이즈 | [#49](https://github.com/whizzkid1452/Ayotbi/pull/49) | 구현·자동 검사 완료 |
| P16 | 실시간 믹서·연속 조절 Undo·실제 출력 미터 | [#50](https://github.com/whizzkid1452/Ayotbi/pull/50) | 구현·자동 검사 완료 |
| P17 | 버스·센드·라우팅 | [#51](https://github.com/whizzkid1452/Ayotbi/pull/51) | 구현·자동 검사 완료 |
| P18 | 오토메이션 포인트 편집·재생·범위 기록 | [#52](https://github.com/whizzkid1452/Ayotbi/pull/52) | 구현·자동 검사 완료 |
| P19 | 플러그인 지연 보상·우회·입력 중단 | [#53](https://github.com/whizzkid1452/Ayotbi/pull/53) | 구현·자동 검사 완료 |
| P20 | 자동 저장·미완료 기록 복구·캐시 수명 | [#54](https://github.com/whizzkid1452/Ayotbi/pull/54) | 구현·자동 검사 완료 |
| P21 | WAV 내보내기·트랙별 렌더·읽기 전용 청취 | [#55](https://github.com/whizzkid1452/Ayotbi/pull/55) | 구현·자동 검사 완료 |
| P22 | 저장 스냅샷 Git·LFS 커밋·로컬 이력 | [#56](https://github.com/whizzkid1452/Ayotbi/pull/56) | 구현·자동 검사 완료 |
| P23 | 브랜치별 미커밋 작업 보존·후보 검증·활성 공간 재개 | [#57](https://github.com/whizzkid1452/Ayotbi/pull/57) | 구현·자동 검사 완료 |
| P24 | 음악 객체·속성·전후 단위와 연결 정보 비교 | [#58](https://github.com/whizzkid1452/Ayotbi/pull/58) | 구현·자동 검사 완료 |
| P25 | 3방향 병합·충돌 선택·무결성 재검증 | [#59](https://github.com/whizzkid1452/Ayotbi/pull/59) | 구현·자동 검사 완료 |
| P26 | 커밋 비교·충돌 선택·두 부모 병합 버전 | [#60](https://github.com/whizzkid1452/Ayotbi/pull/60) | 구현·자동 검사·예제 화면 확인 완료 |
| P27 | 공용 계정·권한·네이티브 로그인·헤드리스 경계 | [#61](https://github.com/whizzkid1452/Ayotbi/pull/61) | 구현·격리 통합 검사·macOS 화면 확인 완료 |
| P28 | 인증된 Git Smart HTTP·프로젝트별 bare 저장소 | [#62](https://github.com/whizzkid1452/Ayotbi/pull/62) | 구현·실제 Git 통합 검사 완료 |
| P29 | Git LFS Batch·해시 검증·프로젝트별 S3 객체 | [#63](https://github.com/whizzkid1452/Ayotbi/pull/63) | 구현·실제 Git LFS와 로컬 S3 계약 검사 완료 |
| P30 | 격리 수신 검증·공유 브랜치 보호 | [#64](https://github.com/whizzkid1452/Ayotbi/pull/64) | 구현·실제 Git 훅·헤드리스 검사 완료 |
| P31 | 데스크톱 원격 동기화와 독립 작업 공간 | [#65](https://github.com/whizzkid1452/Ayotbi/pull/65) | 구현·전송 코어 통합 검사·macOS 화면 확인 완료 |
| P32 | 제품 PR·커밋별 비교와 댓글·검증·공유 병합 | [#66](https://github.com/whizzkid1452/Ayotbi/pull/66) | 구현·실제 Git 병합·상태 복구 검사 완료 |
| P33 | 고정 커밋 리뷰 렌더·비공개 미디어 버전 | [#67](https://github.com/whizzkid1452/Ayotbi/pull/67) | 구현·실제 네이티브 렌더와 해시 검사 완료 |
| P34 | VS Code 형태 Git 사이드바·웹 음악 리뷰와 WAV A/B | [#68](https://github.com/whizzkid1452/Ayotbi/pull/68) | 구현·macOS·로컬 웹 화면 및 통합 검사 완료 |
| P35 | 협업 백업·복원·운영 지표·통합 하니스 | [#69](https://github.com/whizzkid1452/Ayotbi/pull/69) | 구현·격리 환경 복원과 재개 검사 완료 |
| P36 | macOS·Windows 패키징과 출시 후보 점검 | [#70](https://github.com/whizzkid1452/Ayotbi/pull/70) | 구현·macOS 로컬 DMG 확인, 배포 서명·Windows 검증 보류 |

## 단계별 구현

- [x] P10 모델·엔진 세션과 편집·Undo·열기의 원자적 연결. headless CTest 8개·macOS CTest 13개 통과.
- [x] P11 오디오 가져오기·타임라인·파형·재생 위치. headless CTest 8개·macOS CTest 14개 통과.
- [x] P12 클립 이동·분할·트림·페이드. 코어 편집 47개 확인, headless CTest 9개·macOS CTest 15개 통과.
- [x] P13 오디오 녹음·입력 모니터링·지연 보정·부분 WAV 복구. 가상 루프백·오류 중단 포함 macOS CTest 16개, headless 9개 통과. 실장치는 별도 보류.
- [x] P14 MIDI 입력·녹음·악기 플러그인. 샘플 위치 회귀·실제 악기 재생·원본 백업·입력 해제 검사 포함 macOS CTest 17개, headless 9개 통과. 실장치는 별도 보류.
- [x] P15 피아노롤·노트 편집·퀀타이즈. 코어 70개 확인과 실제 화면 이벤트·Undo 검사 포함 macOS CTest 18개, headless 10개 통과.
- [x] P16 믹서·미터. 라이브 실행 상태·2,400샘플 스무딩·연속 조절 Undo·실제 peak·과부하·저장 복원 포함 macOS CTest 19개, headless 10개 통과.
- [x] P17 버스·센드·라우팅. 코어 75개 확인과 실제 WAV 렌더 12개·삭제 무결성·순환 거절·Undo 검사 포함 macOS CTest 21개, headless 11개 통과.
- [x] P18 오토메이션 편집·재생·기록. 코어 101개 확인, 실제 파라미터 렌더 8개·그래프 이벤트·범위 기록·Undo·저장 복원 포함 macOS CTest 23개, headless 12개 통과. 기록 중 고정한 값의 유지 회귀도 통과.
- [x] P19 플러그인 지연 보상·우회·모니터링 정책. 코어 19개 확인과 가상 실시간 병렬 정렬·지연 변경·입력 중단·원본 재열기 포함 macOS CTest 25개, headless 13개 통과. 실장치는 별도 보류.
- [x] P20 SQLite 자동 저장·복구·로컬 캐시 수명 관리. 복구 131개·편집 132개·세션 44개 조건, SIGKILL·진행 중 MIDI 원본·자동 저장·요청 원장 전환 포함 macOS CTest 27개, headless 14개 통과. 전원 차단·실장치는 별도 보류.
- [x] P21 WAV 내보내기·트랙 렌더·누락 플러그인 청취. 별도 렌더 프로세스·저장 스냅샷·WAV 재읽기·취소·패키지 무결성·읽기 전용 후보를 구현. 범위 41개 조건, macOS CTest 29개·headless 15개 통과. 실제 외부 플러그인·실장치·Windows는 별도 보류. 상세는 [WAV 내보내기](wav-export.md) 참고.
- [x] P22 Git·LFS 실행·초기화·저장 스냅샷 커밋·이력. 실제 Git·LFS 포인터와 객체 검증, 색인 보존, 브랜치 경합·취소·원본 보존, 네이티브 저장→커밋·독립 Undo 포함 macOS CTest 32개·headless 17개 통과. 상세는 [로컬 버전 이력](local-version-history.md) 참고. Windows·Linux·전원 차단은 별도 보류.
- [x] P23 브랜치·후보 공간·안전한 전환. 연결 작업 트리별 초안·복구 보존, 실제 Git·LFS 86개 조건, 네이티브 후보 실패·Undo 유지·활성 공간 재개 포함 macOS CTest 34개·headless 18개 통과. 큰 노트 문서의 JSON 중복·깊이 검사도 유지. 상세는 [브랜치 작업 공간](project-branches.md) 참고. Windows·Linux·전원 차단·폴더 이동은 별도 보류.
- [x] P24 음악 단위 diff. 트랙·클립·노트·오토메이션·라우팅·플러그인과 시간 맵을 안정적인 객체 ID와 속성으로 비교. 전후 값·단위·참조를 반환하며 기존 명령 유지. macOS·헤드리스 빌드 및 양쪽 관련 CTest 4개씩 통과. [음악 객체 비교](music-diff.md) 참고.
- [x] P25 전체 3방향 병합. 독립 편집·유일한 순서 병합, 시간·라우팅·원본·오토메이션·불투명 상태 충돌, 사용자 선택과 무결성 재검증을 연결. diff·병합 70개 조건, 헤드리스 CTest 19개와 macOS 관련 CTest 4개 통과. [음악 병합](music-merge.md) 참고.
- [x] P26 이력·충돌 해결 UI·병합 커밋. 두 커밋 비교, 기준 커밋에서 새 분기, 문서·미디어·실행 후보 검사와 두 부모의 새 결과 브랜치 공개. 실제 Git 검사 45개 조건, macOS 전체 CTest 37개·헤드리스 20개 통과, 마지막 화면 변경의 네이티브 검사 재통과. [커밋 비교와 병합](local-merge-workflow.md) 참고.
- [x] P27 Go·PostgreSQL 공용 계정·초대·역할, 브라우저 로그인과 네이티브 PKCE 코드 교환·OS 자격 증명 저장소, 헤드리스 도구 실행 경계. 테스트 OIDC와 PostgreSQL 통합 검사, 실제 헤드리스 도구 호출, macOS 로그인 창 확인. 운영 로그인은 검증 투두에 보류. [협업 계정](collaboration-identity.md) 참고.
- [x] P28 인증된 Git Smart HTTP. 프로젝트별 private bare 저장소와 실제 Git 복제·가져오기·밀어넣기, 청크 수신, 역할·경로 격리 확인. [협업 Git 전송](collaboration-git-http.md) 참고.
- [x] P29 Git LFS Batch·검증·S3 저장. 실제 Git LFS로 업로드·복제 복원, 중복 생략, 해시 오류·프로젝트 분리·권한 철회 검사. [협업 미디어](collaboration-lfs.md) 참고.
- [x] P30 Git 격리 수신 검사·공유 브랜치 보호. C++ 문서와 필수 미디어, 곡 식별자, 새 커밋 그래프 검증. 실제 Git에서 무효 조상·미디어 누락·공유 브랜치 직접 수정 거절 확인. [수신 검증](collaboration-receive-policy.md) 참고.
- [x] P31 데스크톱 원격 연결·푸시·참조 가져오기·새 공간 내려받기. 실제 Git·LFS 전송, 받은 WAV 바이트, 로컬 HEAD·편집 문서·기존 폴더 보존 검사. [원격 동기화](desktop-remote-sync.md) 참고.
- [x] P32 커밋 고정 제품 PR·내부 댓글·음악 diff·검증·병합 API. 실제 Git에서 오래된 검토 거절, 두 부모 병합, 완료 상태 복구 검사. [제품 PR과 댓글](collaboration-reviews.md) 참고.
- [x] P33 리뷰 커밋별 렌더 큐·비공개 미디어 버전. 실제 macOS 렌더 작업자의 WAV·해시, 중복 요청, 누락 플러그인과 접근 차단 검사. [리뷰 렌더](collaboration-review-renders.md) 참고.
- [x] P34 왼쪽 소스 제어·실제 Git 그래프·제품 PR 진입, 웹 고정 커밋·음악 diff·댓글·WAV A/B. macOS와 로컬 웹 화면, 비공개 바이트 범위 검사. [소스 제어와 웹 리뷰](collaboration-review-ui.md) 참고.
- [x] P35 Git·PostgreSQL·LFS·리뷰 WAV 백업과 빈 대상 복원, 요청 식별자·운영 지표와 통합 하니스. 같은 Mac의 두 작업 폴더 및 별도 저장소 복원 확인. [협업 운영](collaboration-operations.md) 참고.
- [x] P36 macOS·Windows 패키징과 서명·공증 옵션, 업데이트·설치 도구 확인 경로. macOS 로컬 DMG 생성·추출과 내장 도구를 확인했으며 배포 인증서·Windows 검증은 보류. [출시 패키징](release-packaging.md) 참고.

체크는 해당 코드·연결·필요 자동 검사가 완료된 뒤 갱신한다. 실제 하드웨어·다른 운영체제·서명 계정이 필요한 실행은 별도 검증 상태로 남기며 구현 완료와 혼동하지 않는다.

## 사맛디 렌더 게시 · 2026-11-24

- [x] macOS에서 저장한 렌더 패키지를 검증한 뒤 사맛디에 새 음원 또는 기존 음원의 수정본으로 게시한다. 요청을 다시 보내면 같은 버전 ID를 사용한다. [어엿비 #165](https://github.com/whizzkid1452/Ayotbi/pull/165) · [사맛디 게시 API #57](https://github.com/whizzkid1452/Samtdi/pull/57)
- [x] macOS 앱과 렌더 작업자 빌드, `desktop-startup`·`render-workflow` CTest를 통과했다. 격리 OAuth 세션을 주입한 QA 빌드에서 7초 스테레오 WAV를 새 음원과 수정본으로 각각 게시했다. 같은 렌더 재게시 시 중복이 없었고, 사맛디에서 원본 SHA-256 일치와 L/R 파형, 브라우저 재생을 확인했다. [검증 결과와 화면](https://github.com/whizzkid1452/Ayotbi/pull/165)
- [ ] 원본 macOS 빌드에서 키체인 세션으로 프로젝트를 불러와 게시를 재검증한다. 이전 확인에서는 macOS 키체인 승인이 대기 상태였다. 선택적 커밋·리뷰 출처와 운영 인증 환경도 검증이 남았다. 두 구현 PR은 Draft 상태다. [사맛디 기능 스펙 DAW-02](https://app.notion.com/p/41c73b56612a8145a0eaff7c804ea8ea)
