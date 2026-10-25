import { useState } from "react";
import type {
  CommandOperation,
  MixerSnapshot,
  MixerTrack,
} from "@ayotbi/protocol";
import { ValueControl } from "./value-control";
import "./track-mixer.css";

function TrackStrip({
  track,
  disabled,
  canInsert,
  onExecute,
}: {
  track: MixerTrack;
  disabled: boolean;
  canInsert: boolean;
  onExecute: (operation: CommandOperation) => void;
}) {
  const [parameterIndex, setParameterIndex] = useState(0);
  const plugin = track.plugin;
  const parameter = plugin?.parameters[parameterIndex];
  return (
    <article className="track-strip">
      <h3>
        {track.trackIndex === 0 ? "샘플러" : `오디오 ${track.trackIndex}`}
      </h3>
      <form
        key={JSON.stringify([track.gain, track.pan, track.muted, track.solo])}
        onSubmit={(event) => {
          event.preventDefault();
          const fields = new FormData(event.currentTarget);
          onExecute({
            type: "mixer.setTrack",
            trackIndex: track.trackIndex,
            gain: Number(fields.get("gain")) / 100,
            pan: Number(fields.get("pan")) / 100,
            muted: fields.get("muted") === "on",
            solo: fields.get("solo") === "on",
          });
        }}
      >
        <fieldset disabled={disabled}>
          <label>
            볼륨 (%)
            <input
              name="gain"
              type="number"
              min="0"
              max="100"
              step="any"
              defaultValue={Number((track.gain * 100).toFixed(3))}
              required
            />
          </label>
          <label>
            좌우 (-100 / +100)
            <input
              name="pan"
              type="number"
              min="-100"
              max="100"
              step="any"
              defaultValue={Number((track.pan * 100).toFixed(3))}
              required
            />
          </label>
          <div className="track-switches">
            <label>
              <input
                name="muted"
                type="checkbox"
                defaultChecked={track.muted}
              />
              음소거
            </label>
            <label>
              <input name="solo" type="checkbox" defaultChecked={track.solo} />
              솔로
            </label>
          </div>
          <button className="subtle">믹스 적용</button>
        </fieldset>
      </form>
      <p className="track-plugin-name">{plugin?.name ?? "이펙트 없음"}</p>
      <div className="track-plugin-actions">
        <button
          className="subtle"
          disabled={disabled || (!plugin && !canInsert)}
          onClick={() =>
            onExecute({
              type: "track.choosePlugin",
              trackIndex: track.trackIndex,
            })
          }
        >
          {plugin ? "VST3 바꾸기" : "VST3 넣기"}
        </button>
        {plugin && (
          <>
            <button
              className="text-button"
              disabled={disabled}
              onClick={() =>
                onExecute({
                  type: "track.openPluginEditor",
                  trackIndex: track.trackIndex,
                })
              }
            >
              플러그인 창 ↗
            </button>
            <button
              className="text-button"
              disabled={disabled}
              onClick={() =>
                onExecute({
                  type: "track.setPluginBypass",
                  trackIndex: track.trackIndex,
                  bypassed: !plugin.bypassed,
                })
              }
            >
              {plugin.bypassed ? "이펙트 적용" : "바이패스"}
            </button>
            <button
              className="text-button"
              disabled={disabled}
              onClick={() =>
                onExecute({
                  type: "track.removePlugin",
                  trackIndex: track.trackIndex,
                })
              }
            >
              이펙트 제거
            </button>
          </>
        )}
      </div>
      {plugin && (
        <>
          <p className="footnote">
            {plugin.manufacturer} · {plugin.version}
          </p>
          <label className="parameter-select">
            공개 파라미터
            <select
              value={parameterIndex}
              disabled={disabled}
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
              onApply={(value) =>
                onExecute({
                  type: "track.setPluginParameter",
                  trackIndex: track.trackIndex,
                  index: parameter.index,
                  value,
                })
              }
            />
          )}
          <p className="footnote">
            처리 지연 {(plugin.latencyFrames / 48).toFixed(1)} ms · 정렬 보정{" "}
            {(track.compensationFrames / 48).toFixed(1)} ms
          </p>
        </>
      )}
    </article>
  );
}

export function TrackMixer({
  mixer,
  disabled,
  onExecute,
}: {
  mixer: MixerSnapshot;
  disabled: boolean;
  onExecute: (operation: CommandOperation) => void;
}) {
  return (
    <section className="panel track-mixer">
      <p className="eyebrow">MIXER · 8 TRACKS</p>
      <h2>트랙마다 소리 다듬기</h2>
      <p>
        샘플러와 7개 오디오 트랙을 섞어요. 이펙트는 트랙당 하나, 전체{" "}
        {mixer.pluginCount}/4개를 사용 중이에요.
      </p>
      {mixer.legacyMaster && (
        <p className="notice">
          이전 프로젝트의 마스터 이펙트가 모든 트랙 뒤에서 처리되고 있어요. 전체
          4개 한도에 포함돼요.
        </p>
      )}
      {mixer.error && (
        <p role="alert" className="notice">
          {mixer.error}
        </p>
      )}
      <div className="track-mixer-grid">
        {mixer.tracks.map((track) => (
          <TrackStrip
            key={track.trackIndex}
            track={track}
            disabled={disabled}
            canInsert={mixer.pluginCount < 4}
            onExecute={onExecute}
          />
        ))}
      </div>
      <p className="footnote">
        좌우 중앙은 원래 스테레오 소리를 유지해요. 처리 지연이 서로 다른 트랙은
        같은 시점으로 맞춰져요.
      </p>
    </section>
  );
}
