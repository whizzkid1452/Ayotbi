import { useState } from "react";
import type { BridgeSnapshot } from "@ayotbi/protocol";
import {
  aiPlanRequestSchema,
  type AiPlan,
  type AiPlanResponse,
} from "@ayotbi/protocol/ai";
import { createAiContext } from "./ai-context";
import { aiHealth, aiRequest } from "./ai-remotes";
import "./chat-panel.css";

const pendingKey = "ayotbi.ai.pending-plan.v1";
function readPendingId() {
  try {
    const id = sessionStorage.getItem(pendingKey) ?? "";
    return /^[a-zA-Z0-9_-]{1,64}$/.test(id) ? id : "";
  } catch {
    return "";
  }
}
export function ChatPanel({
  snapshot,
  disabled,
  onApply,
}: {
  snapshot: BridgeSnapshot | null;
  disabled: boolean;
  onApply: (plan: AiPlan) => void;
}) {
  const [token, setToken] = useState("");
  const [prompt, setPrompt] = useState("");
  const [target, setTarget] = useState("none");
  const [status, setStatus] = useState("AI 서버 연결을 확인해 주세요.");
  const [configured, setConfigured] = useState(false);
  const [busy, setBusy] = useState(false);
  const [pending, setPending] = useState(readPendingId);
  const [response, setResponse] = useState<AiPlanResponse | null>(null);
  const [priorQuestion, setPriorQuestion] = useState("");
  const [priorPrompt, setPriorPrompt] = useState("");
  async function recover() {
    if (!pending || !token) return;
    setBusy(true);
    try {
      accept(await aiRequest(`/plans/${pending}`, token));
    } catch (error) {
      setStatus(
        error instanceof Error ? error.message : "요청 상태를 읽지 못했습니다.",
      );
    } finally {
      setBusy(false);
    }
  }
  function accept(result: AiPlanResponse) {
    setResponse(result);
    setStatus(result.summary);
    if (result.status !== "pending") {
      setPending("");
      sessionStorage.removeItem(pendingKey);
    }
    if (result.status === "clarify") setPriorQuestion(result.question);
    else setPriorQuestion("");
  }
  async function submit() {
    if (!snapshot || disabled || busy || pending) return;
    try {
      const selection = {
        trackIndex: target.startsWith("track-")
          ? Number(target.slice(6))
          : null,
        padIndex: target.startsWith("pad-") ? Number(target.slice(4)) : null,
        clipId: null,
      };
      const combined = priorQuestion
        ? `${priorPrompt}\n확인 질문: ${priorQuestion}\n답변: ${prompt}`
        : prompt;
      const request = aiPlanRequestSchema.parse({
        requestId: crypto.randomUUID(),
        prompt: combined,
        context: createAiContext(snapshot, selection),
      });
      // 결과가 유실되면 같은 ID를 조회한다. 공급자 요청을 자동 재전송하지 않는다.
      sessionStorage.setItem(pendingKey, request.requestId);
      setPending(request.requestId);
      setBusy(true);
      setResponse(null);
      setStatus("편집 계획을 준비하고 있어요.");
      setPriorPrompt(combined);
      accept(await aiRequest("/plans", token, request));
      setPrompt("");
    } catch (error) {
      setStatus(
        error instanceof Error && error.name !== "ZodError"
          ? error.message
          : "파일 경로나 인증정보 없이, 대상과 편집 값을 알려 주세요.",
      );
    } finally {
      setBusy(false);
    }
  }
  const stale =
    !!response?.plan &&
    !!snapshot &&
    (response.plan.projectId !== snapshot.projectId ||
      response.plan.expectedRevision !== snapshot.revision);
  return (
    <section className="panel ai-chat" aria-label="AI 편집 대화">
      <div className="section-title">
        <div>
          <p className="eyebrow">AI · EDIT PLAN</p>
          <h2>말로 편집하기</h2>
        </div>
        <button
          className="subtle"
          disabled={busy}
          onClick={() => {
            void aiHealth()
              .then((ready) => {
                setConfigured(ready);
                setStatus(
                  ready
                    ? "AI 서버가 준비됐어요. 앱 연결 토큰을 입력해 주세요."
                    : "AI 서버에 공급자 키와 지원 모델을 설정해야 합니다.",
                );
              })
              .catch(() => {
                setConfigured(false);
                setStatus("로컬 AI 서버를 실행한 뒤 연결을 확인해 주세요.");
              });
          }}
        >
          AI 연결 확인
        </button>
      </div>
      <p>
        소리 파일은 이 컴퓨터에 남아요. 편집 구조와 필요한 플러그인 정보로
        계획을 만들어요.
      </p>
      <label htmlFor="ai-app-token">AI 앱 연결 토큰</label>
      <input
        id="ai-app-token"
        type="password"
        autoComplete="off"
        maxLength={128}
        value={token}
        onChange={(event) => setToken(event.currentTarget.value)}
        placeholder="서버의 앱 연결 토큰 · API 키 아님"
      />
      <form
        onSubmit={(event) => {
          event.preventDefault();
          void submit();
        }}
      >
        <label htmlFor="ai-target">편집 대상</label>
        <select
          id="ai-target"
          value={target}
          onChange={(event) => setTarget(event.currentTarget.value)}
          disabled={busy}
        >
          <option value="none">문장에서 지정</option>
          {Array.from({ length: 8 }, (_, index) => (
            <option key={`t${index}`} value={`track-${index}`}>
              {index === 0 ? "샘플러 트랙" : `오디오 트랙 ${index}`}
            </option>
          ))}
          {Array.from({ length: 16 }, (_, index) => (
            <option key={`p${index}`} value={`pad-${index}`}>
              패드 {index + 1}
            </option>
          ))}
        </select>
        {priorQuestion && <p className="ai-question">{priorQuestion}</p>}
        <label htmlFor="ai-prompt">
          {priorQuestion ? "질문에 답하기" : "원하는 편집"}
        </label>
        <textarea
          id="ai-prompt"
          value={prompt}
          maxLength={2000}
          required
          rows={3}
          onChange={(event) => setPrompt(event.currentTarget.value)}
          placeholder="예: 전체 출력 게인을 0.4로 설정해 줘"
          disabled={disabled || busy || !!pending}
        />
        <button
          disabled={
            disabled ||
            busy ||
            !!pending ||
            !configured ||
            token.length < 32 ||
            !prompt.trim()
          }
        >
          편집 계획 만들기
        </button>
      </form>
      {pending && (
        <div className="ai-recovery">
          <button
            className="subtle"
            disabled={busy || token.length < 32}
            onClick={() => {
              void recover();
            }}
          >
            같은 요청 상태 확인
          </button>
          <button
            className="text-button"
            disabled={busy}
            onClick={() => {
              setPending("");
              sessionStorage.removeItem(pendingKey);
              setStatus(
                "조회 기록을 닫았어요. 새 요청은 추가 사용량을 발생시킬 수 있어요.",
              );
            }}
          >
            조회 기록 닫기
          </button>
        </div>
      )}
      <p role="status">{status}</p>
      {response?.plan && (
        <div className="ai-plan">
          <p>
            {response.plan.operations.length}개 편집을 한 번에 적용해요.
            되돌리기도 한 번이면 돼요.
          </p>
          <ul>
            {response.plan.operations.map((operation, index) => (
              <li key={index}>{describeOperation(operation)}</li>
            ))}
          </ul>
          <button
            disabled={disabled || stale}
            onClick={() => {
              if (response.plan) onApply(response.plan);
            }}
          >
            계획 적용
          </button>
          {stale && (
            <p>
              계획을 만든 뒤 프로젝트가 바뀌었어요. 현재 상태로 다시 요청해
              주세요.
            </p>
          )}
        </div>
      )}
      {response?.usage && (
        <p className="footnote">
          입력 {response.usage.inputTokens} · 출력 {response.usage.outputTokens}{" "}
          토큰 ·{" "}
          {response.usage.estimatedUsd === null
            ? "비용 확인 불가"
            : `추정 $${response.usage.estimatedUsd.toFixed(6)}`}
        </p>
      )}
    </section>
  );
}
function describeOperation(operation: AiPlan["operations"][number]) {
  switch (operation.type) {
    case "output.setGain":
      return `전체 출력 게인 ${operation.value}`;
    case "sample.setEdits":
      return `샘플 편집: ${operation.edits.startFrame}~${operation.edits.endFrame} 프레임, 게인 ${operation.edits.gain}, 피치 ${operation.edits.pitchSemitones}, 길이 ${operation.edits.timeStretch}배${operation.edits.reversed ? ", 역재생" : ""}`;
    case "sequence.setTempo":
      return `템포 ${operation.tempoBpm} BPM`;
    case "sequence.setStep":
      return `패드 ${operation.padIndex + 1}, 스텝 ${operation.step + 1}, 세기 ${operation.velocity}`;
    case "mixer.setTrack":
      return `${operation.trackIndex === 0 ? "샘플러" : `오디오 ${operation.trackIndex}`} 게인 ${operation.gain}, 팬 ${operation.pan}${operation.muted ? ", 음소거" : ""}${operation.solo ? ", 솔로" : ""}`;
    case "plugin.setParameter":
    case "track.setPluginParameter":
      return `${operation.plugin.name} ${operation.parameterName} → ${operation.value}`;
    case "plugin.setBypass":
    case "track.setPluginBypass":
      return `${operation.plugin.name} 효과 ${operation.bypassed ? "우회" : "적용"}`;
  }
}
