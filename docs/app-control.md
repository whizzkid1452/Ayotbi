# 실행 중인 Ayotbi를 CLI로 제어하기

`ayotbi-control`은 실행 중인 데스크톱 앱의 프로젝트를 조회하고 편집합니다. 앱과 CLI는 같은 편집 세션과 Undo 이력을 사용합니다.

## 앱과 연결하기

macOS에서 `cmake --preset macos-debug`와 `cmake --build --preset macos-debug`로 빌드합니다. 앱을 `--control`로 실행하면 해당 실행에 한해 로컬 CLI 연결이 열립니다.

```sh
build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app/Contents/MacOS/Ayotbi --control --demo
```

다른 터미널에서 아래 명령을 실행합니다. 세션이 여럿이면 명령 앞에 `--session INSTANCE_ID`를 추가합니다.

```sh
build/macos-debug/ayotbi-control sessions
build/macos-debug/ayotbi-control commands
build/macos-debug/ayotbi-control query tracks
```

`query tracks`의 `data`에서 트랙 ID를 확인합니다. `workspace.select_track`을 실행하면 편곡 화면에서 그 트랙이 선택됩니다. 이미 선택한 트랙의 ID는 `query summary`의 `selectedTrackId`에서 확인할 수 있습니다.

```sh
build/macos-debug/ayotbi-control call workspace.select_track --track-id TRACK_ID
build/macos-debug/ayotbi-control call track.set_gain --track-id TRACK_ID --gain-db -6
build/macos-debug/ayotbi-control undo
```

## 하나의 편집으로 적용하기

`commands`에서 인자 이름과 타입을 확인합니다. 틱과 리비전은 십진 문자열을 사용합니다. 명령을 여럿 묶으려면 `query summary`의 `generation`과 `revision`으로 요청을 구성합니다.

| 필드 | 값 |
| --- | --- |
| `generation` | 조회한 프로젝트 세대 |
| `baseRevision` | 조회한 `revision` |
| `commandVersion` | 조회한 명령 버전 |
| `requestId` | 편집 요청마다 새로 만든 ID |
| `commands` | 각 항목이 `name`과 `args`를 가진 배열 |

`preview --file REQUEST.json`은 변경 경로와 전후 값, 적용에 사용할 `prepared` 객체를 출력합니다. 그 객체를 JSON 파일에 저장해 `apply --file PREPARED.json`으로 적용합니다. 묶음은 한 번에 Undo할 수 있습니다. 이미 적용한 티켓을 다시 보낼 때는 같은 결과가 반환됩니다. 응답을 받지 못했다면 `result GENERATION REQUEST_ID`로 확인합니다. 곡이나 리비전이 바뀌면 최신 상태에서 미리보기부터 진행합니다.

브리지에서 `edit.preview`의 `prepare`를 `false`로 보내면 미리보기만 계산하고 적용 티켓을 보관하지 않습니다. 한국어 요청에는 [어엿비 편집 보조 CLI](../tools/ai-edit/README.md)를 사용할 수 있습니다.

연결 정보는 계정별 앱 데이터 폴더의 `Ayotbi/Control`에 기록됩니다. 앱이 닫히면 연결 정보가 지워집니다. 로컬 통합 테스트에서는 `AYOTBI_CONTROL_DIR`에 별도의 절대 경로를 지정할 수 있습니다.

`ctest --preset macos-debug -R '^desktop-control$'`은 별도 데모 프로젝트에서 트랙 선택, -6 dB 편집, Undo/Redo, 적용 요청 재전송과 오래된 미리보기 거절을 검증합니다.
