import { createRoot } from "react-dom/client";
import { App } from "./app";
import { createBridgeController } from "./bridge/bridge-controller";
import { createBridgeRemotes } from "./bridge/remotes/bridge-remotes";
import { createBridgeSessionStorage } from "./bridge/bridge-session-storage";
import "./styles.css";

const controller = createBridgeController({
  remotes: createBridgeRemotes(),
  sessionStorage: createBridgeSessionStorage({
    getItem: (key) => window.sessionStorage.getItem(key),
    setItem: (key, value) => window.sessionStorage.setItem(key, value),
    removeItem: (key) => window.sessionStorage.removeItem(key),
  }),
});
const root = document.getElementById("root");
if (!root) throw new Error("앱을 표시할 위치가 없습니다.");
createRoot(root).render(<App controller={controller} />);
