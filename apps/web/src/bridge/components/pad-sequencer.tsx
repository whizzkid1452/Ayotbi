import { useState } from "react";
import type {
  CommandOperation,
  SequenceSnapshot,
  IntentLockTarget,
  SampleEdits,
} from "@ayotbi/protocol";
import {
  IntentLockButton,
  isIntentLocked,
  isIntentTrackLocked,
} from "./intent-lock-controls";

export function PadSequencer({
  sequence,
  locks = [],
  currentStep,
  currentAsset,
  disabled,
  onExecute,
}: {
  sequence: SequenceSnapshot;
  locks?: IntentLockTarget[];
  currentStep: number;
  currentAsset: { assetId: string; name: string; edits: SampleEdits } | null;
  disabled: boolean;
  onExecute: (operation: CommandOperation) => void;
}) {
  const [selectedPad, setSelectedPad] = useState(0);
  const [selectedBar, setSelectedBar] = useState(0);
  const [tempo, setTempo] = useState("");
  const [selectedClip, setSelectedClip] = useState("");
  const [clipTrack, setClipTrack] = useState(1);
  const [clipStart, setClipStart] = useState(0);
  const [clipLength, setClipLength] = useState(16);
  const pad = sequence.pads[selectedPad];
  const existingClip = sequence.clips.find(
    (clip) => clip.clipId === selectedClip,
  );

  const padProtected =
    isIntentLocked(locks, { type: "pad", id: `pad-${selectedPad}` }) ||
    isIntentLocked(locks, { type: "track", id: "sampler" });
  const clipProtected =
    !!existingClip &&
    (isIntentLocked(locks, { type: "clip", id: existingClip.clipId }) ||
      isIntentTrackLocked(locks, existingClip.trackIndex));
  const destinationProtected = isIntentTrackLocked(locks, clipTrack);
  const globalProtected = locks.length > 0;
  return (
    <section className="panel sequencer">
      <div className="section-title">
        <div>
          <p className="eyebrow">04 · EIGHT BAR STUDIO</p>
          <h2>패드와 8마디 패턴</h2>
        </div>
        <button
          disabled={disabled || globalProtected}
          className="subtle"
          aria-pressed={sequence.enabled}
          onClick={() =>
            onExecute({
              type: "sequence.setEnabled",
              enabled: !sequence.enabled,
            })
          }
        >
          {sequence.enabled ? "8마디 패턴 모드" : "샘플 미리듣기 모드"}
        </button>
      </div>
      <p className="footnote">
        편집한 소리를 패드에 할당하고 스텝을 눌러 비트를 만드세요. 패턴
        모드에서는 8마디를 반복해요.
      </p>
      <form
        className="sequence-tempo"
        onSubmit={(event) => {
          event.preventDefault();
          onExecute({
            type: "sequence.setTempo",
            tempoBpm: Number(tempo || sequence.tempoBpm),
          });
          setTempo("");
        }}
      >
        <label>
          템포 · BPM
          <input
            type="number"
            min="20"
            max="300"
            step="0.01"
            required
            disabled={disabled || globalProtected}
            value={tempo || sequence.tempoBpm}
            onChange={(event) => setTempo(event.currentTarget.value)}
          />
        </label>
        <button disabled={disabled || globalProtected} className="subtle">
          템포 적용
        </button>
        <span>
          4/4 · 16분음표 · 현재 {Math.floor(currentStep / 16) + 1}마디
        </span>
      </form>
      <div className="pad-grid" aria-label="16개 샘플 패드">
        {sequence.pads.map((entry, index) => (
          <button
            key={index}
            className={selectedPad === index ? "selected" : "subtle"}
            aria-pressed={selectedPad === index}
            onClick={() => setSelectedPad(index)}
          >
            패드 {String(index + 1).padStart(2, "0")}
            <small>
              {entry.assetId
                ? entry.edits
                  ? "편집 소리"
                  : "원본 소리"
                : "비어 있음"}
            </small>
          </button>
        ))}
      </div>
      <div className="plugin-actions">
        <button
          disabled={disabled || padProtected || !currentAsset}
          className="subtle"
          onClick={() => {
            if (currentAsset)
              onExecute({
                type: "sequence.assignPad",
                padIndex: selectedPad,
                assetId: currentAsset.assetId,
                edits: currentAsset.edits,
              });
          }}
        >
          현재 편집 소리 → 패드 {selectedPad + 1}
        </button>
        <button
          disabled={disabled || padProtected || !pad?.assetId}
          className="text-button"
          onClick={() =>
            onExecute({ type: "sequence.clearPad", padIndex: selectedPad })
          }
        >
          패드 비우기
        </button>
        <IntentLockButton
          target={{ type: "pad", id: `pad-${selectedPad}` }}
          locks={locks}
          disabled={disabled}
          onExecute={onExecute}
        />
      </div>
      <nav className="bar-tabs" aria-label="편집할 마디">
        {Array.from({ length: 8 }, (_, index) => (
          <button
            key={index}
            className={selectedBar === index ? "selected" : "subtle"}
            aria-pressed={selectedBar === index}
            onClick={() => setSelectedBar(index)}
          >
            {index + 1}마디
          </button>
        ))}
      </nav>
      <div
        className="step-grid"
        aria-label={`패드 ${selectedPad + 1}의 ${selectedBar + 1}마디 스텝`}
      >
        {Array.from({ length: 16 }, (_, index) => {
          const step = selectedBar * 16 + index;
          const active = (pad?.steps[step] ?? 0) > 0;
          return (
            <button
              key={step}
              disabled={disabled || padProtected || !pad?.assetId}
              className={`${active ? "selected" : "subtle"} ${sequence.enabled && currentStep === step ? "playhead" : ""}`}
              aria-pressed={active}
              aria-label={`${step + 1}번 스텝`}
              onClick={() =>
                onExecute({
                  type: "sequence.setStep",
                  padIndex: selectedPad,
                  step,
                  velocity: active ? 0 : 0.8,
                })
              }
            >
              {index + 1}
            </button>
          );
        })}
      </div>
      <h3>오디오 클립 배치</h3>
      <div
        className="clip-timeline"
        aria-label="7개 오디오 트랙의 8마디 타임라인"
      >
        {Array.from({ length: 7 }, (_, index) => index + 1).map((track) => (
          <div className="clip-track" key={track}>
            <span>오디오 {track}</span>
            <div className="clip-lane">
              {sequence.clips
                .filter((clip) => clip.trackIndex === track)
                .map((clip) => (
                  <button
                    key={clip.clipId}
                    className="clip-block"
                    aria-label={`오디오 ${track} 클립 편집`}
                    style={{
                      left: `${clip.startTick / 307.2}%`,
                      width: `${clip.lengthTicks / 307.2}%`,
                    }}
                    onClick={() => {
                      setSelectedClip(clip.clipId);
                      setClipTrack(clip.trackIndex);
                      setClipStart(clip.startTick / 240);
                      setClipLength(clip.lengthTicks / 240);
                    }}
                  >
                    클립
                  </button>
                ))}
            </div>
          </div>
        ))}
      </div>
      <form
        className="clip-placement"
        onSubmit={(event) => {
          event.preventDefault();
          const assetId = existingClip?.assetId ?? currentAsset?.assetId;
          if (!assetId) return;
          const clipId = selectedClip || crypto.randomUUID();
          onExecute({
            type: "sequence.placeClip",
            clipId,
            assetId,
            trackIndex: clipTrack,
            startTick: clipStart * 240,
            lengthTicks: clipLength * 240,
            edits: existingClip
              ? (existingClip.edits ?? null)
              : (currentAsset?.edits ?? null),
          });
        }}
      >
        <label>
          트랙
          <select
            aria-label="트랙"
            disabled={disabled}
            value={clipTrack}
            onChange={(event) =>
              setClipTrack(Number(event.currentTarget.value))
            }
          >
            {Array.from({ length: 7 }, (_, index) => (
              <option key={index} value={index + 1}>
                오디오 {index + 1}
              </option>
            ))}
          </select>
        </label>
        <label>
          시작 스텝
          <input
            type="number"
            min="1"
            max="128"
            step="1"
            required
            disabled={disabled}
            value={clipStart + 1}
            onChange={(event) =>
              setClipStart(Number(event.currentTarget.value) - 1)
            }
          />
        </label>
        <label>
          길이 · 스텝
          <input
            type="number"
            min="1"
            max={128 - clipStart}
            step="1"
            required
            disabled={disabled}
            value={clipLength}
            onChange={(event) =>
              setClipLength(Number(event.currentTarget.value))
            }
          />
        </label>
        <button
          className="subtle"
          disabled={
            disabled ||
            clipProtected ||
            destinationProtected ||
            (!existingClip && !currentAsset)
          }
        >
          {existingClip ? "클립 이동·길이 적용" : "현재 편집 소리 클립 추가"}
        </button>
        {existingClip && currentAsset && (
          <button
            type="button"
            disabled={disabled}
            className="subtle"
            onClick={() =>
              onExecute({
                type: "sequence.placeClip",
                clipId: existingClip.clipId,
                assetId: currentAsset.assetId,
                trackIndex: existingClip.trackIndex,
                startTick: existingClip.startTick,
                lengthTicks: existingClip.lengthTicks,
                edits: currentAsset.edits,
              })
            }
          >
            선택한 클립을 현재 편집 소리로 교체
          </button>
        )}
        {existingClip && (
          <button
            type="button"
            className="text-button"
            disabled={disabled || clipProtected}
            onClick={() => {
              onExecute({
                type: "sequence.removeClip",
                clipId: existingClip.clipId,
              });
              setSelectedClip("");
            }}
          >
            클립 삭제
          </button>
        )}
        {existingClip && (
          <IntentLockButton
            target={{ type: "clip", id: existingClip.clipId }}
            locks={locks}
            disabled={disabled}
            onExecute={onExecute}
          />
        )}
        <button
          type="button"
          className="text-button"
          onClick={() => setSelectedClip("")}
        >
          새 클립
        </button>
      </form>
      <p className="footnote">
        1마디는 16스텝이에요. 패드는 새 스텝에서 다시 시작하고, 클립은 배치한
        길이 안에서 편집한 소리를 한 번 재생해요. 최대 128클립을 보관해요.
      </p>
    </section>
  );
}
