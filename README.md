# SuperDRO

A lathe controller built around a Raspberry Pi Pico W: digital readout (DRO), electronic leadscrew (ELS) and conversational turning, with a 10" Android tablet or a browser as the screen.

![Setting up a turning cycle: the part cut open, with its dimensions and the passes](docs/images/cycle-setup.png)

> **Status:** the software is tested with unit tests and a simulated lathe. It has not run on a real machine yet. Before you connect one, wire and test the E-stop, then follow [`docs/els-bring-up.md`](docs/els-bring-up.md) and [`docs/integration-test-checklist.md`](docs/integration-test-checklist.md).

You can try the screen without any hardware: see [Try it in a browser](#try-it-in-a-browser).

## Features

- **Digital readout:** X, Z and spindle speed, in mm or inch, as diameter or radius.
- **Electronic leadscrew:** threads and power feed that stay in step with the spindle. Metric and inch threads, right- and left-hand, with a pass table.
- **Conversational turning:** turning, facing, threading, tapers, chamfers, grooving and parting off, pass by pass. Turning, facing and threading also work without a motor on X: the screen says what to dial.
- **Checks before it moves:** the controller checks every move of a cycle against the travel limits, the workpiece and the axis speeds before it can start.
- **One screen for tablet and browser:** the Android app shows the same UI as the web server.
- **Settings at runtime:** encoder, leadscrew, steps, belt ratio, speeds and limits are changed on the screen and stored in the controller.

## The screen

All pictures show the simulated lathe.

### Setting up a cycle

Choose an operation, then tap a dimension on the part to change it. The part is drawn from your numbers: green is what comes off, yellow lines are the passes. Speed, feed and depth of cut are suggested from the material and the tool.

| Threading | Entering a dimension |
|---|---|
| ![A thread, with its length and depth](docs/images/cycle-thread.png) | ![The number pad, with the dimension being entered highlighted on the part](docs/images/number-pad.png) |

### Running

Once the controller has checked the cycle, the large digits and the lathe take over. The background shows what the machine is doing: dark green at rest, bright green while cutting, amber when it waits for you, blue while jogging and red for an alarm.

![A turning cycle in its second pass, with the distance left](docs/images/cycle-running.png)

### Threading and settings

| Thread with the leadscrew | Settings |
|---|---|
| ![Ready to cut an M24 thread, first of eight passes](docs/images/threading.png) | ![Position, charts, thread passes and tools](docs/images/settings.png) |

## Architecture

| Component | Role |
|---|---|
| Raspberry Pi Pico W | Hard real-time motion control & sensor IO |
| Android tablet (10") or browser | Display, job setup, planning the passes |
| USB Serial (115200 baud, JSON) | Pico W ↔ tablet or computer |

**Pico W dual-core:**
- Core 0: Real-time control loop (~20 µs period) — ELS step generation, encoder reads, safety
- Core 1: USB serial comms, DRO status reporting (~50 Hz)

**PIO allocation:**

| Block | SM | Function |
|---|---|---|
| PIO 0 | 0 | Spindle quadrature decode |
| PIO 0 | 1 | X-axis scale decode |
| PIO 0 | 2 | Z-axis scale decode |
| PIO 1 | 0 | Z stepper pulse generation |
| PIO 1 | 1 | X stepper pulse generation (optional motor) |

## Hardware

### Bill of Materials

| Item | Example Part | Est. Cost |
|---|---|---|
| Raspberry Pi Pico W | RP2040 + CYW43439 | $6 |
| Spindle encoder | Omron E6B2-CWZ6C 1000 PPR | $25–50 |
| X-axis glass scale | 200–300 mm, 5 µm, TTL | $30–60 |
| Z-axis glass scale | 500–600 mm, 5 µm, TTL | $40–80 |
| Z stepper | NEMA 23, 2–3 Nm | $25–40 |
| Z stepper driver | CL57T closed-loop | $40–60 |
| Timing belt + pulleys | GT2/HTD 3M, 1:1 ratio | $15–25 |
| 10" Android tablet | USB OTG required | $100–150 |
| E-stop, buttons, PSU, enclosure | | $50–70 |
| **Total** | | **~$330–540** |

### GPIO Pinout

| GPIO | Function |
|---|---|
| GP2 / GP3 | Spindle encoder A/B (PIO 0, SM 0) |
| GP4 | Spindle index pulse |
| GP5 / GP6 | X-axis scale A/B (PIO 0, SM 1) |
| GP8 | Z step (PIO 1, SM 0) |
| GP9 | Z direction |
| GP10 | Z enable |
| GP11 / GP12 / GP13 | X step / direction / enable (optional motor) |
| GP14 | E-stop: normally closed switch to ground (high = pressed or broken wire) |
| GP15 | Engage / disengage |
| GP16 | Feed hold |
| GP17 | Cycle start |
| GP20 / GP21 | Z-axis scale A/B (PIO 0, SM 2) |

## Project Structure

```
superdro/
├── firmware/          # Pico W C firmware (CMake + Pico SDK)
│   ├── src/           # C source files
│   └── pio/           # PIO assembly programs
├── android/           # Android app: USB link (Kotlin) around the web UI
├── webapp/            # Go server (USB serial → browser)
│   ├── ui/            # The UI of browser and tablet
│   └── static/        # Built from ui/, checked in
├── tests/e2e/         # Tests over a simulated serial link
├── examples/
│   └── heidenhain-decoder/  # Standalone Heidenhain distance-coded scale decoder
└── docs/              # Specifications, bring-up procedure, test checklist, pictures
```

## Build

### Firmware

```bash
export PICO_SDK_PATH=/path/to/pico-sdk
cd firmware && mkdir build && cd build
cmake -DPICO_BOARD=pico_w ..
make -j$(nproc)
```

Or via Docker (reproducible, no local toolchain needed):

```bash
docker build -f Dockerfile.firmware -t superdro-firmware .
docker run --rm -v "$PWD":/src superdro-firmware
```

### Android

```bash
cd android && ./gradlew assembleDebug
```

### Try it in a browser

A small Go server shows the screen in a browser (Chrome or Edge 111, Safari 16.4, Firefox 128, or later). With `-sim` it needs no controller.

```bash
cd webapp && go run ./cmd/superdro-web/ -sim   # simulated lathe
cd webapp && go run ./cmd/superdro-web/         # auto-detect USB serial port
```

Open <http://localhost:8080>. Only this computer can connect, because whoever opens the page can move the machine. To use it from a tablet or another computer, add `-addr 0.0.0.0:8080` and open `http://<IP address of this computer>:8080`. There is no password, so only do this on a network you trust. To use a host name instead of the IP address, add `-host NAME`.

The UI is in `webapp/ui` (Preact, TypeScript, Bun). Its build in `webapp/static` is checked in, so you only need Bun to change it. After a change, run `make ui-test ui-build` and commit both.

## Testing

```bash
make test                # everything below
make firmware-test       # firmware unit tests on this computer, no hardware
make firmware-test-e2e   # firmware protocol over a simulated serial link
make webapp-test         # Go server and simulated lathe
make ui-test             # UI unit tests and type check
make android-test        # Android unit tests
```

GitHub Actions runs these, and builds the firmware and the Android app, for every pull request and every push to `main`.

## Development Phases

| Phase | Status | Goal |
|---|---|---|
| 1 — DRO | Complete (pending hardware integration test) | X, Z, RPM live display |
| 2 — ELS | Software done, bring-up on a machine to do | Threading and power feed in step with the spindle |
| 3 — Conversational | Software done, not yet run on a machine | Turning, facing, threads, tapers, chamfers, grooves, parting. Turning, facing and threads also without a motor on X. See [`docs/conversational-turning.md`](docs/conversational-turning.md) |

## License

MIT — see [LICENSE](LICENSE).
