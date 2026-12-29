import "./styles.css";
import { render } from "preact";
import { App } from "./App";
import { start } from "./link";
import { follow } from "./store";

follow();
start();

const root = document.getElementById("app")!;
root.replaceChildren(); // the "did not start" message of index.html
render(<App />, root);
