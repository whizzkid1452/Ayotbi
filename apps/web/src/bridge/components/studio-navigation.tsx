import { useRef, type ReactNode } from "react";

const stages = [
  { id: "sample", label: "샘플", detail: "가져오기 · 소리 편집" },
  { id: "pattern", label: "패턴", detail: "패드 · 8마디 구성" },
  { id: "mixer", label: "믹서", detail: "트랙 · 이펙트" },
  { id: "ideas", label: "AI·후보", detail: "말로 편집 · 리듬 비교" },
  { id: "save", label: "저장", detail: "프로젝트 · WAV" },
] as const;
export type StudioStage = (typeof stages)[number]["id"];

export function StudioNavigation({
  active,
  onChange,
}: {
  active: StudioStage;
  onChange: (stage: StudioStage) => void;
}) {
  const buttons = useRef<(HTMLButtonElement | null)[]>([]);
  return (
    <nav className="studio-navigation" aria-label="제작 단계">
      <div role="tablist" aria-label="작업 화면">
        {stages.map((stage, index) => (
          <button
            key={stage.id}
            ref={(element) => {
              buttons.current[index] = element;
            }}
            id={`studio-tab-${stage.id}`}
            type="button"
            role="tab"
            aria-selected={active === stage.id}
            aria-controls={`studio-panel-${stage.id}`}
            tabIndex={active === stage.id ? 0 : -1}
            onClick={() => onChange(stage.id)}
            onKeyDown={(event) => {
              let next: number;
              if (event.key === "ArrowRight")
                next = (index + 1) % stages.length;
              else if (event.key === "ArrowLeft")
                next = (index + stages.length - 1) % stages.length;
              else if (event.key === "Home") next = 0;
              else if (event.key === "End") next = stages.length - 1;
              else return;
              const nextStage = stages[next];
              if (!nextStage) return;
              event.preventDefault();
              onChange(nextStage.id);
              buttons.current[next]?.focus();
            }}
          >
            <span className="stage-number">0{index + 1}</span>
            <span>
              <strong>{stage.label}</strong>
              <small>{stage.detail}</small>
            </span>
          </button>
        ))}
      </div>
    </nav>
  );
}

export function StudioPanel({
  stage,
  active,
  children,
}: {
  stage: StudioStage;
  active: StudioStage;
  children: ReactNode;
}) {
  return (
    <div
      className="studio-panel"
      id={`studio-panel-${stage}`}
      role="tabpanel"
      aria-labelledby={`studio-tab-${stage}`}
      hidden={stage !== active}
      tabIndex={0}
    >
      {children}
    </div>
  );
}
