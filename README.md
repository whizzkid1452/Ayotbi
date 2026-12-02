# Ayotbi

C++20·JUCE 기반 데스크톱 DAW와 Git 협업 프로젝트.

현재 오디오·MIDI 녹음, 파형·타임라인·클립 편집, 피아노롤·노트 편집, 믹서·라우팅·오토메이션, 플러그인 지연 보상·우회, 자동 저장·복구를 구현했다. 타임라인에서 곡 중간의 BPM과 3/4·4/4·6/8 박자표를 편집할 수 있다. 전체 곡이나 눈금 위쪽에서 선택한 루프를 [WAV로 내보낼 수 있다](docs/wav-export.md). 곡을 Git·LFS 버전으로 기록할 수 있다. 브랜치마다 미커밋 작업을 보존하고 두 버전을 음악 객체와 속성으로 비교한다. 왼쪽 소스 제어에서 Git 그래프와 동기화·제품 PR을 열고, 웹에서 고정 커밋의 음악 변경·댓글·WAV A/B를 확인할 수 있다. 단계별 PR과 실장치 검증 상태는 [구현 진행 기록](docs/implementation-progress.md)에 구분한다.

```sh
cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
```

플랫폼별 준비와 실행은 [빌드 안내](docs/building.md), 설치 파일은 [출시 패키징](docs/release-packaging.md)을 참고한다.

[협업 계정](docs/collaboration-identity.md), [AI 커밋 메시지와 웹 리뷰](docs/collaboration-review-ui.md), [백업과 복원](docs/collaboration-operations.md)은 협업 작업과 서버 운영을 설명한다.

데스크톱 사용 방법과 데모 실행은 [오디오 타임라인](docs/audio-timeline.md), 기본 키와 사용자 지정 방법은 [Logic Pro 기준 단축키](docs/logic-key-commands.md)를 참고한다.

클립 이동, 분할, 트림, 페이드, 피크 정규화, 내용 이동과 Undo 기준은 [오디오 클립 편집](docs/audio-clip-editing.md)을 참고한다.

입력·녹음·지연 보정·중단 WAV 복구는 [오디오 녹음](docs/audio-recording.md)을 참고한다.

곡의 데이터 구조·단위·정규화 규칙은 [프로젝트 형식](docs/project-format.md)에 정리한다.

편집 API와 재시도·Undo 계약은 [프로젝트 편집 API](docs/project-editor.md)를 참고한다.

편집·Undo·프로젝트 열기를 엔진과 함께 반영하는 경로는 [프로젝트 세션](docs/project-session.md), 남은 단계와 PR 상태는 [구현 진행 기록](docs/implementation-progress.md)을 참고한다.

파일 저장 순서와 복구 조건은 [프로젝트 저장과 복구](docs/project-storage.md)를 참고한다.

같은 편집 시점의 플러그인 상태 수집·저장은 [플러그인 스냅샷](docs/plugin-snapshots.md)을 참고한다.

미디 입력·기본 악기·녹음은 [미디 녹음 안내](docs/midi-recording.md)를 참고한다.

노트 생성·이동·길이·벨로시티와 퀀타이즈는 [피아노롤 안내](docs/piano-roll.md)를 참고한다.

실시간 볼륨·팬·음소거·솔로와 미터는 [믹서 안내](docs/mixer.md)를 참고한다.

버스 생성·출력·볼륨 전후 센드와 트랙 삭제는 [라우팅 안내](docs/routing.md)를 참고한다.

트랙·플러그인 오토메이션의 포인트 편집·범위 교체·기록은 [오토메이션 안내](docs/automation.md)를 참고한다.

효과 연결·우회·지연 보고와 입력 중 지연 변경 정책은 [플러그인 지연 안내](docs/plugin-latency.md)를 참고한다.

자동 저장 후보·미완료 MIDI·오토메이션·캐시 정리는 [자동 저장·복구 안내](docs/auto-recovery.md)를 참고한다.

후속 실장치·출시 검증은 [검증 투두](docs/validation-todo.md)에 기록한다.

화면 없는 문서 검증·비교·병합은 [프로젝트 도구](docs/project-tools.md)를 참고한다.

저장본의 [Git 버전 기록](docs/local-version-history.md), [브랜치별 작업 공간](docs/project-branches.md), [음악 객체 비교](docs/music-diff.md), [커밋 비교와 병합 화면](docs/local-merge-workflow.md)을 참고한다.

Tracktion 장치 연결과 처리 시간 측정은 [오디오 진단 도구](docs/audio-probe.md)로 수행한다. 입력 장치를 명시하지 않으면 마이크를 열지 않는다.

별도 프로세스의 VST3·AU 검증은 [플러그인 진단](docs/plugin-probe.md)을 참고한다.

자체 모델과 Tracktion 연결 시험 및 남은 채택 조건은 [엔진 검증 기록](docs/engine-adoption.md)을 참고한다.
