# 데스크톱 패키징과 출시 검사

macOS와 Windows용 Release 빌드는 CMake 프리셋을 사용한다. 설치 구성에는 데스크톱 앱, 오디오·플러그인 진단, Sine VST3, 렌더 작업자와 헤드리스 프로젝트·Git 도구가 들어간다. Git과 Git LFS는 각 PC에 설치하고 패키지 검사에서 실행 경로를 확인한다.

## main 자동 패키징

`main`에 커밋이 반영되면 GitHub Actions의 `Desktop release candidate`가 헤드리스 테스트 후 macOS arm64와 Windows x64 Release 후보를 빌드하고 설치 파일·SHA-256·검증 결과를 공개하지 않은 GitHub Release 초안에 남긴다. 중복 실행은 이전 실행을 취소하고, 저장소가 공개되어도 후보 설치 파일을 일반 이용자에게 노출하지 않는다. 각 초안은 실행 ID 및 커밋에 연결된다.

후보는 배포 서명 및 공증이 적용되지 않은 내부 검증용 파일이다. 공개 릴리스·Sparkle 업데이트 피드 게시를 자동화하지 않으며, 배포 권한·인증서·공증 등 출시 조건을 먼저 충족해야 한다. 공개 저장소의 표준 GitHub-hosted runner는 무료다. 기존 계정 예산 상한은 변경하지 않으며 실행 완료와 양쪽 패키지 검사를 확인한 뒤에만 후보를 사용할 수 있다.

## macOS arm64

```bash
cmake --preset macos-release
cmake --build --preset macos-release
packaging/package-macos.sh build/macos-release .local/ayotbi-macos-candidate
```

스크립트는 설치 트리와 DMG를 만들고 앱 내부 코드 서명, Sine 검색, Git·LFS, DMG 및 SHA-256을 검사한다. 기본 실행은 로컬 확인용 임시 서명을 쓴다. Node.js 22.13 이상을 사용해 AI 편집 스크립트를 빌드한다. 설치 트리에는 체크섬을 확인한 Node.js 실행 파일과 AI 편집 의존성을 넣는다. 운영 Qwen을 사용할 릴리스에는 협업 서버의 공개 HTTPS 출처를 `AYOTBI_COLLABORATION_ORIGIN`으로 지정한다. [릴리스 Mac 인수인계](qwen-release-mac-handoff.md)

배포 서명은 `--sign`과 `AYOTBI_MAC_SIGN_IDENTITY`의 Developer ID Application 인증서를 사용한다. 플러그인을 불러오는 앱과 작업자에는 Hardened Runtime과 플러그인 호스트용 권한을 적용한다. `--notarize`는 `AYOTBI_NOTARY_PROFILE`의 키체인 프로필로 DMG를 공증하고 티켓을 붙인 뒤 Gatekeeper로 확인한다. 인증서나 공증 프로필은 저장소에 기록하지 않는다. [Apple macOS 공증](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution).

### macOS 자동 업데이트

배포용 빌드에 업데이트 목록의 HTTPS 주소와 Sparkle EdDSA 공개키를 함께 설정한다. 두 설정이 모두 비어 있으면 기존 수동 설치 경로를 사용한다.

```bash
cmake --preset macos-release \
  -DAYOTBI_MAC_APPCAST_URL="$AYOTBI_MAC_APPCAST_URL" \
  -DAYOTBI_MAC_UPDATE_PUBLIC_KEY="$AYOTBI_MAC_UPDATE_PUBLIC_KEY"
cmake --build --preset macos-release
packaging/package-macos.sh build/macos-release .local/ayotbi-macos-release --notarize
```

1. 첫 자동 업데이트 지원 버전은 DMG로 한 번 설치한다. 다음 릴리스부터 `CMakeLists.txt`의 `project(Ayotbi VERSION …)` 값을 이전 릴리스보다 높인다. 이 값이 앱의 `CFBundleVersion`에 반영된다.
2. 최종 DMG로 Sparkle의 `generate_appcast`를 실행한다. 업데이트 목록에는 다운로드 주소와 파일의 EdDSA 서명이 들어간다. 개인키는 배포 환경의 키체인이나 비밀 저장소에 둔다. Developer ID로 배포할 때는 공증과 스테이플링을 먼저 마친다. 기존 macOS 베타 채널은 임시 코드 서명이 적용된 앱을 기존 Sparkle 키로 검증한 뒤 배포할 수 있다. 이 경우 macOS의 첫 실행 확인 절차가 적용될 수 있다.
3. 버전이 포함된 DMG를 먼저 게시하고, 다운로드를 확인한 뒤 `SUFeedURL`에 해당하는 `appcast.xml`을 갱신한다. 비공개 저장소를 사용하는 경우 앱 사용자가 읽을 수 있는 HTTPS 배포 주소를 사용한다.

자동 업데이트를 지원하는 앱은 시작할 때 새 버전을 확인하고, 준비된 업데이트는 앱이 종료될 때 설치된다. 다음 실행부터 새 버전이 열리며, **도구 → 업데이트 확인…**으로도 확인할 수 있다. 종료 요청은 기존 프로젝트 확인을 거친다. 배포 전에는 이전 설치본에서 다운로드한 다음 앱을 종료하고, 같은 설치 경로에서 새 버전이 실행되는지 확인한다. [Sparkle 설정](https://sparkle-project.org/documentation/customization/) · [업데이트 게시](https://sparkle-project.org/documentation/publishing/)

## Windows x64

x64 개발자 PowerShell과 MSVC, CMake·Ninja, Git·Git LFS, Inno Setup 6.3 이상이 필요하다.

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
./packaging/package-windows.ps1 -BuildDirectory build/windows-release -OutputDirectory .local/ayotbi-windows-candidate
```

스크립트는 x64 실행 파일과 설치 구성, Git·LFS, Sine을 확인하고 사용자별 설치 프로그램과 SHA-256을 만든다. Inno Setup 컴파일러가 기본 경로에 없으면 `-IsccPath`로 지정한다. `-Sign`은 Windows SDK의 SignTool, `AYOTBI_WIN_CERT_THUMBPRINT`, `AYOTBI_WIN_TIMESTAMP_URL`을 사용해 설치 파일과 앱 바이너리를 서명·확인한다. [Microsoft SignTool](https://learn.microsoft.com/en-us/windows/win32/seccrypto/signtool), [Inno Setup AppId](https://jrsoftware.org/ishelp/topic_setup_appid.htm).

## 설치 및 업데이트

macOS에서는 DMG의 앱을 응용 프로그램 폴더에 복사한다. 새 버전은 앱을 종료한 뒤 같은 번들을 교체한다. Windows에서는 새 설치 프로그램이 같은 앱 ID와 사용자 설치 위치를 사용한다. 곡 폴더, 플러그인 카탈로그·사용자 설정은 설치 경로 밖에 유지한다. 업데이트 확인 시 같은 곡을 열어 Git 이력, 로컬 작업 공간과 렌더 기능을 점검한다.

## 확인 범위

이 Mac에서는 Debug 빌드의 로컬 DMG를 생성하고 검사했다. DMG에서 꺼낸 앱과 내장 도구, Sine 스캔, 번들 작업자의 리뷰 렌더를 확인했다. 배포용 Developer ID·공증, Windows 설치·서명과 실제 업데이트는 [검증 투두](validation-todo.md)에 기록한다.
