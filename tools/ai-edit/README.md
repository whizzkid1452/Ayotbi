# 어엿비 한국어 편집 보조

macOS 설치본은 앱에 동봉된 Node.js로 AI 편집을 실행합니다. 개발 빌드와 터미널 도구에는 Node.js 22.13 이상이 필요합니다.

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

터미널에서 다음처럼 Debug 앱을 실행한 뒤 명령 팔레트에서 **AI 편집**을 엽니다. 패널의 첫 모델 선택은 Auto입니다.

| 선택 | 환경 변수 | 기본 모델 |
| --- | --- | --- |
| Auto (Qwen) | `DASHSCOPE_API_KEY` | `qwen3.8-flash` |
| GPT | `OPENAI_API_KEY` | `gpt-5.4-mini-2026-03-17` |
| Claude | `ANTHROPIC_API_KEY` | `claude-sonnet-5-5` |

`AYOTBI_ASSIST_QWEN_MODEL`, `AYOTBI_ASSIST_MODEL`, `AYOTBI_ASSIST_CLAUDE_MODEL`로 모델 ID를 지정할 수 있습니다. Auto는 DashScope 국제 엔드포인트를 기본으로 사용하며, 키 발급 지역에 맞춰 `AYOTBI_ASSIST_QWEN_BASE_URL`을 설정할 수 있습니다.

무료 할당량 안에서만 사용하려면 싱가포르 [Model Studio 무료 할당량](https://modelstudio.console.alibabacloud.com/ap-southeast-1/costing-balance/free-quota)에서 `qwen3.8-flash`의 남은 토큰을 확인하고 **Free Quota Only**를 켭니다. 설정이 적용되면 할당량을 다 썼을 때 DashScope가 추가 호출을 거절합니다.

```sh
export AYOTBI_ASSIST_NODE="$(command -v node)"
export AYOTBI_ASSIST_ENTRY="$PWD/tools/ai-edit/dist/desktop.js"
export AYOTBI_ASSIST_CONTROL="$PWD/build/macos-debug/ayotbi-control"
build/macos-debug/Ayotbi_artefacts/Debug/Ayotbi.app/Contents/MacOS/Ayotbi --control --demo
```

요청을 입력하고 변경 전후를 확인한 뒤 **적용**합니다. 작업 중 트랙이나 클립을 직접 편집하면 기존 미리보기가 무효화됩니다. 어엿비는 최신 편집 상태를 읽어 사용자가 바꾼 값을 보존하고 남은 편집안을 다시 보여줍니다. 현재 작업에서 직접 수정한 값만 남았다면 그 값을 다시 조정할지 선택할 수 있습니다. 새 미리보기는 다시 승인해야 적용됩니다.

작업 체크포인트는 계정의 `Ayotbi/Assistant` 데이터 폴더에 곡과 작업 폴더 단위로 저장합니다. 같은 곡에서 패널을 다시 열면 마지막 작업을 불러옵니다. 적용 결과가 유실되면 네이티브 편집 기록을 조회합니다. 기록을 확인할 수 없는 경우 화면에 현재 상태 확인을 요청합니다. **실행 취소**는 해당 편집이 아직 마지막 작업일 때 사용할 수 있습니다. 모델에는 요청 문장을 보내고, 트랙 상태와 리비전 검증은 로컬에 둡니다.

### macOS 설치본

Finder에서 어엿비를 열고 **도구 → 협업 계정…**에서 로그인합니다. 곡을 연 뒤 **AI 채팅 → Auto (Qwen)**에서 요청하면 어엿비 서버가 Alibaba Cloud의 Qwen을 호출합니다. 설치본에 포함된 실행 환경을 사용하며, 사용자는 DashScope 키나 모델 파일을 준비하지 않습니다.

```mermaid
flowchart LR
  subgraph Mac["사용자 Mac"]
    Panel["AI 편집 패널"]
    Graph["LangGraph 편집 작업"]
    Checkpoint["SQLite 체크포인트"]
    Project["곡 편집 엔진"]
  end
  Server["어엿비 협업 서버"]
  Qwen["Model Studio Qwen"]
  Panel ==>|요청| Graph
  Graph ==>|문장과 로그인 세션| Server
  Server ==>|문장과 서버 키| Qwen
  Qwen -.->|편집 의도| Server
  Server -.->|편집 의도| Graph
  Graph -->|작업 저장| Checkpoint
  Graph -->|미리보기와 승인된 편집| Project
```

배포 시 공개 서버 주소를 `-DAYOTBI_COLLABORATION_ORIGIN=https://...`로 지정합니다. 기존 개발용 환경 변수도 사용할 수 있습니다. `DASHSCOPE_API_KEY`를 명시한 개발 실행에서는 Auto가 지정한 Qwen 엔드포인트에 직접 연결합니다. GPT와 Claude는 각각 설정한 API 키를 사용합니다. 운영 서버와 설치본 준비 절차는 [릴리스 Mac 인수인계](../../docs/qwen-release-mac-handoff.md)를 참고하세요.
