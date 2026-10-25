import { ProjectDocumentPanel } from "./bridge/components/project-document-panel";
import "./studio.css";
import {
  StudioNavigation,
  StudioPanel,
  type StudioStage,
} from "./bridge/components/studio-navigation";
import { ChatPanel } from "./ai/chat-panel";
import { BranchSampler } from "./bridge/components/branch-sampler";
import { TrackMixer } from "./bridge/components/track-mixer";
import { useEffect, useRef, useState, useSyncExternalStore } from "react";
import type { BridgeController } from "./bridge/bridge-controller";
import { useEditorLease } from "./bridge/hooks/use-editor-lease";
import { ProjectFiles } from "./bridge/components/project-files";
import { Waveform } from "./bridge/components/waveform";
import { IntentLockPanel } from "./bridge/components/intent-lock-controls";
import { PadSequencer } from "./bridge/components/pad-sequencer";
import { SampleImport } from "./bridge/components/sample-import";
import { ValueControl } from "./bridge/components/value-control";
import { ExportPanel } from "./bridge/components/export-panel";
import { SampleEditor } from "./bridge/components/sample-editor";

const statusLabels = {
  disconnected: "연결 대기",
  connecting: "연결 확인 중",
  connected: "브리지 연결됨",
  unavailable: "연결 확인 필요",
  reauthorize: "연결 승인 필요",
};

export function App({ controller }: { controller: BridgeController }) {
  const state = useSyncExternalStore(
    controller.subscribe,
    controller.getSnapshot,
  );
  const hasLease = useEditorLease();
  const [code, setCode] = useState("");
  const [stage, setStage] = useState<StudioStage>("sample");
  const [connectionOpen, setConnectionOpen] = useState(false);
  const pairingInput = useRef<HTMLInputElement>(null);
  const [parameterIndex, setParameterIndex] = useState(0);
  const { snapshot } = state;
  const plugin = snapshot?.plugin;
  const hasPlaybackContent = snapshot?.sequence?.enabled
    ? snapshot.sequence.clips.length > 0 ||
      snapshot.sequence.pads.some(
        (pad) =>
          pad.assetId !== "" && pad.steps.some((velocity) => velocity > 0),
      )
    : !!snapshot?.sample;
  const parameter = plugin?.parameters[parameterIndex];
  const projectFileStatus = snapshot?.projectFilesStatus?.status;
  const projectFilesBusy =
    projectFileStatus === "choosing" ||
    projectFileStatus === "opening" ||
    projectFileStatus === "saving";
  const connectionDisabled =
    !hasLease ||
    projectFilesBusy ||
    state.status !== "connected" ||
    state.isBusy ||
    !!snapshot?.preparingSample ||
    !!state.pendingCommand;

  const disabled = connectionDisabled || !!snapshot?.recoveryRequired;
  const globalSoundDisabled =
    disabled ||
    !!snapshot?.pluginHostError ||
    (snapshot?.locks?.length ?? 0) > 0;

  useEffect(() => {
    if (!hasLease) return;
    void controller.reconnect();
    const timer = window.setInterval(() => {
      void controller.poll();
    }, 750);
    return () => window.clearInterval(timer);
  }, [controller, hasLease]);

  function openConnection() {
    setConnectionOpen(true);
    requestAnimationFrame(() => pairingInput.current?.focus());
  }
  const connected = state.status === "connected";
  const exportStatus = snapshot?.exportStatus;
  const preparing = !!snapshot?.preparingSample;
  const saving =
    exportStatus?.status === "rendering" ||
    exportStatus?.status === "choosing" ||
    projectFilesBusy;

  return (
    <main className="studio">
      <header className="studio-header">
        <button
          className="wordmark"
          onClick={() => setStage("sample")}
          aria-label="Ayotbi 샘플 화면"
        >
          ayotbi<span>STUDIO</span>
        </button>
        <div className="header-connection">
          <span
            className={`status ${connected ? "connected" : ""}`}
            role="status"
          >
            <i />
            {statusLabels[state.status]}
          </span>
          <button
            className="subtle"
            aria-controls="bridge-connection"
            aria-expanded={connectionOpen}
            onClick={() =>
              connectionOpen ? setConnectionOpen(false) : openConnection()
            }
          >
            연결 설정
          </button>
        </div>
      </header>
      <section className="studio-heading">
        <div>
          <p className="eyebrow">YOUR MUSIC WORKSPACE</p>
          <h1>내 음악 작업실</h1>
        </div>
        <p>샘플을 가져오고, 패턴을 만들고, 내 소리로 저장하세요.</p>
      </section>
      {!connected && (
        <section className="connection-guide" aria-labelledby="start-title">
          <div>
            <h2 id="start-title">
              PC 브리지를 연결하면 제작을 시작할 수 있어요.
            </h2>
            <p>
              작업 화면은 지금 둘러볼 수 있어요. 소리 가져오기와 재생은 연결 후
              사용할 수 있어요.
            </p>
            <ol>
              <li>이 컴퓨터에서 Audio Bridge 앱 실행</li>
              <li>앱에 표시된 8자리 연결 코드 입력</li>
              <li>브라우저의 로컬 접근 알림 허용</li>
            </ol>
          </div>
          <button onClick={openConnection}>연결 코드 입력</button>
        </section>
      )}
      <details
        className="connection-settings"
        id="bridge-connection"
        open={connectionOpen}
        onToggle={(event) => setConnectionOpen(event.currentTarget.open)}
      >
        <summary>
          PC 연결 설정
          <span>{snapshot?.audioDevice || "앱 연결 · 출력 장치 · 도움말"}</span>
        </summary>
        <div className="connection-body">
          <div>
            <h2>Audio Bridge 연결</h2>
            <p>이 컴퓨터의 브리지 앱에 표시된 코드를 입력하세요.</p>
            <form
              onSubmit={(event) => {
                event.preventDefault();
                void controller.pair({ code }).then(() => {
                  setCode("");
                  if (controller.getSnapshot().status === "connected")
                    setConnectionOpen(false);
                });
              }}
            >
              <label htmlFor="pairing-code">브리지 연결 코드</label>
              <div className="pairing-row">
                <input
                  ref={pairingInput}
                  id="pairing-code"
                  type="password"
                  inputMode="numeric"
                  autoComplete="off"
                  minLength={8}
                  maxLength={8}
                  pattern="[0-9]{8}"
                  required
                  placeholder="8자리 코드"
                  value={code}
                  disabled={!hasLease || state.isBusy}
                  onChange={(event) => setCode(event.currentTarget.value)}
                />
                <button
                  disabled={!hasLease || state.isBusy || code.length !== 8}
                >
                  연결 승인
                </button>
              </div>
            </form>
            <button
              className="text-button"
              disabled={!hasLease || state.isBusy}
              onClick={() => {
                void controller.reconnect();
              }}
            >
              연결 상태 다시 확인 ↗
            </button>
          </div>
          <div className="connection-help">
            <h3>연결이 안 될 때</h3>
            <p>
              브리지 앱을 실행하고, 앱의 허용 사이트가 현재 웹 주소와 같은지
              확인하세요. Chrome의 로컬 접근 알림이 나오면 허용해 주세요.
            </p>
            <p>
              소리는 웹이 아닌 PC의 출력 장치에서 나요. 연결 해제는 브리지
              앱에서 할 수 있어요.
            </p>
            <details className="diagnostics">
              <summary>연결 진단 보기</summary>
              <dl>
                <dt>연결 상태</dt>
                <dd>{statusLabels[state.status]}</dd>
                <dt>출력 장치</dt>
                <dd>{snapshot?.audioDevice || "연결 후 확인"}</dd>
                <dt>프로젝트 ID</dt>
                <dd>{snapshot?.projectId ?? "-"}</dd>
                <dt>프로젝트 리비전</dt>
                <dd>{snapshot?.revision ?? "-"}</dd>
                <dt>브리지 계약 버전</dt>
                <dd>{snapshot?.protocolVersion ?? "-"}</dd>
                <dt>최근 WAV 리비전</dt>
                <dd>
                  {exportStatus && "sourceRevision" in exportStatus
                    ? exportStatus.sourceRevision
                    : "-"}
                </dd>
                <dt>최근 백업 리비전</dt>
                <dd>
                  {snapshot?.projectFilesStatus &&
                  "sourceRevision" in snapshot.projectFilesStatus
                    ? snapshot.projectFilesStatus.sourceRevision
                    : "-"}
                </dd>
              </dl>
            </details>
          </div>
        </div>
      </details>
      {!hasLease && (
        <p className="notice" role="status">
          이 탭의 편집 권한을 확인하고 있어요. 다른 Ayotbi 탭이 열려 있다면 닫은
          뒤 다시 연결해 주세요.
        </p>
      )}
      {snapshot?.recoveryRequired && (
        <p className="notice" role="alert">
          저장 상태를 확인하지 못해 편집을 멈췄어요. 저장 화면에서 정상 백업을
          열어 복구해 주세요. 마지막 저장 파일은 보존돼요.
        </p>
      )}
      {snapshot?.pluginHostError && (
        <p className="notice" role="alert">
          플러그인 호스트가 응답하지 않아 재생을 멈췄어요. 기존 저장 상태는
          보존했어요. 브리지 앱을 다시 실행하거나, 고정이 없는 플러그인을 제거한
          뒤 다시 선택해 주세요.
        </p>
      )}
      <div className="studio-playback">
        <div className="transport">
          <button
            disabled={
              disabled ||
              !!snapshot?.playing ||
              !!snapshot?.pluginHostError ||
              !hasPlaybackContent ||
              !snapshot?.audioDevice
            }
            onClick={() => {
              void controller.execute({ type: "transport.play" });
            }}
          >
            ▶ 재생
          </button>
          <button
            disabled={!hasLease || !state.canStopPlayback || state.isStopping}
            aria-busy={state.isStopping}
            onClick={() => {
              void controller.stopPlayback();
            }}
          >
            ■ 정지
          </button>
          <span>소리는 PC 오디오 장치로 출력돼요.</span>
          <button
            className="text-button"
            disabled={disabled || !snapshot?.canUndo}
            onClick={() => {
              void controller.execute({ type: "project.undo" });
            }}
          >
            ↶ 되돌리기
          </button>
          <button
            className="text-button"
            disabled={disabled || !snapshot?.canRedo}
            onClick={() => {
              void controller.execute({ type: "project.redo" });
            }}
          >
            ↷ 다시 실행
          </button>
        </div>

        <p className="playback-context">
          {state.uploadProgress !== null
            ? `샘플 가져오는 중 · ${state.uploadProgress}%`
            : preparing
              ? "소리 준비 중 · 정지는 계속 사용할 수 있어요."
              : saving
                ? "파일 저장 작업 중"
                : connected
                  ? snapshot?.sequence?.enabled
                    ? `8마디 패턴 · ${snapshot.sequence.tempoBpm} BPM`
                    : "샘플 미리듣기"
                  : "PC 연결을 기다리고 있어요."}
        </p>
      </div>
      {state.stopMessage && (
        <p className="notice" role="status">
          {state.stopMessage}
        </p>
      )}
      {(state.error || snapshot?.lastError) && (
        <p className="notice" role="alert">
          {state.error || snapshot?.lastError}
        </p>
      )}
      {state.pendingCommand && (
        <div className="notice" role="alert">
          <strong>이전 명령의 처리 결과를 확인해야 해요.</strong>
          <p>
            연결 상태를 다시 확인하면 같은 명령 ID로 결과를 조회해요. 기록이
            없을 때만 같은 ID로 재전송할 수 있어요.
          </p>
          <button
            disabled={!hasLease || state.isBusy}
            onClick={() => {
              void controller.retryPending();
            }}
          >
            같은 명령 ID로 재전송
          </button>
        </div>
      )}

      <StudioNavigation active={stage} onChange={setStage} />
      <div className="studio-panels">
        <StudioPanel stage="sample" active={stage}>
          <section className="panel sample">
            <div className="section-title">
              <div>
                <p className="eyebrow">SAMPLE EDITOR</p>
                <h2>{snapshot?.sample?.name || "첫 샘플을 가져오세요"}</h2>
              </div>
              <button
                disabled={disabled}
                className="subtle"
                onClick={() => {
                  void controller.execute({ type: "sample.choose" });
                }}
              >
                WAV 선택
              </button>
            </div>
            <SampleImport
              disabled={disabled}
              progress={state.uploadProgress}
              onImport={(file) => {
                void controller.uploadSample(file);
              }}
            />
            {snapshot?.sample ? (
              <>
                <Waveform peaks={snapshot.sample.waveform} />
                <p className="sample-meta">
                  48 kHz · {snapshot.sample.duration.toFixed(2)}초 · 편집된 소리
                </p>
              </>
            ) : (
              <div className="empty-wave">
                <span>＋</span>
                <p>
                  샘플을 가져오면 파형이 보여요.
                  <br />
                  PC의 파일 선택기에서 직접 고를 수 있어요.
                </p>
              </div>
            )}
            {snapshot?.sample?.edits && snapshot.sample.originalFrames && (
              <SampleEditor
                key={JSON.stringify([
                  snapshot.sample.name,
                  snapshot.sample.originalFrames,
                  snapshot.sample.edits,
                ])}
                edits={snapshot.sample.edits}
                originalFrames={snapshot.sample.originalFrames}
                disabled={disabled}
                onApply={(edits) => {
                  void controller.execute({ type: "sample.setEdits", edits });
                }}
              />
            )}
          </section>
        </StudioPanel>
        <StudioPanel stage="pattern" active={stage}>
          {!snapshot?.sequence && (
            <section className="panel stage-empty">
              <h2>패드로 8마디를 만들어요.</h2>
              <p>
                PC를 연결하고 샘플을 가져오면 패드와 타임라인을 편집할 수
                있어요.
              </p>
              <button className="subtle" onClick={() => setStage("sample")}>
                샘플 화면으로
              </button>
            </section>
          )}
          {snapshot?.sequence && (
            <PadSequencer
              sequence={snapshot.sequence}
              locks={snapshot.locks}
              currentStep={snapshot.sequenceStep ?? 0}
              currentAsset={
                snapshot.sample?.assetId && snapshot.sample.edits
                  ? {
                      assetId: snapshot.sample.assetId,
                      name: snapshot.sample.name,
                      edits: snapshot.sample.edits,
                    }
                  : null
              }
              disabled={disabled}
              onExecute={(operation) => {
                void controller.execute(operation);
              }}
            />
          )}
          {snapshot?.locks && (
            <IntentLockPanel
              locks={snapshot.locks}
              sequence={snapshot.sequence}
              disabled={disabled}
              onExecute={(operation) => {
                void controller.execute(operation);
              }}
            />
          )}
        </StudioPanel>
        <StudioPanel stage="mixer" active={stage}>
          {snapshot && (
            <section className="panel master-output">
              <h2>전체 출력 볼륨</h2>
              <p>트랙을 합친 마지막 소리 크기를 조절해요.</p>
              <ValueControl
                label="출력 볼륨"
                value={snapshot.outputGain}
                disabled={globalSoundDisabled}
                onApply={(value) => {
                  void controller.execute({ type: "output.setGain", value });
                }}
              />
            </section>
          )}
          {snapshot?.mixer && (
            <TrackMixer
              mixer={snapshot.mixer}
              disabled={disabled}
              onExecute={(operation) => {
                void controller.execute(operation);
              }}
            />
          )}
          {snapshot && (!snapshot.mixer || plugin) && (
            <section className="panel plugin">
              <div className="section-title">
                <div>
                  <p className="eyebrow">MASTER EFFECT</p>
                  <h2>{plugin?.name || "내 플러그인으로 소리 다듬기"}</h2>
                </div>
                <button
                  disabled={disabled}
                  className="subtle"
                  onClick={() => {
                    void controller.execute({ type: "plugin.choose" });
                  }}
                >
                  VST3 선택
                </button>
              </div>
              {plugin ? (
                <>
                  <p>
                    {plugin.manufacturer} · {plugin.version}
                  </p>
                  <div className="plugin-actions">
                    <button
                      disabled={disabled}
                      className="subtle"
                      onClick={() => {
                        void controller.execute({ type: "plugin.openEditor" });
                      }}
                    >
                      플러그인 창 열기 ↗
                    </button>
                    <button
                      disabled={disabled}
                      className="subtle"
                      onClick={() => {
                        void controller.execute({
                          type: "plugin.setBypass",
                          bypassed: !plugin.bypassed,
                        });
                      }}
                    >
                      {plugin.bypassed ? "이펙트 적용" : "바이패스"}
                    </button>
                    <button
                      className="text-button"
                      disabled={disabled}
                      onClick={() => {
                        void controller.execute({ type: "plugin.remove" });
                      }}
                    >
                      마스터 이펙트 제거
                    </button>
                  </div>
                  <label className="parameter-select">
                    공개 파라미터
                    <select
                      value={parameterIndex}
                      onChange={(event) =>
                        setParameterIndex(Number(event.currentTarget.value))
                      }
                    >
                      {plugin.parameters.map((entry, index) => (
                        <option key={entry.index} value={index}>
                          {entry.name}
                        </option>
                      ))}
                    </select>
                  </label>
                  {parameter && (
                    <ValueControl
                      key={`${plugin.name}-${parameter.index}`}
                      label={parameter.name}
                      value={parameter.value}
                      disabled={disabled}
                      onApply={(value) => {
                        void controller.execute({
                          type: "plugin.setParameter",
                          index: parameter.index,
                          value,
                        });
                      }}
                    />
                  )}
                </>
              ) : (
                <p className="plugin-empty">
                  설치·인증된 스테레오 VST3 이펙트 한 개를 연결해요. 제조사 고유
                  화면은 PC 창으로 열려요.
                </p>
              )}
            </section>
          )}

          {!snapshot && (
            <section className="panel stage-empty">
              <h2>트랙마다 소리를 다듬어요.</h2>
              <p>
                PC를 연결하면 8개 트랙의 볼륨·좌우·음소거와 설치된 이펙트를
                조절할 수 있어요.
              </p>
            </section>
          )}
        </StudioPanel>
        <StudioPanel stage="ideas" active={stage}>
          <ChatPanel
            snapshot={snapshot}
            disabled={disabled || !!snapshot?.pluginHostError}
            onApply={(plan) => {
              void controller.execute({ type: "project.applyAiPlan", plan });
            }}
          />
          {snapshot?.sequence && (
            <BranchSampler
              snapshot={snapshot}
              disabled={disabled}
              onExecute={(operation) => {
                void controller.execute(operation);
              }}
            />
          )}

          {!snapshot?.sequence && (
            <section className="panel stage-empty">
              <h2>세 가지 리듬 비교</h2>
              <p>
                패턴을 준비하면 원래 소리를 유지하면서 세 후보를 듣고 하나를
                고를 수 있어요.
              </p>
              <button className="subtle" onClick={() => setStage("pattern")}>
                패턴 화면으로
              </button>
            </section>
          )}
        </StudioPanel>
        <StudioPanel stage="save" active={stage}>
          <div className="stage-introduction">
            <h2>다시 이어서 만들거나, 소리를 공유하세요.</h2>
            <p>
              프로젝트 파일에는 원본과 편집 이력이, WAV에는 지금 만든 소리가
              담겨요.
            </p>
          </div>
          <ProjectDocumentPanel
            snapshot={snapshot}
            disabled={disabled}
            openDisabled={connectionDisabled}
            onOperation={(operation) => {
              void controller.execute(operation);
            }}
          />
          <ProjectFiles
            snapshot={snapshot}
            disabled={connectionDisabled}
            onSave={() => {
              void controller.execute({ type: "project.savePackage" });
            }}
            onOpen={() => {
              void controller.execute({ type: "project.openPackage" });
            }}
          />
          <ExportPanel
            snapshot={snapshot}
            disabled={disabled}
            onExport={() => {
              void controller.execute({ type: "project.exportWav" });
            }}
          />
        </StudioPanel>
      </div>
      <footer>
        <span>AYOTBI STUDIO</span>
        <p>오디오 처리와 작업 저장은 이 컴퓨터의 Audio Bridge가 담당해요.</p>
      </footer>
    </main>
  );
}
