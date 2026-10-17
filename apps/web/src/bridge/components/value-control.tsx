import { useState } from "react";

export function ValueControl({
  label,
  value,
  disabled,
  onApply,
}: {
  label: string;
  value: number;
  disabled: boolean;
  onApply: (value: number) => void;
}) {
  const [draft, setDraft] = useState<number | null>(null);
  return (
    <form
      className="value-control"
      onSubmit={(event) => {
        event.preventDefault();
        onApply(draft ?? value);
        setDraft(null);
      }}
    >
      <label>
        {label}
        <output>{Math.round((draft ?? value) * 100)}%</output>
        <input
          type="range"
          min="0"
          max="1"
          step="0.01"
          value={draft ?? value}
          disabled={disabled}
          onChange={(event) => setDraft(event.currentTarget.valueAsNumber)}
        />
      </label>
      <button disabled={disabled || draft === null} className="subtle">
        적용
      </button>
    </form>
  );
}
