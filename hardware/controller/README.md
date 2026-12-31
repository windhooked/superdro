# SuperDRO controller board

Carrier board for the Pico W: 24 V in, three encoder inputs, E-stop, buttons, feed knob, Z and X drives, spindle inverter. 160 × 100 mm, two copper layers, SMD parts on one side.

**Status: schematic checked, parts placed on trial. There are no tracks yet, nothing has been built or measured. Do not order it.**

![Board, 3D view](out/SuperDRO-Controller-3d.png)

The whole schematic is in [SuperDRO-Controller.pdf](out/SuperDRO-Controller.pdf); its first page is an overview.

## Files

| File | What it is |
|---|---|
| `design.yaml` | The circuit: parts, nets, blocks. Change this one |
| `board.yaml` | The board: size, positions, net classes, printed names |
| `prices.yaml` | Prices with their date and source; guesses are marked |
| `out/` | Made from the files above: KiCad schematic and board, PDF, parts list, pictures. Do not edit |

```bash
eda check design.yaml
eda schematic design.yaml -o out/SuperDRO-Controller.kicad_sch --verify --render
eda erc out/SuperDRO-Controller.kicad_sch --design design.yaml
eda board design.yaml board.yaml -o out/SuperDRO-Controller.kicad_pcb --render   # replaces the board, tracks included
eda drc out/SuperDRO-Controller.kicad_pcb
eda cost design.yaml prices.yaml --board out/SuperDRO-Controller.kicad_pcb -o out/bom.csv
```

## Wiring

Terminal 1 is marked with a triangle on the board.

| Plug | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|
| J1 24 V DC | +24 V | 0 V | | | | | | | |
| J101 spindle, J201 X scale, J301 Z scale | 5 V | 0 V | A+ | A− | B+ | B− | R+ | R− | shield |
| J3 E-stop | 1A | 1B | 2A | 2B | | | | | |
| J4 buttons | engage | feed hold | cycle start | 0 V | | | | | |
| J5 feed knob, 10 kΩ | 3.3 V | wiper | 0 V | | | | | | |
| J6 Z drive, J7 X drive | PUL+ | PUL− | DIR+ | DIR− | ENA+ | ENA− | ALM+ | ALM− | |
| J8 spindle inverter | step | 0 V | direction | 0 V | | | | | |

**Encoders.** Each input has three solder bridges beside its plug (JP101–103, JP201–203, JP301–303). They come open.

- RS-422: close all three with solder. Each joins a 120 Ω resistor across its pair of wires.
- 5 V TTL or NPN open collector, such as the E6B2-CWZ6C: leave all three open, signal on the + terminal, − terminal open.
- 24 V (HTL) signals damage the receiver.
- **Not made for 1 Vpp sine signals.** Heidenhain lists the LS 486 with those. Read the label of the X scale before ordering the board: a 1 Vpp scale needs a comparator in front of the receiver.
- Measure the supply at the scale: Heidenhain allows 5 V ± 5 %, and the converter's own tolerance takes most of that.
- Order the plain AM26LV32, not the AM26LV32E: only the plain one is specified to stay steady when a terminated cable is unplugged.

**Drives.** Set the signal voltage switch of the CL57T to 5 V. It leaves the factory at 24 V. Its manual (V3.0) wants 4.5 to 5 V for "high", hence only 10 Ω in each output; expect about 4.7 V (calculated).

**E-stop.** Two normally closed contacts.

- Contact 1 (1A, 1B) tells the firmware, on GP14.
- Contact 2 (2A, 2B) carries the supply of the output chips. When it opens, step, direction and enable go dead without the firmware, after about 1 ms (calculated).
- The board does not take the power off the motors. A further contact or a safety relay must drop a contactor in their supply. Until then a CL57T holds its position, because without current its enable input means "on".

## Not in the firmware yet

| Pin | Signal |
|---|---|
| GP22 | Reference mark of the Z scale |
| GP26, GP27 | Alarm of the Z and X drive |
| GP28 | Feed knob. `pins.h` still reserves GP22 and GP27 for it |

## Why a Pico W

The firmware counts encoders and makes step pulses with the Pico's programmable I/O (PIO), and gives motion a core of its own. An STM32G474 was considered: about the same price as a plug-in module, dearer as a soldered chip, and about a fifth of the firmware would have to be rewritten.
