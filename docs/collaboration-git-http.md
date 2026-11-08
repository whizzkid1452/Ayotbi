# 협업 Git Smart HTTP

Go 서비스는 인증된 Git 요청을 프로젝트별 bare 저장소에 전달한다. 저장소 주소는 `{AYOTBI_ORIGIN}/git/{project_id}.git`이다. 저장소 이름에는 PostgreSQL 프로젝트 UUID만 사용한다.

## 활성화

[협업 계정](collaboration-identity.md)의 서버 설정에 아래 항목을 함께 넣는다. Git 실행 파일과 같은 설치본의 `git-http-backend`가 필요하다. Git 저장 경로는 서비스 계정만 접근하는 디렉터리여야 한다.

| 환경 변수 | 값 |
| --- | --- |
| `AYOTBI_GIT_EXECUTABLE` | 서버 Git 실행 파일의 절대 경로 |
| `AYOTBI_GIT_ROOT` | 프로젝트별 bare 저장소의 절대 경로 |

기존 네이티브 세션을 HTTPS Basic 인증의 비밀번호로 사용한다. 사용자 이름은 `ayotbi`다. 원격 주소에는 사용자 이름이나 토큰을 넣지 않는다. API 클라이언트는 같은 네이티브 Bearer 토큰을 사용할 수 있다.

| 요청 | 허용 역할 |
| --- | --- |
| `info/refs?service=git-upload-pack`, `POST git-upload-pack` | 리뷰어, 편집자, 소유자 |
| `info/refs?service=git-receive-pack`, `POST git-receive-pack` | 편집자, 소유자 |

Go는 허용된 Smart HTTP 작업만 Git에 전달한다. 프로젝트 밖 계정에는 404, 쓰기 권한 없는 멤버에는 403을 반환한다. 쿠키 인증과 파일 직접 조회는 거절한다. 수신 본문은 임시 파일로 제한해 불완전한 요청의 실행을 막고, 전달 직전 세션과 쓰기 권한을 다시 확인한다. Git 실행 프로세스에는 요청에 필요한 CGI 값과 계정 ID만 전달한다. [Git HTTP 백엔드](https://git-scm.com/docs/git-http-backend).

빈 저장소는 최초 허용된 요청에서 생성한다. 별도 디렉터리에서 Git 초기화와 로컬 설정을 마친 뒤 프로젝트 이름으로 옮긴다. 기본 브랜치는 `main`, 객체 형식은 SHA-1이다. Git 객체 구조 검사와 비 fast-forward 수신 차단을 켠다. 브랜치 갱신에는 [수신 검증 정책](collaboration-receive-policy.md)을 적용한다.

## 확인

격리 PostgreSQL과 실제 Git으로 복제, 쓰기, 읽기 전용 가져오기, 청크 전송 수신, 권한 제거, 프로젝트 간 분리, 직접 파일 조회 차단을 확인했다. 운영 HTTPS 프록시의 인증 헤더 전달과 큰 팩 제한은 [검증 투두](validation-todo.md)에 남겼다.
