# macOS 비공개 개발 프리뷰 묶음

로컬 macOS 개발 환경에서 Bridge 앱, plugin worker, 웹 빌드와 실행 안내를 하나의 ZIP으로 만든다. 파일 목록·SHA256·버전·CPU 아키텍처를 함께 보관한다. 이 도구의 완료 결과는 개발 프리뷰 파일의 생성과 무결성 확인이다. 일반 사용자 설치 승인이나 공개 배포 완료를 뜻하지 않는다.

## 준비와 생성

저장소 루트에서 실행한다. 소스를 커밋한 상태여야 하며 빌드 도중 HEAD나 작업 파일이 바뀌어도 중단한다. Node와 pnpm은 `package.json`의 고정 버전을 사용한다. macOS Command Line Tools, CMake와 Python 3가 필요하다. 서명 인증서나 API 공급자 키는 요구하지 않는다.

```sh
python3 scripts/package-dev-preview.py
```

도구는 고정 lockfile로 의존성을 설치하고 웹을 빌드한다. 전용 `build/dev-preview-native`에 Release 설정을 구성한 뒤 native 타깃을 새로 빌드한다. 기본 출력은 `build/releases/Ayotbi-development-preview.zip`과 `.zip.sha256`이다. 기존 출력이나 이전 임시 파일은 덮어쓰지 않는다. 다른 결과를 만들 때는 `--output`으로 새 ZIP 경로를 지정한다.

CMake의 고정 소스 대신 이미 준비한 읽기 전용 의존성 소스를 사용하는 개발 환경은 `--cmake-arg=-DFETCHCONTENT_SOURCE_DIR_JUCE=/소스/juce` 같은 인자를 전달할 수 있다. 이 경우 해당 소스의 버전과 내용은 개발자가 고정해야 한다. 프리뷰 메타데이터에 임의 환경 변수나 인증 정보는 수집하지 않는다.

## 포함 파일과 누락 검사

- `Ayotbi Bridge.app/Contents/MacOS/Ayotbi Bridge`
- `Ayotbi Bridge.app/Contents/Helpers/Ayotbi Plugin Worker`
- 앱의 Info.plist, 리소스와 라이선스 고지
- `web/` 정적 웹 빌드
- `README_KO.md` 실행 안내
- `manifest.json` 파일 목록, 각 파일의 바이트 수·SHA256·권한, 버전과 외부 완료 조건

`AyotbiBridge` CMake 타깃이 `AyotbiPluginWorker`를 먼저 빌드하고 Helpers에 복사해야 한다. worker가 없거나 실행 권한이 없으면 ZIP을 만들지 않는다. Bridge가 지원하는 CPU 아키텍처를 worker도 지원해야 한다. 프로젝트 원본, 연결 코드, `.env`, 인증서와 개인 키를 복사하는 경로는 없다. 심볼릭 링크와 특수 파일도 거절한다.

앱 버전은 Info.plist에서 읽고, 최소 macOS 버전은 두 실행 파일의 Mach-O `LC_BUILD_VERSION.minos`에서 읽는다. 구형 실행 파일은 `LC_VERSION_MIN_MACOSX.version`을 사용한다. Info.plist의 최소 버전으로 추측하거나 빌드 타깃을 낮추지 않는다. 두 실행 파일의 아키텍처별 최소 버전이 없거나 다르면 거절한다. Universal 파일은 모든 slice를 검사하고 가장 높은 최소 버전을 기록한다. 현재 실제 확인한 개발 프리뷰는 arm64·macOS 15.0 이상이다. Git 커밋, Node·pnpm·CMake·컴파일러·SDK 버전, lockfile과 패키징 도구의 해시도 보관한다. manifest의 외부 완료 조건은 자동으로 통과 처리하지 않는다.

## 다시 검사하고 실행

```sh
python3 scripts/package-dev-preview.py --verify build/releases/Ayotbi-development-preview.zip
```

이 검사는 누락·추가·중복 파일, 경로 이탈, 파일 크기·SHA256·실행 권한 불일치를 거절한다. ZIP 안의 실제 Mach-O도 다시 읽어 manifest의 아키텍처·최소 macOS 정보와 대조한다. ZIP 전체를 옆에 생성한 체크섬과 대조하려면 출력 폴더에서 실행한다.

```sh
cd build/releases
shasum -a 256 -c Ayotbi-development-preview.zip.sha256
```

압축을 풀고 포함된 `README_KO.md`를 따른다. 직접 빌드한 개발 환경에서 앱을 macOS의 기본 열기 동작으로 실행하고, 웹은 로컬 주소에만 제공한다.

```sh
python3 -m http.server 5173 --bind 127.0.0.1 --directory web
```

Chrome에서 `http://localhost:5173`을 열고 브리지 연결을 승인한다. macOS가 앱 실행을 차단하면 중단하고 적절히 서명·공증된 빌드를 준비해야 한다. 이 도구는 보안 설정 변경, 경고 우회, 임의 서명이나 자동 설치를 수행하지 않는다. AI 계획 서버는 별도 구성 요소이며 이 묶음에는 공급자 키나 실제 공급자 응답이 포함되지 않는다.

## 재현성과 남은 완료 조건

같은 입력 파일과 메타데이터에는 정렬한 파일 순서와 고정 ZIP 시간을 적용하므로 같은 ZIP 바이트를 만든다. 독립적인 native 재컴파일까지 동일한 바이너리를 만든다는 보장은 검증하지 않았다. 빌드 절차와 사용 버전은 재현할 수 있도록 기록하지만, 컴파일러·SDK·외부 의존성 소스가 달라지면 실행 파일과 해시는 달라질 수 있다.

`python3 scripts/test-dev-preview.py`는 누락 worker, 잘못된 권한·아키텍처, 라이선스 누락, 민감 파일·링크 제외, 변경 파일, 경로 이탈, 기존 결과 보존과 ZIP 재현성을 검사한다. 단위 검사의 Mach-O 헤더 fixture는 실행하지 않으며, 실제 앱 실행 결과로 해석하지 않는다. 패키징 도구는 기능 회귀 전체를 자동 실행하지 않으므로 프로젝트의 웹·native 검증 기록은 별도로 확인한다.

Apple Developer ID 서명·공증에 필요한 자격 증명, 사용자 5명·20명 검증, 실제 모델 평가와 비용·품질 검증은 외부 완료 조건으로 남는다. 단위 테스트용 공급자 응답과 고정 평가 fixture의 통과를 실제 모델 평가로 표시하지 않는다. 이러한 조건을 충족하기 전에는 일반 사용자 설치나 비공개 배포 검증까지 완료했다고 표시하지 않는다.

빌드 명령에는 PATH·개발 도구·임시 폴더·언어 같은 허용 환경만 전달한다. 인증 변수, VITE_*와 NODE_OPTIONS는 읽거나 자식 프로세스에 전달하지 않는다. Vite가 읽는 `.env`, `.env.local`, `.env.production`, `.env.production.local` 파일이 소스 루트나 웹 폴더에 있으면 내용을 읽지 않고 빌드를 거절한다. 파일은 자동 삭제하지 않는다. manifest에는 이 정책과 환경 파일 부재 여부만 기록한다. bridge protocol은 선택한 소스의 `PROTOCOL_VERSION`에서 읽어 3 또는 4를 기록하며, 다른 버전이나 중복 선언은 거절한다.
