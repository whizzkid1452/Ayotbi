# 어엿비 데스크톱 디자인 대조표

2026년 11월 19일 최종 Figma와 소스 기준 커밋 `5cd3eee`를 연결한다. 화면 대상 93개에는 부분 구현 항목의 기존 조작도 포함된다. 각 행의 기능명은 스펙의 범위를, 대표 상태는 시안에 그려진 조작을 가리킨다. [기능 스펙](https://app.notion.com/p/41c73b56612a818aaec8e42f75739f8d)

## 최종 디자인의 23개 보드

| 섹션 | 보드 |
| --- | --- |
| 시작 · 프로젝트 · 스펙 대조 | [어엿비 · Hallmark 최종 개편안](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=6-2) · [편곡 워크스페이스](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) · [프로젝트 · 복구](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=5-2) · [프로젝트와 자료 복구](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=35-2) · [스펙 대조표](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=55-2) |
| 편곡 · 작업 도구 | [작업 화면과 조작 설정](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=37-2) · [소리 탐색과 샘플 가져오기](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) · [시간맵과 재생 설정](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) · [편곡과 클립 조작](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 편집 · 녹음 · MIDI | [편집 · 녹음](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=2-2) · [오디오 녹음과 테이크](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) · [피아노롤과 MIDI 파일](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) · [MIDI 연주와 입력 녹음](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=44-2) |
| 믹싱 · 플러그인 · 자동화 | [믹싱 · 내보내기](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=3-2) · [믹서와 신호 경로](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=47-2) · [VST3 장치와 프리셋](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=48-2) · [오토메이션 편집과 기록](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=49-2) |
| 버전 관리 · 협업 | [버전 관리 · 협업](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=4-2) · [브랜치 · 변경 비교 · 병합](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=45-2) · [원격 동기화 · 협업 계정](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=40-2) · [GitHub PR · 제품 PR · 커밋별 A/B](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=46-2) |
| 내보내기 · 렌더 | [내보내기와 읽기 전용 청취](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=50-2) · [트랙 고정과 제자리 바운스](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=52-2) |

## 실제 앱 비교

기준 커밋과 변경 커밋에서 각각 `Ayotbi --ui-snapshot <출력 폴더>`를 실행한다. 동일한 데모 곡으로 생성된 `arrangement`, `detail-clip`, `detail-mixer`의 같은 해상도 PNG를 비교한다. 회귀 비교 크기는 1100×620, 1460×760, 2560×1440이다. 변경 후에는 Figma 편곡 프레임과 같은 1440×864 캡처도 생성한다.

한글 본문은 설치된 Noto Sans KR을, 위치·시간·dB 숫자는 IBM Plex Mono를 우선 사용한다. 해당 서체가 없는 환경에서는 각각 시스템 기본 서체와 고정폭 서체를 사용한다.

[공통 컨트롤 #147](https://github.com/whizzkid1452/Ayotbi/pull/147)에서 편곡·믹서의 공통 색과 글꼴을 대조했다. [편곡 셸 #148](https://github.com/whizzkid1452/Ayotbi/pull/148)에서 1.4와 3.1의 재생 줄·위치 표시·저장 상태를 1100×620과 1440×864에서 확인했다.

[프로젝트 시작과 복구 #149](https://github.com/whizzkid1452/Ayotbi/pull/149)에서 1.1과 1.3의 빈 곡·복구 화면을 비교했다. 복구 취소와 다른 곡 열기 실패 시 현재 프로젝트와 저장 파일 보존을 검증했다.

2.1~2.5의 최근 샘플·복합 필터와 드롭 위치를 두 창 크기에서 대조했다. 저장된 검색의 재실행과 클립 배치·Undo를 검증했다. [저장된 검색 상세 설계와 앱 캡처](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-3) · [샘플 탐색과 배치 #150](https://github.com/whizzkid1452/Ayotbi/pull/150)

10.1·10.2·10.4·10.6·10.7의 무손실 출력 설정과 읽기 전용 믹스 파형을 비교했다. 세 포맷의 청취, 최근 프로젝트로 편집 복귀, 잘못된 믹스 해시 거부를 검증했다. [출력과 청취 #151](https://github.com/whizzkid1452/Ayotbi/pull/151)

4.2·4.3·4.7의 단일 클립과 연결된 클립 두 개를 비교했다. 트림 수치 입력과 파형 드래그 결과, 서로 다른 샘플레이트의 페이드 시간, 그룹 Undo를 확인했다. [연결 트림·페이드 상세 설계와 앱 캡처](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-47) · [클립 상세와 폴더 연결 편집 #152](https://github.com/whizzkid1452/Ayotbi/pull/152)

## 제작·협업의 추가 편집 상태

원본 Figma에서 각 상태의 편집 가능한 상세 설계와 같은 상황의 앱 캡처를 나란히 볼 수 있다. Warp는 마커를 입력하는 대화상자도 함께 배치했다. [Figma 비교 페이지](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-2) · [제작 흐름과 PR 구조도](https://app.notion.com/p/40f73b56612a81dca402d49afe0eec7f)

| 계획 | 원본 Figma 상세 화면 | 구현·검증 |
| --- | --- | --- |
| 04 | [샘플 검색 저장·실행](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-3) | [#150](https://github.com/whizzkid1452/Ayotbi/pull/150) |
| 05 | [연결 클립의 트림·페이드](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-47) | [#152](https://github.com/whizzkid1452/Ayotbi/pull/152) |
| 06 | [녹음 정지와 새 테이크 선택](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-296) | [#153](https://github.com/whizzkid1452/Ayotbi/pull/153) |
| 07 | [패드별 WAV 배정·교체](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-560) | [#154](https://github.com/whizzkid1452/Ayotbi/pull/154) |
| 08 | [양옆 박을 고정한 수동 Warp](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-718) | [#155](https://github.com/whizzkid1452/Ayotbi/pull/155) |
| 10 | [키보드로 클립·노트를 편집하고 편곡으로 복귀](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-865) | [#156](https://github.com/whizzkid1452/Ayotbi/pull/156) |
| C1 | [누락 VST3와 영향을 받는 트랙](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-914) | [#157](https://github.com/whizzkid1452/Ayotbi/pull/157) |
| C2 | [정상 트랙 저장과 독립 스템 출력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-946) | [#158](https://github.com/whizzkid1452/Ayotbi/pull/158) |

## 요구사항별 진입점

| 스펙 | 기능 | 앱 진입점 | Figma 대표 상태 |
| --- | --- | --- | --- |
| 1.1 | 프로젝트 생성·열기·저장·최근 목록 | 프로젝트 메뉴 | [프로젝트 메뉴와 최근 프로젝트](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=35-2) |
| 1.2 | 편집 Undo·Redo | 편집 메뉴 | [편곡 · 실행 취소와 다시 실행](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) |
| 1.3 | 자동 저장·중단 후 복구 | 프로젝트 메뉴 | [편집 초안과 중단된 녹음 복구](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=35-2) |
| 1.4 | 편곡 중심 작업 화면 | 편곡 화면 | [편곡 워크스페이스](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) |
| 1.5 | 트랙 선택·클립 선택 | 편곡 화면 | [편곡 · 트랙과 클립 선택](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) |
| 1.6 | 트랙 색상 | 트랙 헤더 → 트랙 색상 | [트랙 색상 변경](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=37-2) |
| 1.7 | 기본 키보드 단축키 | 보기·환경설정 | [단축키 설정과 중복 검증](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=37-2) |
| 1.8 | 사용자 단축키 설정 | 보기·환경설정 | [단축키 설정과 중복 검증](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=37-2) |
| 1.9 | 프로젝트 템플릿 | 프로젝트 메뉴 | [사용자 템플릿 관리](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=35-2) |
| 1.10 | 누락 미디어 재연결 | 프로젝트 열기 → 미디어 재연결 | [누락 미디어 · 원본 연결](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=5-2) |
| 1.11 | 미사용 미디어 정리·프로젝트 패킹 | 프로젝트 → 미디어 관리 | [미사용 WAV 보관과 프로젝트 패킹](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=35-2) |
| 1.12 | 작업 화면 구성 저장 | 보기·환경설정 | [작업 화면 세트 저장과 복원](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=37-2) |
| 2.1 | 로컬 폴더·파일명 검색 | 편곡 화면 | [소리 탐색 · 로컬 폴더와 파일명 검색](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) |
| 2.2 | 즐겨찾기·최근 가져온 파일 | 왼쪽 소리 탐색 | [최근 샘플과 템포·조성 맞춤 미리 듣기](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) |
| 2.3 | 오디오 미리 듣기 | 왼쪽 소리 탐색 | [최근 샘플과 템포·조성 맞춤 미리 듣기](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) |
| 2.4 | 드래그·더블클릭 가져오기 | 왼쪽 소리 탐색 | [선택한 샘플을 편곡에 놓기](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) |
| 2.5 | 태그·복합 필터·저장된 검색 | 왼쪽 소리 탐색 | [태그·BPM·조성 복합 필터](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) |
| 2.6 | BPM·키·소리 유사도 검색 | 왼쪽 소리 탐색 | [태그·BPM·조성 복합 필터](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) |
| 2.7 | 프로젝트 템포·키에 맞춘 미리 듣기 | 왼쪽 소리 탐색 | [최근 샘플과 템포·조성 맞춤 미리 듣기](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=38-2) |
| 3.1 | 재생·정지·녹음·재생 위치 이동 | 편곡 화면 | [재생·정지·녹음과 위치 표시](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) |
| 3.2 | 구간 반복 재생 | 재생 제어·시간맵 눈금 | [루프 범위와 변박 카운트인](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.3 | BPM 수동 입력 | 재생 제어·시간맵 눈금 | [BPM·임의 박자표 직접 입력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.4 | 곡 중간 BPM 변경 | 재생 제어·시간맵 눈금 | [시간맵 변경점 추가·수정·제거](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.5 | 곡 중간 박자표 변경 | 재생 제어·시간맵 눈금 | [시간맵 변경점 추가·수정·제거](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.6 | BPM·박자표 저장·Undo·재열기 | 재생 제어·시간맵 눈금 | [저장한 시간맵 다시 열기와 스냅](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.8 | 메트로놈·카운트인 | 재생 제어·시간맵 눈금 | [루프 범위와 변박 카운트인](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.9 | 마디 눈금·기본 스냅 | 재생 제어·시간맵 눈금 | [저장한 시간맵 다시 열기와 스냅](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.11 | 임의 박자표 | 재생 제어·시간맵 눈금 | [BPM·임의 박자표 직접 입력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 3.14 | 적응형·셋잇단음표 격자 | 재생 제어·시간맵 눈금 | [저장한 시간맵 다시 열기와 스냅](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=39-2) |
| 4.1 | 오디오·MIDI·버스 트랙 관리 | 트랙 헤더·클립 메뉴 | [트랙 추가와 폴더 연결](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.2 | 클립 선택·이동·분할·트림·삭제 | 트랙 헤더·클립 메뉴 | [다중 선택 · 이동과 트림](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.3 | 다중 선택·복사·잘라내기·붙여넣기·복제 | 트랙 헤더·클립 메뉴 | [다중 선택 · 이동과 트림](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.4 | 클립 게인·페이드·크로스페이드 | 클립 선택 → 하단 상세 | [오디오 클립 · 게인과 페이드](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=1-2) |
| 4.5 | 이름 있는 타임라인 마커 | 편곡 → 마커·클립 상세 | [마커 · 구간 이동](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=2-2) |
| 4.6 | 트랙 폴더·그룹·접기 | 트랙 헤더·클립 메뉴 | [트랙 추가와 폴더 연결](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.7 | 연결된 멀티트랙 편집 | 트랙 헤더·클립 메뉴 | [트랙 추가와 폴더 연결](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.8 | 송폼 편집 | 트랙 헤더·클립 메뉴 | [송폼과 전체 트랙 시간 편집](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.9 | 전체 트랙 시간 삽입·삭제 | 트랙 헤더·클립 메뉴 | [송폼과 전체 트랙 시간 편집](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.10 | 클립 통합·별칭·클립 자체 반복 | 트랙 헤더·클립 메뉴 | [클립 반복, 통합 및 원본 설정](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 4.11 | Warp·Flex Time | 오디오 클립 → 하단 클립 상세 → Warp 마커 | [양옆 박을 고정한 마커 편집](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-718) · [수동 Warp #155](https://github.com/whizzkid1452/Ayotbi/pull/155) |
| 4.12 | 피치 보정·포먼트·Varispeed | 트랙 헤더·클립 메뉴 | [클립 반복, 통합 및 원본 설정](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=41-2) |
| 5.1 | 오디오 입력·채널·대상 트랙 선택 | 입력 설정·테이크 레인 | [다중 입력 채널과 펀치 준비](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) |
| 5.2 | 오디오 녹음·프로젝트 등록 | [입력 설정 → 새 클립·테이크 레인](https://github.com/whizzkid1452/Ayotbi/pull/153) | [녹음 정지와 새 테이크 선택](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-296) |
| 5.3 | MIDI 입력·악기 연주·녹음 | MIDI 입력·피아노롤 | [MIDI 입력 선택과 건반·패드 연주](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=44-2) |
| 5.4 | 펀치 인·아웃 | MIDI 입력·피아노롤 | [MIDI 펀치 · 앞뒤 유지와 원본 백업](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=44-2) |
| 5.5 | 여러 트랙 동시 녹음 | 트랙 입력 → 다중 입력 배정 | [다중 입력 채널과 펀치 준비](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) · [오디오·MIDI 동시 녹음](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=93-2) |
| 5.6 | 루프 녹음·자동 테이크 누적 | 입력 설정·테이크 레인 | [루프 패스 누적과 자산 등록 완료](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) |
| 5.7 | 기존 클립의 테이크 그룹 | 입력 설정·테이크 레인 | [테이크 레인과 연결 트랙 컴핑](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) |
| 5.8 | 테이크 구간 선택 컴핑 | 입력 설정·테이크 레인 | [테이크 레인과 연결 트랙 컴핑](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) |
| 5.9 | 스와이프 컴핑·테이크 레인 | 입력 설정·테이크 레인 | [테이크 레인과 연결 트랙 컴핑](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) |
| 5.10 | 여러 트랙 동시 컴핑 | 입력 설정·테이크 레인 | [테이크 레인과 연결 트랙 컴핑](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=42-2) |
| 5.11 | MIDI 입력 퀀타이즈·스텝 녹음·오버덥 | MIDI 입력·피아노롤 | [스텝 입력과 기존 클립 덧녹음](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=44-2) · [외부 건반 스텝 입력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=93-55) |
| 6.1 | 피아노롤 노트 편집 | MIDI 클립 → 피아노롤 | [노트 편집 · 여러 클립 비교와 Fold](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) |
| 6.2 | 기본 노트 퀀타이즈 | 편곡 → 마커·클립 상세 | [피아노롤 · 기본 노트 퀀타이즈](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=2-2) |
| 6.3 | 고급 퀀타이즈·그루브 | MIDI 클립 → 피아노롤 | [퀀타이즈 미리보기와 사용자 그루브](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) |
| 6.4 | CC·피치벤드 | MIDI 클립 → 피아노롤 | [CC와 피치벤드 편집](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) |
| 6.5 | SMF MIDI 파일 입출력 | MIDI 클립 → 피아노롤 | [SMF 가져오기와 저장](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) |
| 6.6 | 여러 클립 동시 피아노롤 편집 | MIDI 클립 → 피아노롤 | [노트 편집 · 여러 클립 비교와 Fold](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) |
| 6.7 | 코드·스케일·키 도구 | MIDI 클립 → 피아노롤 | [노트 편집 · 여러 클립 비교와 Fold](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=43-2) |
| 6.13 | 화면 건반·패드·컴퓨터 키보드 연주 | [MIDI 입력·WAV 패드 배정](https://github.com/whizzkid1452/Ayotbi/pull/154) | [패드별 WAV 배정과 교체](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=81-560) |
| 7.1 | 트랙 음량·팬·뮤트·솔로·활성화 | [하단 믹서·라우팅](https://github.com/whizzkid1452/Ayotbi/pull/168) | [믹서 · 피크와 과부하](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=47-2) |
| 7.2 | 트랙·마스터 출력 미터 | [하단 믹서·라우팅](https://github.com/whizzkid1452/Ayotbi/pull/168) | [믹서 · 피크와 과부하](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=47-2) |
| 7.3 | 버스·센드·Pre/Post Fader | [하단 믹서·라우팅](https://github.com/whizzkid1452/Ayotbi/pull/168) | [버스 · 볼륨 전후 센드](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=47-2) |
| 7.4 | 플러그인 지연 보상·우회 | 하단 장치 탭 | [검사 결과 · 장치 순서와 지연](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=48-2) |
| 7.7 | 사이드체인·멀티아웃 악기 | 하단 장치 → 사이드체인 입력 또는 출력별 목적지 | [VST3 사이드체인 · 멀티아웃](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=47-2) |
| 8.1 | VST3 스캔·삽입·순서·삭제·바이패스 | 하단 장치 탭 | [검사 결과 · 장치 순서와 지연](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=48-2) |
| 8.2 | 플러그인 파라미터·상태 저장·복원 | 하단 장치 탭 | [네이티브 편집기 · 프로젝트 상태 복원](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=48-2) |
| 8.3 | 플러그인 네이티브 편집창 | 하단 장치 탭 | [네이티브 편집기 · 프로젝트 상태 복원](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=48-2) |
| 8.5 | 독립 프리셋·채널 스트립·A/B·Hot Swap | 하단 장치 탭 | [독립 프리셋 · 적용 결과](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=48-2) |
| 8.7 | 기본 Sine 악기 | 하단 장치 탭 | [장치 · 플러그인 체인](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=3-2) |
| 9.1 | 트랙 볼륨·팬·플러그인 파라미터 자동화 | 하단 자동화 탭 | [레인 선택 · 포인트 편집](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=49-2) |
| 9.2 | 자동화 포인트 편집 | 하단 자동화 탭 | [레인 선택 · 포인트 편집](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=49-2) |
| 9.3 | 앱 슬라이더를 이용한 범위 기록 | 하단 자동화 탭 | [앱 슬라이더 기록 · Touch](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=49-2) |
| 9.4 | Read·Touch·Latch·Write 모드 | 하단 자동화 탭 | [앱 슬라이더 기록 · Touch](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=49-2) |
| 9.7 | 외부 컨트롤러·플러그인 GUI 조작 기록 | 하단 자동화 탭 | [VST3 편집창 · 파라미터 기록](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=49-2) |
| 10.1 | 믹스·선택 범위 WAV 출력 | 프로젝트 → 내보내기·청취 | [WAV · 믹스와 스템 옵션](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=50-2) |
| 10.2 | 트랙별 일괄 WAV 출력 | 프로젝트 → 내보내기·청취 | [WAV · 믹스와 스템 옵션](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=50-2) |
| 10.4 | 렌더 패키지·읽기 전용 청취 | 프로젝트 → 내보내기·청취 | [렌더 검증 · 오디오 해시 불일치](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=50-2) |
| 10.6 | 지정한 길이만큼 잔향 출력·노멀라이즈·디더 | 프로젝트 → 내보내기·청취 | [WAV · 믹스와 스템 옵션](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=50-2) |
| 10.7 | AIFF·FLAC·MP3·AAC 출력 | 프로젝트 → 내보내기·청취 | [AIFF·FLAC · PCM 출력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=50-2) |
| 10.8 | Freeze·Unfreeze | 트랙 메뉴 → 트랙 고정·바운스 | [Freeze · 고정 WAV와 믹서](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=52-2) |
| 10.9 | Bounce In Place·그룹 바운스 | 트랙 메뉴 → 트랙 고정·바운스 | [Bounce In Place · 폴더 바운스 결과](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=52-2) |
| 11.1 | 음악 객체 변경 목록·저장 스냅샷 커밋 | 왼쪽 소스 제어 | [소스 제어 · 변경과 이력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=4-2) |
| 11.2 | 커밋 그래프·브랜치 탐색 | 소스 제어 → 변경·그래프 | [브랜치 선택과 커밋 그래프](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=45-2) |
| 11.3 | 변경 비교 편집기·Quick Diff | 소스 제어 → 변경·그래프 | [편곡에서 보는 Quick Diff](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=45-2) |
| 11.4 | 변경 취소 | 소스 제어 → 변경·그래프 | [선택한 변경 취소와 실행 취소](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=45-2) |
| 11.5 | 3방향 병합·충돌 선택 | 소스 제어 → 변경·그래프 | [충돌 해결 후 병합 커밋](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=45-2) |
| 11.6 | 원격 Fetch·Push·Pull | 소스 제어 → 원격 동기화 | [Fetch·Pull·Push 진입](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=40-2) |
| 11.7 | 원격 동기화 상태·작업 출력 | 소스 제어 → 원격 동기화 | [동기화 실패와 Git 출력](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=40-2) |
| 11.8 | GitHub PR 조회·초안 생성 | 소스 제어 → GitHub PR | [GitHub PR 목록과 초안 생성](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=46-2) |
| 11.9 | GitHub 리뷰 전체 작업 | 소스 제어 → GitHub PR | [GitHub PR 목록과 초안 생성](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=46-2) |
| 11.10 | 협업 계정·권한·비공개 프로젝트 | 협업 → 계정·프로젝트 | [로그인·비공개 프로젝트·멤버 권한](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=40-2) |
| 11.11 | 제품 PR·댓글·커밋별 WAV A/B | 협업 → 리뷰 | [고정 커밋 댓글과 WAV A/B 청취](https://www.figma.com/design/1CDTOFUkgc27FzQd769D2L?node-id=46-2) |
