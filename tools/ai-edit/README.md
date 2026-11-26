# 어엿비 한국어 편집 보조

macOS 개발 빌드에서 지원합니다. Node.js 22 이상과 OpenAI API 키가 필요합니다.

```sh
npm ci --prefix tools/ai-edit
npm run build --prefix tools/ai-edit
```

앱을 `--control` 옵션으로 실행하고, [앱 제어 CLI](../../docs/app-control.md)의 `sessions`에서 세션 ID를 확인합니다. 로컬 환경에 `OPENAI_API_KEY`를 설정한 뒤 아래처럼 요청합니다.

```sh
npm run assist --prefix tools/ai-edit -- --control /absolute/path/to/ayotbi-control --session INSTANCE_ID "선택한 트랙을 3dB 내려줘"
```

편집하려면 위 명령에 `--edit`를 추가합니다. 변경 전후를 확인한 뒤 `y`를 입력해 적용하거나 Enter로 취소합니다. 여러 변경은 한 번에 적용됩니다. 직전 적용을 되돌리려면 `u`를 입력합니다. 중간에 다른 변경이 들어갔다면 앱의 실행 취소 이력에서 확인합니다.

현재 트랙과 오디오 클립의 게인을 조회하고, 트랙 게인·음소거·솔로와 오디오 클립 게인을 미리 볼 수 있습니다. 이름이 같거나 일치하는 대상이 여러 개면 터미널에서 번호를 선택합니다. 클립은 선택 상태 또는 소속 트랙 이름으로 찾습니다.

`@langchain/openai`는 요청 문장을 편집 의도로 해석합니다. 모델에는 입력한 문장만 전송합니다. 현재 곡, 선택한 대상의 ID와 값, 제어 토큰은 로컬에서 관리합니다. 어엿비가 현재 프로젝트의 값을 기준으로 편집을 검증하고 변경 전후를 계산합니다. 기본 모델은 `gpt-5.4-mini-2026-03-17`이며 `AYOTBI_ASSIST_MODEL`로 변경할 수 있습니다.

`npm test --prefix tools/ai-edit`는 고정 모델 응답으로 한국어 요청의 해석 결과를 검증합니다. 실제 모델의 품질·속도는 별도 실행에서 확인합니다.

실제 데모 앱을 함께 검증하려면 Debug 빌드의 바이너리 절대 경로를 지정합니다.

```sh
AYOTBI_TEST_APP=/absolute/path/to/Ayotbi AYOTBI_TEST_CONTROL=/absolute/path/to/ayotbi-control npm test --prefix tools/ai-edit
```

## macOS DAW 패널

터미널에서 다음처럼 Debug 앱을 실행한 뒤 명령 팔레트에서 **AI 편집**을 엽니다. 모델과 제어 경로는 같은 편집 보조 CLI를 사용합니다.

```sh
export AYOTBI_ASSIST_NODE="$(command -v node)"
export AYOTBI_ASSIST_ENTRY="$PWD/tools/ai-edit/dist/desktop.js"
export AYOTBI_ASSIST_CONTROL="$PWD/build/macos-debug/ayotbi-control"
build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app/Contents/MacOS/Ayotbi --control --demo
```

요청을 입력하고 변경 전후를 확인한 뒤 **적용**합니다. 요청을 확인하는 동안 취소하거나 앱에서 편집을 계속할 수 있습니다. 적용 후 **실행 취소**는 해당 편집이 아직 마지막 작업일 때 사용할 수 있습니다. 명령 팔레트의 항목은 `--control`로 연 개발 세션에 표시됩니다.

### macOS 설치본

Node.js 22 이상이 설치된 환경에서 `OPENAI_API_KEY`를 설정하고, 별도의 터미널에서 설치본을 열어 명령 팔레트의 **AI 편집**을 선택합니다.

```sh
AYOTBI_ASSIST_NODE="$(command -v node)" /Applications/Ayotbi.app/Contents/MacOS/Ayotbi --control
```

설치본은 번들에 포함된 편집 보조 스크립트와 제어 도구를 사용합니다.
