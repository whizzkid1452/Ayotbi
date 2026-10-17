import { useEffect, useState } from "react";

export function useEditorLease() {
  const [hasLease, setHasLease] = useState(false);
  useEffect(() => {
    let disposed = false;
    let release: (() => void) | undefined;
    if (!navigator.locks) return;
    void navigator.locks.request(
      "ayotbi.phase0.editor",
      { ifAvailable: true },
      async (lock) => {
        if (disposed || !lock) return;
        setHasLease(true);
        await new Promise<void>((resolve) => {
          release = resolve;
        });
      },
    );
    return () => {
      disposed = true;
      release?.();
    };
  }, []);
  return hasLease;
}
