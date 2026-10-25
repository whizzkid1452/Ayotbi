import { useState } from "react";
import type { BridgeSnapshot, CommandOperation } from "@ayotbi/protocol";
import "./branch-sampler.css";

export function BranchSampler({
  snapshot,
  disabled,
  onExecute,
}: {
  snapshot: BridgeSnapshot;
  disabled: boolean;
  onExecute: (operation: CommandOperation) => void;
}) {
  const [padIndex, setPadIndex] = useState(0);
  const [startBar, setStartBar] = useState(6);
  const [barCount, setBarCount] = useState(2);
  const [seed, setSeed] = useState(1);
  const branch = snapshot.branch;
  const rendering = branch?.status === "rendering";
  const stale =
    !!branch &&
    (branch.projectId !== snapshot.projectId ||
      branch.baselineRevision !== snapshot.revision);
  const protectedPad = snapshot.locks?.some(
    (lock) =>
      (lock.type === "track" && lock.id === "sampler") ||
      (lock.type === "pad" && lock.id === `pad-${padIndex}`),
  );
  const selectedPad = snapshot.sequence?.pads[padIndex];
  const hasPattern =
    selectedPad?.assetId &&
    selectedPad.steps
      .slice(startBar * 16, (startBar + barCount) * 16)
      .filter((step) => step > 0).length >= 2;
  return (
    <section className="panel branch-sampler" aria-labelledby="branch-title">
      <p className="eyebrow">BRANCH SAMPLER</p>
      <h2 id="branch-title">세 가지 리듬 들어보기</h2>
      <p>
        선택한 패드의 반복·여백·박자를 바꿔 봐요. 마음에 드는 하나를 고르기
        전까지 원래 패턴은 유지돼요.
      </p>
      <div className="branch-range">
        <label>
          바꿀 패드
          <select
            value={padIndex}
            disabled={disabled || rendering}
            onChange={(event) => setPadIndex(Number(event.currentTarget.value))}
          >
            {snapshot.sequence?.pads.map((pad, index) => (
              <option value={index} key={index}>
                패드 {index + 1}
                {pad.assetId ? "" : " · 비어 있음"}
              </option>
            ))}
          </select>
        </label>
        <label>
          시작 마디
          <input
            type="number"
            min={1}
            max={8}
            value={startBar + 1}
            disabled={disabled || rendering}
            onChange={(event) => {
              const start = Math.max(
                0,
                Math.min(7, Math.floor(Number(event.currentTarget.value)) - 1),
              );
              setStartBar(start);
              setBarCount(Math.min(barCount, 8 - start));
            }}
          />
        </label>
        <label>
          마디 수
          <input
            type="number"
            min={1}
            max={8 - startBar}
            value={barCount}
            disabled={disabled || rendering}
            onChange={(event) =>
              setBarCount(
                Math.max(
                  1,
                  Math.min(
                    8 - startBar,
                    Math.floor(Number(event.currentTarget.value)),
                  ),
                ),
              )
            }
          />
        </label>
        <label>
          변형 번호
          <input
            type="number"
            min={0}
            max={4294967295}
            value={seed}
            disabled={disabled || rendering}
            onChange={(event) =>
              setSeed(
                Math.max(
                  0,
                  Math.min(
                    4294967295,
                    Math.floor(Number(event.currentTarget.value)),
                  ),
                ),
              )
            }
          />
        </label>
      </div>
      <button
        disabled={
          disabled ||
          rendering ||
          !snapshot.sequence?.enabled ||
          !hasPattern ||
          protectedPad
        }
        onClick={() =>
          onExecute({
            type: "branch.generate",
            padIndex,
            startBar,
            barCount,
            seed,
          })
        }
      >
        {rendering ? "비교할 소리 준비 중…" : "세 후보 만들기"}
      </button>
      {protectedPad && (
        <p className="footnote">
          이 패드나 샘플러 트랙이 고정돼 있어요. 다른 패드를 선택하거나 고정을
          직접 해제해 주세요.
        </p>
      )}
      {!protectedPad && (!snapshot.sequence?.enabled || !hasPattern) && (
        <p className="footnote">
          패턴 재생을 켜고, 선택한 범위에 소리가 있는 스텝을 두 개 이상 넣어
          주세요.
        </p>
      )}
      {branch && (
        <>
          <p role="status">
            {branch.status === "rendering"
              ? "원래 패턴과 세 후보를 이 컴퓨터에서 렌더하고 있어요."
              : branch.status === "cancelled"
                ? "후보를 취소했어요. 원래 패턴을 유지했어요."
                : branch.status === "selected"
                  ? "선택한 후보를 적용했어요. 되돌리기를 한 번 누르면 적용 전으로 돌아가요."
                  : branch.message ||
                    `패드 ${branch.padIndex + 1} · ${branch.startBar + 1}-${branch.startBar + branch.barCount}마디 · 변형 ${branch.seed}`}
          </p>
          {stale && branch.status === "ready" && (
            <p className="notice">
              후보를 만든 뒤 프로젝트가 바뀌었어요. 소리는 비교할 수 있지만
              적용하려면 다시 만들어 주세요.
            </p>
          )}
          <div className="branch-candidates">
            {branch.candidates.map((candidate) => (
              <article
                key={candidate.candidateId}
                className={
                  branch.preview === candidate.candidateId
                    ? "is-previewing"
                    : ""
                }
              >
                <h3>{candidate.title}</h3>
                <p>
                  {candidate.changeCount
                    ? `${candidate.changeCount}개 스텝 변경`
                    : "비교 기준"}
                </p>
                <button
                  className="subtle"
                  disabled={
                    disabled ||
                    branch.status !== "ready" ||
                    !snapshot.audioDevice
                  }
                  onClick={() =>
                    onExecute({
                      type: "branch.preview",
                      branchId: branch.branchId,
                      candidateId: candidate.candidateId,
                    })
                  }
                >
                  {branch.preview === candidate.candidateId
                    ? "▶ 지금 듣는 소리 · 처음부터"
                    : "▶ 들어보기"}
                </button>
                {candidate.candidateId !== "original" && (
                  <button
                    disabled={disabled || stale || branch.status !== "ready"}
                    onClick={() =>
                      onExecute({
                        type: "branch.select",
                        branchId: branch.branchId,
                        candidateId: candidate.candidateId as "a" | "b" | "c",
                        recipe: {
                          recipeVersion: branch.recipeVersion,
                          seed: branch.seed,
                          padIndex: branch.padIndex,
                          startBar: branch.startBar,
                          barCount: branch.barCount,
                          projectId: branch.projectId,
                          baselineRevision: branch.baselineRevision,
                        },
                      })
                    }
                  >
                    이 후보 선택
                  </button>
                )}
              </article>
            ))}
          </div>
          {branch.status === "ready" && (
            <p className="footnote">
              선택한 마디를 같은 시작점과 평균 크기로 반복해서 들어요. 비교할
              때만 크기를 맞추며, 선택하면 원래 믹스 볼륨을 유지해요.
            </p>
          )}
          <div className="branch-actions">
            <button
              className="text-button"
              disabled={disabled || !branch.preview}
              onClick={() =>
                onExecute({
                  type: "branch.stopPreview",
                  branchId: branch.branchId,
                })
              }
            >
              비교 재생 멈추기
            </button>
            <button
              className="text-button"
              disabled={
                disabled ||
                branch.status === "cancelled" ||
                branch.status === "selected"
              }
              onClick={() =>
                onExecute({ type: "branch.cancel", branchId: branch.branchId })
              }
            >
              후보 취소
            </button>
          </div>
        </>
      )}
    </section>
  );
}
