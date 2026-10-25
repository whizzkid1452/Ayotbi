import type {
  CommandOperation,
  IntentLockTarget,
  SequenceSnapshot,
} from "@ayotbi/protocol";

const TRACK_IDS = [
  "sampler",
  "audio-1",
  "audio-2",
  "audio-3",
  "audio-4",
  "audio-5",
  "audio-6",
  "audio-7",
] as const;

export function isIntentLocked(
  locks: IntentLockTarget[],
  target: IntentLockTarget,
) {
  return locks.some(
    (lock) => lock.type === target.type && lock.id === target.id,
  );
}

export function isIntentTrackLocked(
  locks: IntentLockTarget[],
  trackIndex: number,
) {
  const id = TRACK_IDS[trackIndex];
  return id ? isIntentLocked(locks, { type: "track", id }) : true;
}

export function IntentLockButton({
  target,
  locks,
  disabled,
  label,
  onExecute,
}: {
  target: IntentLockTarget;
  locks: IntentLockTarget[];
  disabled: boolean;
  label?: string;
  onExecute: (operation: CommandOperation) => void;
}) {
  const locked = isIntentLocked(locks, target);
  const targetLabel =
    label ??
    (target.type === "pad"
      ? `패드 ${Number(target.id.slice(4)) + 1}`
      : target.type === "track"
        ? target.id === "sampler"
          ? "샘플러 트랙"
          : `오디오 ${target.id.slice(6)} 트랙`
        : "선택한 클립");
  return (
    <button
      type="button"
      className="subtle intent-lock"
      disabled={disabled}
      aria-pressed={locked}
      aria-label={`${targetLabel} ${locked ? "고정 해제" : "소리 고정"}`}
      onClick={() => onExecute({ type: "lock.set", target, locked: !locked })}
    >
      {locked ? "고정 해제" : "소리 고정"}
    </button>
  );
}

export function IntentLockPanel({
  locks,
  sequence,
  disabled,
  onExecute,
}: {
  locks: IntentLockTarget[];
  sequence?: SequenceSnapshot;
  disabled: boolean;
  onExecute: (operation: CommandOperation) => void;
}) {
  function label(target: IntentLockTarget) {
    if (target.type === "track")
      return target.id === "sampler"
        ? "샘플러 트랙"
        : `오디오 ${target.id.slice(6)} 트랙`;
    if (target.type === "pad") return `패드 ${Number(target.id.slice(4)) + 1}`;
    const index =
      sequence?.clips.findIndex((clip) => clip.clipId === target.id) ?? -1;
    return index >= 0 ? `클립 ${index + 1}` : "오디오 클립";
  }
  return (
    <section className="panel intent-lock-panel">
      <p className="eyebrow">INTENT LOCKS</p>
      <h2>좋은 소리는 고정해 두세요</h2>
      <p className="footnote">
        고정한 패드·클립·트랙의 편집을 브리지가 막아요. 템포·솔로·전체 볼륨·전체
        이펙트도 보호해요.
      </p>
      <div className="intent-track-grid">
        {TRACK_IDS.map((id) => ({ type: "track" as const, id })).map(
          (target) => (
            <div key={target.id}>
              <span>{label(target)}</span>
              <IntentLockButton
                target={target}
                label={label(target)}
                locks={locks}
                disabled={disabled}
                onExecute={onExecute}
              />
            </div>
          ),
        )}
      </div>
      {locks.length > 0 && (
        <ul className="intent-active-locks">
          {locks.map((target) => (
            <li key={`${target.type}:${target.id}`}>
              <span>{label(target)} 고정됨</span>
              <IntentLockButton
                target={target}
                label={label(target)}
                locks={locks}
                disabled={disabled}
                onExecute={onExecute}
              />
            </li>
          ))}
        </ul>
      )}
      <p className="footnote">
        패드·클립의 고정은 해당 편집 화면에서 설정할 수 있어요. 되돌리기·다시
        실행도 현재 고정을 유지해요. 고정한 소리를 바꾸려면 먼저 직접
        해제하세요. 고정된 이펙트 창은 닫혀요.
      </p>
    </section>
  );
}
