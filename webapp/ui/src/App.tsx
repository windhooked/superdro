import { notice } from "./link";
import { NumberPad } from "./Pad";
import { Panel } from "./Panel";
import { Run } from "./Run";
import { view } from "./store";

export function App() {
  return (
    <>
      {view.value === "panel" ? <Panel /> : <Run />}
      <NumberPad />
      {notice.value && <div class="notice" role="alert" key={notice.value.id}>{notice.value.text}</div>}
    </>
  );
}
