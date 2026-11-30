# 협업 계정과 데스크톱 로그인

웹과 데스크톱은 Go 서비스의 계정과 프로젝트 멤버십을 함께 사용한다. PostgreSQL이 초대 사용 여부, 현재 역할, 세션의 만료·해제를 관리한다. 처음 등록할 운영자는 배포 설정의 검증된 이메일로 한 번 등록한다. 운영자도 프로젝트를 열려면 해당 멤버십이 필요하다.

## 로컬 실행

Go 1.25와 PostgreSQL 14 이상, 등록한 OIDC 클라이언트가 필요하다. 운영에서는 신뢰할 수 있는 TLS 프록시 뒤에 Go를 루프백으로 연결하고 외부 주소와 동일한 출처에서 웹을 제공한다. 프록시에서 쿼리 문자열, 쿠키, 인증 헤더를 접근 로그에 기록하지 않는다.

| 환경 변수 | 값 |
| --- | --- |
| `AYOTBI_DATABASE_URL` | 서비스 전용 PostgreSQL 연결 문자열 |
| `AYOTBI_ORIGIN` | 브라우저에서 접근하는 HTTPS 출처. 끝 슬래시 제외 |
| `AYOTBI_OIDC_ISSUER` | 이메일 검증 클레임을 제공하는 OIDC 발급자 |
| `AYOTBI_OIDC_CLIENT_ID`, `AYOTBI_OIDC_CLIENT_SECRET` | 서버에 등록한 비밀 클라이언트 값 |
| `AYOTBI_BOOTSTRAP_EMAIL` | 첫 운영자의 검증된 이메일. 등록 후 제거 가능 |
| `AYOTBI_LISTEN` | 기본값 `127.0.0.1:8080` |
| `AYOTBI_PROJECT_TOOL` | 서버에 설치한 헤드리스 `ayotbi-project` 절대 경로 |
| `AYOTBI_ALLOW_LOOPBACK_HTTP` | 격리 테스트에서만 `1` 사용. HTTP 호스트를 `127.0.0.1`로 제한 |

OIDC 클라이언트의 콜백 주소는 `AYOTBI_ORIGIN`에 `/v1/auth/callback`을 붙인다. 환경 변수를 주입한 뒤 `services/collaboration`에서 `go run ./cmd/ayotbi-collaboration`을 실행한다. 시작 시 임베드한 마이그레이션을 적용한다. `GET /healthz`는 PostgreSQL 연결을 검사한다.

## 계정과 권한

1. 운영자 또는 초대 가입자가 로그인한 뒤 프로젝트를 생성하면 해당 프로젝트의 소유자가 된다.
2. 소유자가 이메일과 역할을 지정해 발급한 초대 링크를 해당 사용자에게 전달한다. 초대는 7일 안에 한 번 사용 가능하다. 수락에는 OIDC에서 확인한 이메일이 필요하다.
3. 이메일이 같더라도 발급자와 외부 식별자가 다르면 기존 계정에 연결하지 않는다. 기존 멤버가 별도 초대를 수락하면 현재 역할을 유지한다.
4. 멤버십은 소유자, 편집자, 리뷰어로 구분한다. 변경·제거 요청은 프로젝트 행 잠금 안에서 권한과 마지막 소유자 여부를 다시 확인한다.

| 경로 | 처리 |
| --- | --- |
| `GET /v1/auth/login`, `GET /v1/auth/callback` | OIDC 시작·콜백. 초대 토큰은 선택 입력. 웹 로그인 성공 시 세션 쿠키 발급 |
| `GET /v1/native/authorize`, `POST /v1/native/token` | 시스템 브라우저 로그인, 코드 교환. 반환은 네이티브 Bearer 토큰 |
| `POST /v1/assistant/interpret` | 네이티브 세션으로 Qwen에 편집 문장을 전달. 서비스·계정별 일일 요청 한도 적용 |
| `GET /v1/me`, `POST /v1/auth/logout` | 본인과 세션 종류 확인, 서버 세션 해제 |
| `GET/POST /v1/projects` | 참여 프로젝트 조회, 제목으로 생성 |
| `GET /v1/projects/{id}/members` | 프로젝트의 멤버 조회 |
| `PATCH/DELETE /v1/projects/{id}/members/{account}` | 소유자만 역할 변경·제거 |
| `POST /v1/projects/{id}/invitations`, `DELETE /v1/projects/{id}/invitations/{invite}` | 소유자만 초대 발급·철회. 링크 원문은 발급 응답에서만 반환 |

웹 세션은 HTTPS에서 Secure·HttpOnly·SameSite=Lax인 호스트 전용 쿠키를 쓴다. 쿠키를 쓰는 변경 요청의 Origin은 배포 출처와 같아야 한다. 세션·초대·일회용 코드의 원문은 PostgreSQL에 저장하지 않는다. 역할은 세션에 복제하지 않고 요청마다 멤버십에서 조회한다.

`AYOTBI_QWEN_OPEN_SIGNUP=1`을 설정하면 Qwen이 구성된 서버에서 데스크톱 OIDC 로그인으로 신규 계정을 만들 수 있다. 일반 계정에는 기존 프로젝트 멤버십이나 운영자 권한을 부여하지 않는다. 설정과 배포 절차는 [릴리스 Mac 인수인계](qwen-release-mac-handoff.md)를 따른다.

## 데스크톱

`소스 제어 → 커밋… → 협업 계정`에서 서버 출처를 입력한다. 첫 로그인에 초대가 필요하면 발급받은 링크의 `invite` 값을 초대 코드에 넣는다. 브라우저 로그인 후 앱에서 이메일과 프로젝트별 역할을 표시한다. 동일한 출처에 저장한 세션은 `세션 확인`으로 다시 읽는다.

앱이 임의 루프백 포트와 PKCE 검증값을 생성한다. 콜백은 해당 포트의 지정 경로와 요청 상태를 검사하고, 서버는 코드·주소·검증값이 모두 일치할 때만 한 번 교환한다. 코드 유효 기간은 1분, 세션 유효 기간은 최대 30일이다. 토큰은 출처 단위로 macOS 키체인 또는 Windows 자격 증명 관리자에 저장한다. [네이티브 앱 OAuth](https://www.rfc-editor.org/rfc/rfc8252), [PKCE](https://www.rfc-editor.org/rfc/rfc7636).

## 헤드리스 실행

Go가 신뢰하는 실행 파일 경로에만 `validate`, `music-diff`, `merge`를 전달한다. 요청 데이터는 전용 임시 디렉터리에 제한된 크기의 파일로 작성한다. 정해진 인수, 실행 시간, 응답 크기, 종료 상태와 JSON 응답을 검사한다. 서비스 내부 결과에는 프로토콜 버전 1과 모델 검사 결과를 담는다.

## 확인한 범위

별도 PostgreSQL 14와 서명된 테스트 OIDC 발급자로 초대 및 로그인, 잘못된 브라우저 상태, 검증되지 않은 이메일, 코드 재사용, 실시간 역할 변경·제거, 로그아웃을 검사했다. 실제 C++ 헤드리스 실행 파일로 문서 검증·비교·병합을 호출했다. macOS에서 협업 계정 창과 입력 오류를 확인했다. 운영 OIDC·HTTPS와 운영체제 자격 증명 재사용은 [검증 투두](validation-todo.md)에 남겼다.
