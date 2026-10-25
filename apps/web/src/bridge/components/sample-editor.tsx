import { useState } from "react";
import { sampleEditsSchema, type SampleEdits } from "@ayotbi/protocol";
import "./sample-editor.css";

const SAMPLE_RATE = 48000;

export function SampleEditor({
  edits,
  originalFrames,
  disabled,
  onApply,
}: {
  edits: SampleEdits;
  originalFrames: number;
  disabled: boolean;
  onApply: (edits: SampleEdits) => void;
}) {
  const [error, setError] = useState("");
  return (
    <form
      className="sample-editor"
      onSubmit={(event) => {
        event.preventDefault();
        const fields = new FormData(event.currentTarget);
        const frames = (name: string) =>
          Math.round(Number(fields.get(name)) * SAMPLE_RATE);
        const parsed = sampleEditsSchema.safeParse({
          startFrame: frames("start"),
          endFrame: frames("end"),
          gain: Number(fields.get("gain")) / 100,
          reversed: fields.get("reversed") === "on",
          pitchSemitones: Number(fields.get("pitch")),
          timeStretch: Number(fields.get("stretch")) / 100,
          fadeInFrames: frames("fadeIn"),
          fadeOutFrames: frames("fadeOut"),
        });
        if (!parsed.success) {
          setError(
            parsed.error.issues[0]?.message ?? "편집 값을 확인해 주세요.",
          );
          return;
        }
        if (parsed.data.endFrame > originalFrames) {
          setError("끝 지점은 원본 길이를 넘을 수 없어요.");
          return;
        }
        setError("");
        onApply(parsed.data);
      }}
    >
      <fieldset disabled={disabled}>
        <legend>샘플 편집</legend>
        <p>원본은 보관해요. 적용 후 되돌리기로 이전 소리를 복구할 수 있어요.</p>
        <div className="sample-edit-fields">
          <label>
            시작 (초)
            <input
              name="start"
              type="number"
              min="0"
              max={originalFrames / SAMPLE_RATE}
              step="any"
              defaultValue={edits.startFrame / SAMPLE_RATE}
              required
            />
          </label>
          <label>
            끝 (초)
            <input
              name="end"
              type="number"
              min={1 / SAMPLE_RATE}
              max={originalFrames / SAMPLE_RATE}
              step="any"
              defaultValue={edits.endFrame / SAMPLE_RATE}
              required
            />
          </label>
          <label>
            샘플 볼륨 (%)
            <input
              name="gain"
              type="number"
              min="0"
              max="100"
              step="any"
              defaultValue={edits.gain * 100}
              required
            />
          </label>
          <label>
            음정 (반음)
            <input
              name="pitch"
              type="number"
              min="-24"
              max="24"
              step="any"
              defaultValue={edits.pitchSemitones}
              required
            />
          </label>
          <label>
            길이 (%)
            <input
              name="stretch"
              type="number"
              min="50"
              max="200"
              step="any"
              defaultValue={edits.timeStretch * 100}
              required
            />
          </label>
          <label>
            페이드 인 (초)
            <input
              name="fadeIn"
              type="number"
              min="0"
              step="any"
              defaultValue={edits.fadeInFrames / SAMPLE_RATE}
              required
            />
          </label>
          <label>
            페이드 아웃 (초)
            <input
              name="fadeOut"
              type="number"
              min="0"
              step="any"
              defaultValue={edits.fadeOutFrames / SAMPLE_RATE}
              required
            />
          </label>
        </div>
        <label className="sample-reverse">
          <input
            name="reversed"
            type="checkbox"
            defaultChecked={edits.reversed}
          />
          거꾸로 재생
        </label>
        {error && <p role="alert">{error}</p>}
        <div className="sample-edit-actions">
          <button className="subtle">샘플 편집 적용</button>
          <button
            type="button"
            className="text-button"
            onClick={() =>
              onApply({
                startFrame: 0,
                endFrame: originalFrames,
                gain: 1,
                reversed: false,
                pitchSemitones: 0,
                timeStretch: 1,
                fadeInFrames: 0,
                fadeOutFrames: 0,
              })
            }
          >
            원본으로
          </button>
        </div>
        <p className="footnote">
          음정과 길이는 따로 바뀌어요. 큰 변형이나 짧은 타격음은 소리 질감이
          달라질 수 있어요.
        </p>
      </fieldset>
    </form>
  );
}
