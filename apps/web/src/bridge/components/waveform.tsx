export function Waveform({ peaks }: { peaks: number[] }) {
  return (
    <svg
      viewBox="0 0 768 180"
      role="img"
      aria-label="브리지에서 읽은 실제 샘플 파형"
    >
      <line
        x1="0"
        x2="768"
        y1="90"
        y2="90"
        stroke="currentColor"
        opacity="0.15"
      />
      {peaks.map((peak, index) => (
        <rect
          key={index}
          x={index * 6}
          y={90 - peak * 80}
          width="3"
          height={Math.max(2, peak * 160)}
          rx="1.5"
        />
      ))}
    </svg>
  );
}
