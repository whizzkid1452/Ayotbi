# 프로젝트 편집 API

`project/Editor.h`는 오디오 장치에 의존하지 않는 제어 스레드용 C++20 API다. 유효한 `Project`와 활성화마다 새로 발급한 `generation`으로 `Editor`를 만든다. 같은 인스턴스를 여러 스레드에서 동시에 호출하거나 오디오 콜백에서 호출하지 않는다.

## 명령 묶음과 검증

```cpp
Editor editor(project, "activation-unique-id");
EditRequest request {
    "request-unique-id", "activation-unique-id", 0,
    Apply { {
        Put<Track> { "vocal", Track { "보컬" } },
        SetTrackOrder { { "vocal" } },
        Put<Route> { "vocal-output", Route { "vocal" } }
    } },
    1
};
auto result = editor.execute(request);
```

이 예시는 빈 프로젝트에 트랙·순서·출력을 한 번에 추가한다. 각 명령 뒤의 임시 상태는 불완전할 수 있다. 최종 후보의 참조·범위·JSON 직렬화 가능성을 검증한 다음 활성 상태를 교체한다. 중간 명령 실패나 최종 검증 실패 시 모델·revision·Undo 이력을 변경하지 않는다. 오류에는 코드와 명령 인덱스 또는 모델 경로가 포함된다.

- `Put<T>`는 기본적으로 생성이다. 기존 객체 갱신은 `PutMode::replace`를 명시한다. 생성 시 중복 ID, 갱신·삭제 시 없는 ID를 거절한다.
- 트랙, 자산, 오디오 클립, 패턴, MIDI 클립, 플러그인, 라우트, 오토메이션 레인을 지원한다. 노트·오토메이션 포인트는 소속 패턴·레인의 값을 교체한다.
- 삭제는 참조 객체를 자동으로 지우지 않는다. 호출자가 같은 트랜잭션에 필요한 삭제·연결 변경을 포함한다.
- 프로젝트 설정·트랙 순서·템포와 박자 맵 변경은 별도 타입을 사용한다. 프로젝트 ID와 스키마 버전은 편집 명령으로 바꾸지 않는다.
- 한 요청은 최대 4,096개 명령이다. 결과의 `changedPaths`는 정렬된 객체·설정 경로다. 속성별 음악 diff는 별도 계층에서 제공한다.

`execute(request, prepare)`의 선택적 `SnapshotValidator`는 실제로 바뀐 후보와 새 revision을 최종 반영 전에 받는다. [프로젝트 세션](project-session.md)은 여기서 실행 엔진을 준비한다. 오류를 반환하면 모델·revision·Undo를 변경하지 않으며 그 실패도 요청 원장에 기록한다. 이미 처리한 요청이나 변경 없는 요청은 준비 콜백을 다시 호출하지 않는다. 콜백은 편집 API에 재진입하지 않아야 하며 세션이 이 진입을 제어한다.

## revision과 요청 재시도

실제 변경에 성공할 때마다 revision이 1 증가한다. Undo·Redo도 새 revision을 만든다. 내용이 바뀌지 않는 요청은 성공하되 revision·Undo·Redo를 유지한다.

`baseRevision`이 현재 revision과 다르면 거절한다. 단, 이미 처리한 `requestId`와 같은 내용의 재전송은 당시 결과를 그대로 반환한다. 따라서 재전송 결과의 revision은 현재보다 작을 수 있다. 호출자는 반환값만으로 현재 상태를 덮어쓰지 않고 `snapshot()`으로 확인한다. 같은 ID에 다른 내용이나 다른 기준 revision을 보내면 `request_id_conflict`다.

요청 원장의 비교에는 명령 순서, 타입, 값, 버전, 기준 revision을 포함한다. 부동소수점은 비트로 비교해 NaN·Infinity가 모두 JSON null로 취급되는 충돌을 피한다. 유효한 요청 봉투의 처리 결과는 성공·실패 모두 보관한다. 잘못된 요청 ID·세대·버전·UTF-8과 명령 개수 초과는 원장에 넣지 않는다.

원장은 기본 4,096개이며 생성자에서 조정할 수 있다. 오래된 결과를 조용히 버리지 않는다. 가득 차면 기존 재시도는 계속 허용하고 새 요청을 `request_capacity`로 거절한다. 새 세대 활성화 전에 저장·미완료 요청 정리가 필요하다. 현재 원장은 메모리에만 있으며 프로세스 재시작을 넘는 중복 방지는 후속 저장·세션 계층의 범위다.

## Undo와 자산 수명

한 트랜잭션은 Undo 한 단계다. 전체 불변 모델 스냅샷을 보관하므로 실제 변경 전후 값과 ID를 복원한다. Undo 후 새 변경을 적용하면 Redo를 버린다. 기본 보관량은 128개 변경이며 생성자에서 조정한다.

`snapshot()`은 `shared_ptr<const Project>`와 세대·revision을 반환한다. 이후 편집으로 기존 스냅샷을 바꾸지 않는다. `referencedContent()`는 현재 모델과 보관한 Undo·Redo가 참조하는 자산·플러그인 상태 해시의 합집합이다. 자산 정리 계층은 여기에 저장·렌더 등 외부 작업이 보유한 스냅샷의 참조도 합쳐야 한다.

모델 전체 복사는 제어 스레드의 초기 구현이다. 대형 프로젝트의 편집 비용은 아직 측정하지 않았다. 실시간 오디오 반영·UI 드래그 묶음·요청 원장의 디스크 영속화는 이 API의 구현 완료 범위에 포함하지 않는다.
