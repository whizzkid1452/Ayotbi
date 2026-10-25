import { useState, type FormEvent } from "react";
import type { BridgeSnapshot, CommandOperation } from "@ayotbi/protocol";
import { assetMetadataSchema } from "@ayotbi/protocol/project";

type Asset = NonNullable<BridgeSnapshot["assetMetadata"]>[number];
function AssetMetadataForm({
  asset,
  disabled,
  onOperation,
}: {
  asset: Asset;
  disabled: boolean;
  onOperation: (operation: CommandOperation) => void;
}) {
  const [basis, setBasis] = useState(asset.rights.basis);
  const [error, setError] = useState("");
  function submit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault();
    const form = new FormData(event.currentTarget);
    const bpm = String(form.get("bpm") ?? "").trim();
    const parsed = assetMetadataSchema.safeParse({
      sourceBpm: bpm ? Number(bpm) : null,
      rights: { basis, reference: String(form.get("reference") ?? "").trim() },
    });
    if (!parsed.success) {
      setError("원본 BPM은 20-300, 선택한 권리 근거의 참조를 확인해 주세요.");
      return;
    }
    setError("");
    onOperation({
      type: "asset.setMetadata",
      assetId: asset.assetId,
      metadata: parsed.data,
    });
  }
  return (
    <form onSubmit={submit} className="asset-metadata-form">
      <h3>{asset.name}</h3>
      <p>
        {asset.rights.basis === "unknown"
          ? "권리 근거 미확인"
          : "사용자가 입력한 권리 근거"}
      </p>
      <div className="package-options">
        <label>
          원본 BPM (선택)
          <input
            name="bpm"
            type="number"
            min="20"
            max="300"
            step="any"
            defaultValue={asset.sourceBpm ?? ""}
            disabled={disabled}
          />
        </label>
        <label>
          권리 근거
          <select
            value={basis}
            disabled={disabled}
            onChange={(event) => {
              const parsed =
                assetMetadataSchema.shape.rights.shape.basis.safeParse(
                  event.target.value,
                );
              if (parsed.success) setBasis(parsed.data);
            }}
          >
            <option value="unknown">미확인</option>
            <option value="generated">직접 생성</option>
            <option value="user-provided">사용자 제공</option>
            <option value="licensed">이용 허락 보유</option>
          </select>
        </label>
        <label>
          근거 참조
          <input
            name="reference"
            maxLength={1024}
            defaultValue={asset.rights.reference}
            disabled={disabled}
            placeholder="예: 직접 녹음한 날짜, 보관 중인 이용 허락 자료"
          />
        </label>
      </div>
      <button className="subtle" disabled={disabled}>
        자산 정보 저장
      </button>
      {error && (
        <p className="notice" role="alert">
          {error}
        </p>
      )}
    </form>
  );
}
export function ProjectDocumentPanel({
  snapshot,
  disabled,
  onOperation,
  openDisabled = disabled,
}: {
  snapshot: BridgeSnapshot | null;
  disabled: boolean;
  openDisabled?: boolean;
  onOperation: (operation: CommandOperation) => void;
}) {
  const editDisabled =
    disabled ||
    snapshot?.recoveryRequired === true ||
    !!snapshot?.pluginHostError;
  const status =
    snapshot?.projectFilesKind === "document-v2"
      ? snapshot.projectFilesStatus
      : null;
  return (
    <section
      className="panel project-document"
      aria-labelledby="document-title"
    >
      <div className="section-title">
        <div>
          <p className="eyebrow">PROJECT V2</p>
          <h2 id="document-title">프로젝트 파일로 옮기기</h2>
        </div>
        <div className="plugin-actions">
          <button
            className="subtle"
            disabled={openDisabled}
            onClick={() => onOperation({ type: "project.importDocument" })}
          >
            프로젝트 v2 열기
          </button>
          <button
            disabled={editDisabled}
            onClick={() => onOperation({ type: "project.exportDocument" })}
          >
            프로젝트 v2 내보내기
          </button>
        </div>
      </div>
      <p>
        원본·편집·전체 되돌리기 이력·이펙트 상태를 .ayotbi2 사본으로 보관해요.
        이펙트는 같은 제품과 버전이 설치되어 있어야 해요.
      </p>
      <p>
        미확인 권리 정보는 그대로 미확인으로 옮겨요. 입력한 근거는 사용권
        확인이나 공개 공유·재배포 승인이 아니에요.
      </p>
      <div role="status" aria-live="polite">
        {status?.status === "choosing" && (
          <p>이 컴퓨터의 파일 창에서 파일이나 저장 위치를 선택해 주세요.</p>
        )}
        {(status?.status === "saving" || status?.status === "opening") && (
          <p>
            원본과 문서·이력을 검사하고 있어요. 완료 전까지 이전 작업을
            보존해요.
          </p>
        )}
        {status?.status === "failed" && (
          <p className="notice">{status.message}</p>
        )}
        {status?.status === "succeeded" && (
          <p>
            {status.fileName}{" "}
            {status.action === "save"
              ? "내보내기 완료"
              : "열기 완료 · 이전 작업 폴더도 보존했어요."}
          </p>
        )}
      </div>
      <details>
        <summary>원본 BPM과 권리 근거 기록</summary>
        {!snapshot && (
          <p>PC를 연결하고 샘플을 가져오면 자산 정보를 기록할 수 있어요.</p>
        )}
        {snapshot && !snapshot.assetMetadata?.length && (
          <p>아직 가져온 원본이 없어요.</p>
        )}
        {snapshot?.assetMetadata?.map((asset) => (
          <AssetMetadataForm
            key={`${snapshot.projectId}:${asset.assetId}:${JSON.stringify(asset)}`}
            asset={asset}
            disabled={editDisabled}
            onOperation={onOperation}
          />
        ))}
      </details>
    </section>
  );
}
