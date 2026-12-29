import { expect, test } from "bun:test";
import { cable, jogRefused, log, notice, params, phase, receive, samples, status } from "./link";
import { countPass, passes, pitch, setup, threadName } from "./store";

const line = (more: object) => JSON.stringify({ pos: { x: 1, z: 2 }, rpm: 400, state: "idle", pitch: 0, dir: "rh", els_state: "idle", ...more });

test("status, settings and refusals", () => {
  samples.value = []; // other test files share this state, and their order differs between computers
  receive('{"meta":"connected","serial":true,"port":"usb"}');
  expect(cable.value).toBe(true);
  receive('{"ack":"config_list","ok":true,"params":{"z_steps_per_mm":100}}');
  receive('{"ack":"config_get","ok":true,"key":"thread_compound_angle","value":30}');
  expect(params.value).toMatchObject({ z_steps_per_mm: 100, thread_compound_angle: 30 });
  receive(line({ z_backlog: 5 }));
  expect(phase.value).toBe("idle");
  expect(samples.value[0].behind).toBeCloseTo(0.05, 9);
  receive('{"ack":"jog","ok":false,"err":"at travel limit"}');
  expect(jogRefused.value).toBe(1);
  expect(notice.value?.text).toBe("Jog refused: at travel limit");
  expect(log.value[0].bad).toBe(true);
});

test("a setting this controller does not have stays quiet", () => {
  const n = notice.value;
  receive('{"ack":"config_get","ok":false,"err":"unknown key"}');
  expect(notice.value).toBe(n);
});

test("half a line changes nothing, a lost cable clears the position", () => {
  receive('{"pos":{"x":');
  receive("null");
  expect(status.value?.pos.x).toBe(1);
  receive('{"meta":"connected","serial":false}');
  expect(phase.value).toBe("offline");
});

test("the thread shown is the controller's", () => {
  setup.value = { ...setup.value, label: "M12" };
  receive(line({ pitch: 1.75 }));
  expect(pitch.value).toBe(1.75);
  expect(threadName.value).toBe("M12");
  expect(passes.value.length).toBeGreaterThan(3);
  receive(line({ pitch: 1 })); // changed elsewhere
  expect(threadName.value).toBeNull();
});

test("passes count when the operator ends a cut", () => {
  expect(countPass("thread", "idle", true, 2, 8)).toBe(3);
  expect(countPass("held", "idle", true, 2, 8)).toBe(3);
  expect(countPass("thread", "fault", true, 2, 8)).toBe(2);
  expect(countPass("armed", "idle", false, 2, 8)).toBe(2);
  expect(countPass("held", "idle", false, 2, 8)).toBe(2); // that was a power feed
  expect(countPass("thread", "idle", true, 8, 8)).toBe(8);
});
