import { ChatPanel } from "./ai/chat-panel";
import { BranchSampler } from "./bridge/components/branch-sampler";
import { TrackMixer } from "./bridge/components/track-mixer";
import { useEffect, useState, useSyncExternalStore } from "react";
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
  const disabled =
    !hasLease ||
    projectFilesBusy ||
    state.status !== "connected" ||
    state.isBusy ||
    !!snapshot?.preparingSample ||
    !!state.pendingCommand;

  const globalSoundDisabled = disabled || (snapshot?.locks?.length ?? 0) > 0;

  useEffect(() => {
    if (!hasLease) return;
    void controller.reconnect();
    const timer = window.setInterval(() => {
      void controller.poll();
    }, 750);
    return () => window.clearInterval(timer);
  }, [controller, hasLease]);

  return (
    <main>
      <header>
        <a className="wordmark" href="/">
          ayotbi<span> AUDIO BRIDGE</span>
        </a>
        <span
          className={`status ${state.status === "connected" ? "connected" : ""}`}
          role="status"
        >
          <i />
          {statusLabels[state.status]}
        </span>
      </header>
      <section className="intro">
        <p className="eyebrow">PHASE 0 · CONNECTION LAB</p>
        <h1>
          웹에서 조절하고,
          <br />
          <span>내 PC에서 듣기.</span>
        </h1>
        <p>
          내 샘플과 설치된 플러그인을 연결하세요.
          <br />
          오디오 처리와 프로젝트 저장은 이 컴퓨터의 브리지가 담당해요.
        </p>
      </section>
      {!hasLease && (
        <p className="notice">
          편집 권한을 확인하고 있어요. 다른 Ayotbi 탭이 열려 있다면 해당 탭을
          닫은 뒤 새로고침해 주세요. 데스크톱 Chrome에서 사용하세요.
        </p>
      )}
      <div className="workspace">
        <section className="panel connection">
          <p className="eyebrow">01 · CONNECT</p>
          <h2>Audio Bridge 연결</h2>
          <p>
            브리지 앱에서 연결 코드를 확인하세요. 최초 연결 때 Chrome의 로컬
            접근 허용이 필요할 수 있어요.
          </p>
          <form
            onSubmit={(event) => {
              event.preventDefault();
              void controller.pair({ code });
              setCode("");
            }}
          >
            <label htmlFor="pairing-code">브리지 연결 코드</label>
            <div className="pairing-row">
              <input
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
              <button disabled={!hasLease || state.isBusy || code.length !== 8}>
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
          <dl>
            <dt>실행 위치</dt>
            <dd>이 컴퓨터</dd>
            <dt>출력 장치</dt>
            <dd>{snapshot?.audioDevice || "연결 후 확인"}</dd>
            <dt>프로젝트 리비전</dt>
            <dd>{snapshot?.revision ?? "-"}</dd>
          </dl>
          <p className="footnote">
            브리지의 허용 사이트가 현재 웹 주소와 같아야 해요. 연결 해제는
            브리지 앱에서 할 수 있어요.
          </p>
        </section>
        <div className="editor">
          <ChatPanel
            snapshot={snapshot}
            disabled={disabled}
            onApply={(plan) => {
              void controller.execute({ type: "project.applyAiPlan", plan });
            }}
          />
          <ProjectFiles
            snapshot={snapshot}
            disabled={disabled}
            onSave={() => {
              void controller.execute({ type: "project.savePackage" });
            }}
            onOpen={() => {
              void controller.execute({ type: "project.openPackage" });
            }}
          />
          <section className="panel sample">
            <div className="section-title">
              <div>
                <p className="eyebrow">02 · SAMPLE</p>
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
                  48kHz WAV · 최대 120초 / 64MB
                  <br />
                  PC의 파일 선택기에서 직접 고를 수 있어요.
                </p>
              </div>
            )}
            <div className="transport">
              <button
                disabled={
                  disabled || !hasPlaybackContent || !snapshot?.audioDevice
                }
                onClick={() => {
                  void controller.execute({
                    type: snapshot?.playing
                      ? "transport.stop"
                      : "transport.play",
                  });
                }}
              >
                {snapshot?.playing ? "■ 정지" : "▶ 재생"}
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
            <ValueControl
              label="출력 볼륨"
              value={snapshot?.outputGain ?? 0.2}
              disabled={globalSoundDisabled}
              onApply={(value) => {
                void controller.execute({ type: "output.setGain", value });
              }}
            />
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
          {snapshot?.mixer && (
            <TrackMixer
              mixer={snapshot.mixer}
              disabled={disabled}
              onExecute={(operation) => {
                void controller.execute(operation);
              }}
            />
          )}
          {(!snapshot?.mixer || plugin) && (
            <section className="panel plugin">
              <div className="section-title">
                <div>
                  <p className="eyebrow">03 · PLUGIN</p>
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
          {snapshot?.sequence && (
            <BranchSampler
              snapshot={snapshot}
              disabled={disabled}
              onExecute={(operation) => {
                void controller.execute(operation);
              }}
            />
          )}
          <ExportPanel
            snapshot={snapshot}
            disabled={disabled}
            onExport={() => {
              void controller.execute({ type: "project.exportWav" });
            }}
          />
        </div>
      </div>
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
      <footer>
        <span>AYOTBI · PHASE 0</span>
        <p>
          연결과 실제 오디오 처리를 확인하는 개발 버전이에요. UAD Native·HTTPS
          연결 검증은 아직 남아 있어요.
        </p>
      </footer>
    </main>
  );
}
