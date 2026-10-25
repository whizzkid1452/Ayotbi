import type { BridgeSnapshot } from "@ayotbi/protocol";

export function ExportPanel({
  snapshot,
  disabled,
  onExport,
}: {
  snapshot: BridgeSnapshot | null;
  disabled: boolean;
  onExport: () => void;
}) {
  const status = snapshot?.exportStatus;
  const sequence = snapshot?.sequence;
  const patternMode = !!sequence?.enabled;
  const hasContent = patternMode
    ? !!sequence &&
      (sequence.clips.length > 0 ||
        sequence.pads.some(
          (pad) => pad.assetId && pad.steps.some((velocity) => velocity > 0),
        ))
    : !!snapshot?.sample;
  const exporting =
    status?.status === "choosing" || status?.status === "rendering";
  return (
    <section className="panel export" aria-labelledby="export-title">
      <div className="section-title">
        <div>
          <p className="eyebrow">WAV EXPORT</p>
          <h2 id="export-title">지금 만든 소리 저장하기</h2>
        </div>
        <button
          disabled={disabled || !hasContent || exporting}
          onClick={onExport}
        >
          {exporting ? "저장 중…" : "WAV 내보내기"}
        </button>
      </div>
      <p>
        {patternMode
          ? `현재 ${sequence?.tempoBpm ?? 120} BPM의 8마디 패턴과 트랙 믹스, 이펙트 잔향을 저장해요.`
          : "편집한 샘플 한 번과 샘플러 트랙 믹스, 이펙트 잔향을 저장해요."}{" "}
        48 kHz · 24-bit 스테레오 WAV로 저장돼요.
      </p>
      <p>출력 볼륨과 바이패스도 반영돼요. 소리가 바뀌면 다시 내보내 주세요.</p>
      <div role="status" aria-live="polite">
        {status?.status === "choosing" && (
          <p>이 컴퓨터의 저장 창에서 위치를 선택해 주세요.</p>
        )}
        {status?.status === "rendering" && (
          <p>지금 작업한 소리를 저장하고 있어요.</p>
        )}
        {status?.status === "failed" && (
          <p className="notice">{status.message}</p>
        )}
        {status?.status === "succeeded" && (
          <>
            <p>
              {status.fileName} 저장 완료 · {(status.frames / 48000).toFixed(2)}
              초
            </p>
            {status.clippedSamples > 0 && (
              <p className="notice">
                소리 크기가 범위를 넘어 일부가 잘렸어요. 출력 볼륨을 낮춰 다시
                저장해 주세요.
              </p>
            )}
            <details className="result-details">
              <summary>저장 결과 자세히</summary>
              <p>
                최대 레벨{" "}
                {status.peak > 0
                  ? `${(20 * Math.log10(status.peak)).toFixed(1)} dBFS`
                  : "무음"}{" "}
                · 잘린 샘플 값 {status.clippedSamples.toLocaleString()}개 · 기준
                리비전 {status.sourceRevision}
              </p>
            </details>
            {status.tailTruncated && (
              <p className="notice">
                잔향이 10초 한도에 닿아 여기까지만 담았어요.
              </p>
            )}
          </>
        )}
      </div>
    </section>
  );
}
