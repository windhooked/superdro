import "./styles.css";
import { render } from "preact";
import { App } from "./App";
import { watch } from "./cycles";
import { start } from "./link";
import { follow } from "./store";

follow();
start();
watch();

const root = document.getElementById("app")!;
root.replaceChildren(); // the "did not start" message of index.html
render(<App />, root);
