# 어엿비 Qwen 배포와 기존 Mac 서명 인수인계

일반 사용자가 macOS 앱을 설치하고 로그인하면 **Auto (Qwen)**으로 곡 편집을 미리 볼 수 있도록 서버와 설치본을 배포한다. macOS 14 이상과 Apple Silicon을 대상으로 한다. 고객 Mac에는 Node.js, Qwen 모델, DashScope API 키를 별도로 설정할 필요가 없다.

기존 운영 호스트에 Go 서비스를 배포한 뒤, 배포용 Mac에서 공증된 DMG를 만들고 설치본으로 실제 DashScope 호출을 확인한다. 그다음 공개 DMG와 Sparkle 피드를 순서대로 게시하고 `0.1.3` 설치본에서 업데이트를 검증한다.

## 배포용 Mac에서 시작하기

0.1.4 후보는 번들 Node.js와 테스트 로그인 세션을 사용해 Go 서비스에 연결하는 경로를 로컬에서 검증했다. 편집 미리보기, 적용, 실행 취소가 통과했다. 운영 호스트, 실제 Model Studio 계정, 배포용 인증서를 사용하는 아래 절차의 결과는 배포용 Mac에서 확인한다.

| 필요한 항목 | 확인할 곳 |
| --- | --- |
| 기존 운영 호스트의 서비스 이름과 공개 HTTPS 주소 | 호스팅 콘솔의 어엿비 Go 서비스와 배포 설정 |
| PostgreSQL, OIDC 로그인, DashScope 접속 값 | 기존 호스트의 비밀 환경 변수. DashScope 키와 엔드포인트의 리전이 같아야 한다. |
| 배포용 Mac의 빌드 도구 | Apple Command Line Tools, CMake, Ninja, Node.js 22.13 이상. [macOS 패키징 안내](release-packaging.md)를 참고한다. |
| Developer ID Application 인증서와 공증 프로필 | 배포용 Mac의 로그인 키체인 |
| 기존 Sparkle 개인키 | 배포용 Mac의 키체인. [원래 공개키와 비교](#2-릴리스-mac에서-원래-sparkle-키-확인)한다. |
| 공개 DMG와 피드 게시 권한 | GitHub `whizzkid1452/ayotbi-downloads` 저장소 |

배포용 Mac에 별도 작업 폴더를 만들고, 소스 저장소의 최신 `main`에서 작업을 시작한다. 아래 명령은 새 체크아웃에 실행한다. 마지막 명령이 성공하면 서버 주소를 포함하는 빌드 설정이 소스에 있다.

```bash
git clone --branch main --single-branch https://github.com/whizzkid1452/Ayotbi.git Ayotbi-release
cd Ayotbi-release
git rev-parse HEAD
git grep -q AYOTBI_COLLABORATION_ORIGIN -- CMakeLists.txt
```

## 1. Go 서버 배포

기존 운영 호스트에 위에서 확인한 `main` 커밋을 배포한다. 기존 PostgreSQL과 OIDC 설정을 이어서 사용한다. Go 서비스가 시작할 때 마이그레이션을 적용하므로, 운영 DB의 복구 지점을 확인한 뒤 배포를 시작한다. 이미 운영하는 Git 저장소와 S3 연결은 해당 호스트의 설정을 따른다.

기존 호스트가 Render라면 Root Directory는 `services/collaboration`, Build Command는 `go build -o ayotbi-collaboration ./cmd/ayotbi-collaboration`, Start Command는 `./ayotbi-collaboration`, Health Check Path는 `/healthz`다. Render가 제공하는 `PORT`를 사용하므로 `AYOTBI_LISTEN`은 비워 둔다. 기존 VM에서는 Go 서비스를 루프백에 바인딩하고 HTTPS 프록시에서 요청을 전달한다. [Render Go 배포](https://render.com/docs/deploy-go-nethttp)

| 환경 변수 | 설정 |
| --- | --- |
| `AYOTBI_ORIGIN` | 실제 공개 HTTPS 서버 주소. 끝에 슬래시를 붙이지 않는다. |
| `AYOTBI_DATABASE_URL` | 어엿비용 PostgreSQL 연결 문자열 |
| `AYOTBI_OIDC_ISSUER`, `AYOTBI_OIDC_CLIENT_ID`, `AYOTBI_OIDC_CLIENT_SECRET` | 기존 OIDC 연결 또는 새 설정. 콜백 URL은 `AYOTBI_ORIGIN/v1/auth/callback`이다. |
| `AYOTBI_BOOTSTRAP_EMAIL` | 첫 협업 서버 운영자 이메일 |
| `DASHSCOPE_API_KEY` | Alibaba Cloud Model Studio에서 발급한 리전 키. 배포 서비스의 비밀 환경 변수에만 설정한다. |
| `AYOTBI_QWEN_BASE_URL` | 키와 같은 리전의 Model Studio 주소. 워크스페이스 전용 엔드포인트의 `/compatible-mode/v1`까지 입력한다. 코드 기본값은 싱가포르 기존 엔드포인트다. |
| `AYOTBI_QWEN_MODEL` | 기본 `qwen3.8-flash` |
| `AYOTBI_QWEN_DAILY_LIMIT`, `AYOTBI_QWEN_ACCOUNT_DAILY_LIMIT` | 각각 UTC 하루 기준 서비스 전체 100회, 계정당 10회가 기본값이다. 파일럿 사용량에 맞춰 설정한다. |
| `AYOTBI_QWEN_OPEN_SIGNUP` | 누구나 설치 후 로그인해 쓸 수 있게 하려면 `1`. 미설정 시 기존 계정 및 초대를 받은 신규 계정에서 사용할 수 있다. |

기존 [협업 로그인 설정](collaboration-identity.md)에 따라 OIDC를 잡는다. DashScope 워크스페이스에서 무료 한도만 사용하도록 운영할 계획이면 먼저 공급자 콘솔의 **Free Quota Only** 설정과 모델 지원 여부를 확인한다. [Alibaba Cloud 엔드포인트 안내](https://www.alibabacloud.com/help/en/model-studio/compatibility-of-openai-with-dashscope)

배포가 끝나면 로컬 터미널에서 다음 두 응답을 확인한다. 셸 변수 `AYOTBI_COLLABORATION_ORIGIN`에는 새 HTTPS 서버 주소를 넣는다.

```sh
curl --fail-with-body "$AYOTBI_COLLABORATION_ORIGIN/healthz"
curl -i -X POST "$AYOTBI_COLLABORATION_ORIGIN/v1/assistant/interpret" \
  -H 'Content-Type: application/json' -d '{"text":"선택한 트랙을 3dB 내려줘"}'
```

첫 요청은 `200`과 `{"status":"ok"}`, 두 번째는 `401`과 `authentication_required`가 기대 결과다. 공개 엔드포인트와 인증 거절 동작을 확인한 뒤, 새 설치본에서 로그인하고 실제 모델을 호출한다.

## 2. 릴리스 Mac에서 원래 Sparkle 키 확인

새 체크아웃의 저장소 루트에서 배포용 Mac의 로그인 키체인과 GitHub 계정을 확인한다. `AYOTBI_COLLABORATION_ORIGIN`에는 1단계에서 확인한 공개 HTTPS 주소를 넣는다. `security` 출력에는 `Developer ID Application` 인증서가 있어야 하고, GitHub 계정에는 공개 다운로드 저장소의 릴리스와 피드를 갱신할 권한이 있어야 한다.

```sh
security find-identity -v -p codesigning
gh api user --jq '.login'

test -n "$AYOTBI_COLLABORATION_ORIGIN"
export AYOTBI_MAC_APPCAST_URL='https://raw.githubusercontent.com/whizzkid1452/ayotbi-downloads/main/macos/beta/appcast.xml'
export AYOTBI_MAC_UPDATE_PUBLIC_KEY='SxyXC6hq8UFQ6e4lcDA4PjuLxZMau8VC2SUZPmFVzvQ='

cmake --preset macos-release \
  -DAYOTBI_COLLABORATION_ORIGIN="$AYOTBI_COLLABORATION_ORIGIN" \
  -DAYOTBI_MAC_APPCAST_URL="$AYOTBI_MAC_APPCAST_URL" \
  -DAYOTBI_MAC_UPDATE_PUBLIC_KEY="$AYOTBI_MAC_UPDATE_PUBLIC_KEY"

sparkle_tools="$PWD/build/macos-release/_deps/sparkle-src/bin"
sparkle_account=ed25519
test "$("$sparkle_tools/generate_keys" --account "$sparkle_account" -p)" = "$AYOTBI_MAC_UPDATE_PUBLIC_KEY"
```

마지막 비교가 성공해야 기존 설치본이 신뢰하는 개인키를 찾은 것이다. 키가 다른 계정 이름으로 저장되어 있으면 원래 계정으로 확인한다. `generate_keys -p`는 기존 키를 조회한다. 피드 게시에는 일치하는 키를 사용한다. 키 파일과 비밀값은 호스트의 비밀 환경 변수나 키체인에서 관리한다.

## 3. 서명·공증과 실제 Qwen 검증

`AYOTBI_MAC_SIGN_IDENTITY`에는 릴리스 Mac의 Developer ID Application 인증서 이름을, `AYOTBI_NOTARY_PROFILE`에는 기존 키체인 프로필 이름을 설정한다. 소스 저장소 루트에서 실행한다.

```sh
test -n "$AYOTBI_MAC_SIGN_IDENTITY"
test -n "$AYOTBI_NOTARY_PROFILE"
xcrun notarytool history --keychain-profile "$AYOTBI_NOTARY_PROFILE" --output-format json >/dev/null
cmake --build --preset macos-release
release_dir="$(mktemp -d -t ayotbi-release)"
packaging/package-macos.sh build/macos-release "$release_dir/output" --notarize
cd "$release_dir/output"
shasum -a 256 -c SHA256SUMS.txt
```

DMG에서 꺼낸 앱을 Finder로 열고 **도구 → 협업 계정…**에서 로그인한다. 만든 곡이나 데모 곡에서 트랙을 고른 다음 **AI 채팅 → Auto (Qwen)**에 `선택한 트랙을 3dB 내려줘`를 입력한다. 기존 값에서 정확히 3 dB 낮은 미리보기가 나오는지, **적용** 뒤 값이 바뀌는지, **실행 취소** 뒤 돌아오는지를 확인한다. 서버에 해당 요청이 도착했는지 확인하고 실호출 결과와 패키지 SHA-256을 기록한다. 사용자 Mac의 별도 Node.js 설정 없이 같은 흐름이 되는지 확인한다.

공개 가입을 활성화한 경우, 초대를 받은 적 없는 새 계정으로 로그인하고 AI 채팅 요청이 성공하는지 확인한다.

## 4. DMG와 업데이트 피드 게시

1. 새 빌드의 `CFBundleVersion`이 기존 `0.1.3`보다 높은지 확인한다. 공증을 마친 DMG와 `SHA256SUMS.txt`를 공개 다운로드 저장소의 새 버전 베타 릴리스에 올린다. 버전 태그는 빌드의 `CFBundleVersion`에 `v`를 붙인다. [공개 다운로드 저장소](https://github.com/whizzkid1452/ayotbi-downloads/releases)
2. 로그아웃 상태로 공개 URL에서 DMG를 받고 SHA-256을 다시 확인한다. 기존 피드와 새 DMG를 별도 작업 폴더에 모아 새 피드를 만든다.

```sh
version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$release_dir/output/install/Ayotbi.app/Contents/Info.plist")"
feed_dir="$(mktemp -d -t ayotbi-feed)"
curl -fsSL "$AYOTBI_MAC_APPCAST_URL" -o "$feed_dir/appcast.xml"
cp "$release_dir/output/Ayotbi-$version-macos-arm64.dmg" "$feed_dir/"
"$sparkle_tools/generate_appcast" --account "$sparkle_account" \
  --download-url-prefix "https://github.com/whizzkid1452/ayotbi-downloads/releases/download/v$version/" \
  --versions "$version" --maximum-versions 0 --maximum-deltas 0 "$feed_dir"
```

3. 새 XML의 버전, HTTPS 다운로드 주소, `length`, `sparkle:edSignature`와 기존 항목을 확인한다. 공개 저장소의 `macos/beta/appcast.xml`을 새 피드로 갱신한다.
4. 기존 `0.1.3` 설치본에서 **도구 → 업데이트 확인…**으로 새 버전을 다운로드한다. 앱 종료 후 같은 설치 경로에서 새 버전이 열리는지 확인한다. 기존 곡이 열리는지 확인한 뒤 로그인하고 **Auto (Qwen)** 요청을 한 번 더 실행한다. [Sparkle 업데이트 게시 문서](https://sparkle-project.org/documentation/publishing/)

## 배포 결과 기록

- 배포한 `main` 커밋, 운영 HTTPS 주소, `/healthz`와 비로그인 AI 요청 응답
- Finder로 실행한 설치본에서 실제 DashScope 연결과 로그인, 미리보기·적용·실행 취소 결과
- 공증을 마친 공개 릴리스 URL, DMG SHA-256, 피드의 새 버전
- `0.1.3`에서 같은 위치로 자동 업데이트한 결과와 업데이트 뒤 실제 요청 결과

피드를 게시할 때 변경 전 피드 커밋을 기록한다. 새 설치본 배포를 중단해야 하면 직전 피드를 복원한다. 이미 업데이트한 사용자에게는 버전을 높인 수정 빌드를 게시한다.
