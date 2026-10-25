import { useState } from "react";

export function SampleImport({
  disabled,
  progress,
  onImport,
}: {
  disabled: boolean;
  progress: number | null;
  onImport: (file: File) => void;
}) {
  const [isDragging, setIsDragging] = useState(false);
  const [error, setError] = useState("");

  function importFiles(files: FileList | null) {
    if (disabled || !files) return;
    if (files.length !== 1 || !files[0]) {
      setError("WAV 파일 하나씩 가져와 주세요.");
      return;
    }
    setError("");
    onImport(files[0]);
  }

  return (
    <div
      className={`sample-import ${isDragging ? "dragging" : ""}`}
      onDragOver={(event) => {
        event.preventDefault();
        if (!disabled) setIsDragging(true);
      }}
      onDragLeave={() => setIsDragging(false)}
      onDrop={(event) => {
        event.preventDefault();
        setIsDragging(false);
        importFiles(event.dataTransfer.files);
      }}
    >
      <label>
        {progress === null
          ? "WAV 파일을 여기에 놓거나 선택하세요"
          : `이 컴퓨터의 브리지로 가져오는 중 · ${progress}%`}
        <input
          type="file"
          accept=".wav,audio/wav"
          disabled={disabled}
          aria-label="웹에서 WAV 가져오기"
          onChange={(event) => {
            importFiles(event.currentTarget.files);
            event.currentTarget.value = "";
          }}
        />
      </label>
      <p className="footnote">
        48kHz WAV · 최대 120초 / 64MB · 원본을 프로젝트에 보관해요.
      </p>
      {error && <p role="alert">{error}</p>}
    </div>
  );
}
