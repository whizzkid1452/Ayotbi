import type { BridgeSnapshot } from "@ayotbi/protocol";

export function ProjectFiles({
  snapshot,
  disabled,
  onSave,
  onOpen,
}: {
  snapshot: BridgeSnapshot | null;
  disabled: boolean;
  onSave: () => void;
  onOpen: () => void;
}) {
  const status =
    snapshot?.projectFilesKind === "document-v2"
      ? null
      : snapshot?.projectFilesStatus;
  return (
    <section
      className="panel project-files"
      aria-labelledby="project-files-title"
    >
      <div className="section-title">
        <div>
          <p className="eyebrow">PROJECT BACKUP</p>
          <h2 id="project-files-title">작업 보관하고 다시 열기</h2>
        </div>
        <div className="plugin-actions">
          <button className="subtle" disabled={disabled} onClick={onOpen}>
            백업 열기
          </button>
          <button
            disabled={disabled || !!snapshot?.recoveryRequired}
            onClick={onSave}
          >
            프로젝트 보관
          </button>
        </div>
      </div>
      <p>
        원본 샘플과 편집·되돌리기 이력을 브리지 전용 .ayotbi 파일에 담아요.
        플러그인은 설치된 제품이 필요해요.
      </p>
      <div role="status" aria-live="polite">
        {status?.status === "choosing" && (
          <p>
            이 컴퓨터의 파일 창에서{" "}
            {status.action === "open" ? "열 백업을" : "보관할 위치를"} 선택해
            주세요.
          </p>
        )}
        {status?.status === "saving" && (
          <p>원본과 편집 이력을 확인해 보관하고 있어요.</p>
        )}
        {status?.status === "opening" && (
          <p>
            백업을 검사하고 소리를 준비하고 있어요. 이전 작업은 복구가 끝날
            때까지 유지돼요.
          </p>
        )}
        {status?.status === "failed" && (
          <p className="notice">{status.message}</p>
        )}
        {status?.status === "succeeded" && (
          <p>
            {status.fileName}{" "}
            {status.action === "save" ? "보관 완료" : "열기 완료"}
            {status.action === "open" &&
              " · 이전 프로젝트도 별도 백업으로 남겨뒀어요."}
          </p>
        )}
      </div>
    </section>
  );
}
