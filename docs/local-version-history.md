# 저장 스냅샷의 Git·LFS 버전 기록

곡 하나의 `project.json`과 연결 음원·플러그인 상태를 한 Git 커밋으로 기록한다. 자동 저장과 Undo는 별개이며, Git 커밋은 명시적으로 저장한 편집 시점을 공유 가능한 이력으로 만드는 동작이다. 로컬 버전·이력 화면과 화면 없는 `ayotbi-version` 명령은 같은 구현을 사용한다.

## 사용 순서와 도구

1. **버전·이력**에서 **프로젝트 저장**을 누른다. 저장하지 않은 편집과 진행 중 입력이 있으면 버전 기록을 막는다.
2. **버전 저장소 초기화**를 누른다. 해당 곡의 `.git`만 만들고 프로젝트별 LFS 설정과 공식 pre-push 훅을 설치한다. 사용자 전체의 Git 설정은 바꾸지 않는다.
3. 작성자 이름·이메일과 메시지를 입력해 **저장 버전 기록**을 누른다. 완료한 커밋의 식별자·부모·작성자·본문을 이력에서 확인한다.

Git과 Git LFS 실행 파일이 필요하다. 경로는 PATH와 운영체제의 일반 설치 경로에서 찾고 실제 버전 응답을 확인한다. 이 Mac의 구현 확인 환경은 Apple Git 2.39.5와 Homebrew의 Git LFS 3.8.1이다. `git lfs install`을 사용자 전체에 실행할 필요는 없다. Git·LFS 실행 파일 경로를 지정하는 코어 API도 제공한다.

LFS 객체의 사전 검사에는 설치한 LFS의 `fsck --objects --dry-run` 기능을 사용한다. 지원하지 않는 도구는 커밋 공개 전에 오류를 반환한다. 원격 업로드·인증·clone 등록은 후속 동기화 단계의 범위다.

브랜치 생성과 미커밋 초안을 보존하는 전환은 **브랜치·작업 공간**에서 수행한다. 공간별 파일·색인·실행 후보·재개 규칙은 [브랜치 작업 공간](project-branches.md)을 참고한다.

**비교·병합**에서 과거 커밋을 비교하고 두 부모의 검증한 결과를 새 브랜치로 기록할 수 있다. 사용 순서와 안전 경계는 [커밋 비교와 병합](local-merge-workflow.md)을 참고한다.

## 책임과 상태 흐름

화면은 작성자·메시지와 이력을 보여주고, 컨트롤러는 저장 여부·작업 수명·편집 잠금을 맡는다. `ProjectStore`의 저장 파일과 불변 자산이 커밋 원본이다. Git 어댑터는 그 원본을 별도 작업 후보와 임시 색인에 복사한다. 실행 어댑터가 셸을 거치지 않고 공식 Git·LFS를 실행한다.

Git 참조가 공개한 이력의 기준이고, 편집 모델·Undo와 `.local` 복구 데이터는 각자의 수명을 유지한다. 실행 프로세스와 브랜치 갱신 경계를 분리해 일관된 스냅샷만 공개하는 흐름을 나타냈다.

```mermaid
flowchart LR
    subgraph Desktop[편집 프로세스]
        UI[버전·이력 화면] ==> Controller[저장 확인·편집 잠금]
        Controller --> Editor[편집 모델·Undo]
        Controller ==> Adapter[입출력 스레드의 Git 어댑터]
    end
    Store[저장 문서·불변 자산] ==> Candidate[스냅샷 후보·임시 색인]
    Adapter ==> Candidate
    Candidate ==> Process[공식 Git·LFS 프로세스]
    Process ==> Objects[커밋·LFS 객체 검사]
    Objects ==> Ref[이전 식별자를 비교해 브랜치 갱신]
    Ref -.->|이력 조회| UI
```

## 커밋 계약

- 저장 문서의 SHA-256, 브랜치 이름과 이전 커밋을 요청에 고정한다. 저장 파일이나 Git 참조가 바뀌면 현재 원본과 경쟁 작업을 보존하고 요청을 거절한다.
- `ProjectStore`와 같은 프로젝트 쓰기 잠금을 사용한다. 플러그인은 전체 상태가 있는 저장본만 기록한다. 복사한 각 바이너리의 SHA-256도 다시 확인한다.
- 후보에는 정규화한 `project.json`, 앱의 `.gitattributes`·`.gitignore`, 모델에 등록된 음원·플러그인 상태만 넣는다. 기존 색인의 임시 변경이나 임의의 다른 파일을 섞지 않는다.
- 음원·상태의 포인터가 원본 해시·크기와 일치하는지 확인한다. LFS의 공식 규칙대로 0바이트 파일은 빈 Git blob도 허용한다. 새 커밋이 참조하는 실제 LFS 객체도 읽기 전용 검사로 확인한 뒤 브랜치를 갱신한다.
- `.local`의 녹음 원본·자동 저장 DB·복구·파형·작업 후보는 커밋에 넣지 않는다. 자산 저장소에서 모델에 남지 않은 파일도 삭제하지 않으며 Git의 기본 추가 대상에서 제외한다.
- 커밋은 `write-tree`와 `commit-tree`로 만들고 `update-ref <branch> <new> <expected-old>`로 공개한다. 실패한 후보 객체가 Git 안에 남을 수 있지만 브랜치의 완료 이력으로 취급하지 않는다.
- 같은 저장 상태도 사용자가 다시 기록하면 새 메시지·부모를 가진 체크포인트가 된다. 내용의 변경 여부는 소스 해시와 후속 음악 diff로 구분한다.

Git 프로세스에는 저장소와 작업 폴더를 절대 경로로 명시한다. 상위 소스 저장소를 우연히 찾는 Git 탐색을 사용하지 않는다. 물려받은 `GIT_*` 환경변수와 사용자 전체 설정은 해당 자식 프로세스에서만 분리하고, 필터·문자 인코딩·훅 실행 정책을 명시한다. 실제 사용자 환경변수·계정·서명 설정을 수정하지 않는다. 작성자도 요청에서 명시한 값을 해당 커밋에만 적용한다.

실행 어댑터는 표준 출력·오류를 합해 기본 4MiB까지 수집한다. 제한 초과·취소·시간 초과에는 소유한 프로세스 그룹을 종료하며 Windows에서는 Job Object를 사용한다. Git 명령별 제한 시간은 60초이고 파일 복사 구간에서는 청크마다 취소를 확인한다. 이 값을 프로젝트 전체 처리 시간 보장으로 해석하지 않는다.

## 기존 파일·색인과 실패 처리

초기화는 완성한 임시 저장소를 `.git`으로 옮긴다. 이미 있는 Git 저장소는 앱 프로젝트 식별자가 맞는지 확인한다. 관리되지 않은 저장소나 다른 `.gitattributes`·`.gitignore`가 있으면 원본을 유지하고 오류를 반환한다. 프로젝트 이동 후에도 동작하도록 임시 절대 작업 폴더 설정은 공개 전에 제거한다.

커밋을 공개한 뒤 기존 Git 색인이 이전 이력과 같고 처리 중 바뀌지 않았다면 새 스냅샷의 색인으로 맞춘다. 다른 도구가 임시 저장한 변경·잠금이 있으면 색인을 그대로 유지하고 **커밋 성공과 색인 확인 필요를 함께** 표시한다. 색인 반영 실패를 커밋 실패로 보고하지 않으며, 기록한 커밋을 되돌리거나 같은 요청을 자동 재시도하지 않는다.

강제 종료 시 Git의 표준 `index.lock`이 남을 수 있다. 소유를 확인할 수 없는 잠금을 자동 삭제하지 않는다. 이력 조회로 커밋 공개 여부를 먼저 확인하고 Git을 사용하는 다른 프로세스가 없다는 조건에서 표준 Git 잠금 복구 절차를 적용해야 한다. 전원 차단·저장소 복원은 [후속 검증](validation-todo.md)에 구분한다.

## 화면 없는 도구

```sh
ayotbi-version tools
ayotbi-version init /absolute/song
ayotbi-version status /absolute/song
ayotbi-version log /absolute/song
ayotbi-version commit /absolute/song /absolute/request.json
```

커밋 요청 JSON의 `expectedDocumentHash`는 `ProjectStore.load`가 반환한 실제 저장 문서의 SHA-256이다. `sourceHash` 응답은 커밋에 넣은 정규화 JSON의 SHA-256이다. 공백만 다른 외부 JSON에서는 두 값이 다를 수 있다.

```json
{
  "expectedDocumentHash": "저장 문서의 SHA-256",
  "branch": "main",
  "expectedHead": null,
  "author": { "name": "작성자", "email": "author@example.com" },
  "message": "첫 저장 버전"
}
```

첫 커밋 이후에는 `expectedHead`에 직전에 확인한 커밋 식별자를 넣는다. 명령 응답은 버전 1의 JSON이며 커밋 결과에는 `indexSynchronized`와 별도 안내도 포함한다. 원격 서비스가 이 도구를 호출할 때에는 별도의 인증·권한 검증이 필요하며 파일 경로 접근 권한 자체를 사용자 인증으로 취급하면 안 된다.

설계 근거는 [Git commit-tree](https://git-scm.com/docs/git-commit-tree), [Git update-ref](https://git-scm.com/docs/git-update-ref), [공식 LFS 설치 문서](https://github.com/git-lfs/git-lfs/blob/main/docs/man/git-lfs-install.adoc)다. 구현은 [Git 저장소](../src/version/GitRepository.cpp), [프로세스 실행](../src/process/Command.cpp), [화면 연결](../src/desktop/VersionController.cpp)에 있다.
