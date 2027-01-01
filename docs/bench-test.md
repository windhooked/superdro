# Bench Test — Plan

Status, 1 January 2027: a plan, not started. The firmware passes its tests on a computer and builds for the Pico W, but **has never run with a real encoder, scale or motor**. This test does that on a table, before money goes into circuit boards or a lathe is taken apart.

It comes before [`els-bring-up.md`](els-bring-up.md), which is for the lathe itself and is used here in part.

## 1. What it has to answer

1. Does the Pico count a real encoder and a real scale without losing counts?
2. Does the motor follow the spindle, and meet the same groove in every pass?
3. Does everything stop when it should?
4. Can someone who has never seen it use it?

Question 4 is as important as the others: ease of use is the main aim. It needs no hardware and can start today (stage 7).

## 2. The setup

There is no lathe, so other things stand in for it:

| On the lathe | On the bench |
|---|---|
| Spindle with encoder | The encoder, turned by a cordless drill or a small motor |
| Z slide with leadscrew | The motor, with a pointer on its shaft |
| Z glass scale | A **second encoder coupled to the motor's shaft**. It reports what the motor really did, as the scale would |
| X slide moved by hand | The real glass scale, its reading head moved by hand |

```
 drill -> encoder 1 ----------> Pico W <--USB--> computer or tablet
                                  |  ^  ^
          5 V level shifter <-----+  |  +--- glass scale (X), moved by hand
                |                    |
            CL57T drive -> motor -> encoder 2 (stands in for the Z scale)
```

### Parts

| Part | Note |
|---|---|
| Pico W, breadboard or screw terminal board | |
| Encoder 1, with index, 1000 pulses per turn | For example an E6B2-CWZ6C |
| Encoder 2, without index, 600 pulses per turn | Any quadrature type. Shaft coupling to the motor |
| The X glass scale | Only if its label says TTL or RS-422. **Not if it says 1 Vpp:** use a cheap 5 V TTL scale for this test |
| CL57T drive with its motor, 24 V supply | The supply also feeds nothing else |
| 5 V supply | Encoders, scale and level shifter |
| Level shifter, 3.3 V to 5 V, for example with a 74AHCT125 | The CL57T wants 4.5 to 5 V. Not one of the small MOSFET boards: they are too slow and too weak for it |
| RS-422 receiver modules | Only for RS-422 signals |
| E-stop switch with two normally closed contacts, three push buttons | |
| Logic analyser, 8 channels, 24 MHz | The cheap USB ones are enough |
| Multimeter, calliper | |

### Wiring

| Pico | To |
|---|---|
| GP2, GP3, GP4 | Encoder 1: A, B, index |
| GP20, GP21 | Encoder 2: A, B |
| GP5, GP6 | Glass scale: A, B |
| GP8, GP9, GP10 | Level shifter, then PUL+, DIR+, ENA+ of the drive. PUL−, DIR−, ENA− to 0 V |
| GP14 | E-stop contact 1, to 0 V |
| GP15, GP16, GP17 | Buttons engage, feed hold, cycle start, to 0 V |
| GND | 0 V of the 5 V supply |

E-stop contact 2 goes into the 5 V line of the level shifter. That is how the controller board does it, so the bench tests the same circuit.

**No Pico pin may ever see 5 V.** Measure every signal before connecting it:

- Encoders with an open collector output: a 2.2 kΩ resistor from each signal to **3.3 V**.
- Signals of 5 V: 1 kΩ in series and 2 kΩ to 0 V.

### Settings

| Setting | Value | Why |
|---|---|---|
| `spindle_ppr` | 1000 | Encoder 1 |
| `z_steps_per_rev` | 1000 | Set the drive to the same |
| `z_leadscrew_pitch_mm` | 6 | One turn of the motor counts as 6 mm |
| `z_scale_resolution_mm` | 0.0025 | 6 mm ÷ (600 × 4) |
| `x_scale_resolution_mm` | The scale's own | |
| `x_motor` | Off | X is moved by hand |
| `z_travel_min_mm`, `z_travel_max_mm` | −100, 100 | Room around machine zero |
| `x_travel_min_mm`, `x_travel_max_mm` | −5, 100 | The same, as far as the scale reaches |

Set machine zero for Z and X after every start. Without it there are no travel limits, a missing scale is not noticed, and cycles are refused.

**Safety on the bench:** clamp motor and drill down, keep hair, sleeves and cables away from the shafts, and switch the 24 V off before changing any wire.

## 3. Stages

Go on only when a stage passes. The limits are proposals, to be adjusted with what is measured.

### Stage 1 — The Pico alone

GP14 joined to 0 V, nothing else connected. Load the firmware and connect it to the computer, then to the tablet.

- [ ] Browser and tablet show "Ready", and reconnect after unplugging
- [ ] Opening GP14 raises the alarm. Reset works only after closing it again
- [ ] Settings survive switching off and on
- [ ] 2 hours connected without a restart or a lost connection

### Stage 2 — Encoder and scale

- [ ] Encoder 1 turned by hand 10 turns forward and 10 back, index to index: the count returns to the start, within 1
- [ ] 10 minutes with the drill at full speed: on the analyser, 4000 counts between every two index pulses
- [ ] The speed on the screen is right within 1 %
- [ ] The scale moved 100 mm along a calliper: the same distance on the screen, within 0.05 mm
- [ ] The scale moved back and forth fast, 20 times: the same reading at the same stop

### Stage 3 — The motor

- [ ] At the drive's terminals: at least 4.5 V for "high", and pulses at least as long as its manual asks for
- [ ] Jog with `dir` 1: the pointer turns, and Z on the screen **increases**. If it decreases, swap A and B of encoder 2
- [ ] Ten turns of the motor: 60 mm on the screen, and the pointer is back at its mark
- [ ] Jogs start and stop softly and never pass the travel limits
- [ ] No pulse when the Pico starts, restarts or loses power

The firmware makes 2.5 µs pulses, exactly the CL57T's minimum. Lengthening them to 4 µs before this stage gives some margin.

### Stage 4 — Following the spindle

- [ ] Thread with 1 mm pitch, spindle turned 12 turns by hand, counted from the index: the motor makes 2 turns, and both pointers are back at their marks
- [ ] The same at 200, 500 and 800 rpm without a fault
- [ ] **The groove test.** Run the thread cycle M12 × 1.75, 25 mm long, moving the X scale by hand as the screen asks. On the analyser, count the motor's pulses from the start of each pass to its 8th index pulse: the same in every pass, within 2 pulses (0.012 mm)
- [ ] The groove test passes again at another speed within the range the screen allows
- [ ] After a hold in the middle of a pass and a resume: at an index pulse, the motor is a whole number of pitches (1.75 mm, or 291.7 pulses) away from where it was at an index pulse before the hold, within 2 pulses
- [ ] Power feed follows the spindle when it slows down, stops and starts again

The groove test is the most important one. If it fails, nothing after it matters.

### Stage 5 — Things going wrong

Each while the motor is following the spindle:

| What happens | What must happen |
|---|---|
| E-stop pressed | Motor stops at once, alarm. Nothing moves on reset |
| Wire at GP14 pulled out | The same |
| USB pulled out | Slows down and holds within about 2 s |
| Encoder 2 unplugged | Fault after about 2 mm |
| Index wire of encoder 1 pulled out | Fault within 2 turns |
| Spindle turned backward in a thread | Fault, and the motor never steps back |
| Pico reset with the E-stop released | Motor stops and stays still |

### Stage 6 — A long run with noise

- [ ] 8 hours of passes without a fault, and the pointers still meet their marks
- [ ] The same for 1 hour with the strongest source of noise available right beside the wires: a spindle inverter with its motor, or a drill with brushes
- [ ] No false E-stop

### Stage 7 — Someone else uses it

The simulator is enough: `cd webapp && go run ./cmd/superdro-web/ -sim`. Ask three people who own a lathe and have never seen SuperDRO. Give them only the tasks, watch, and don't help.

1. Turn a bar from Ø 30 to Ø 24 over 40 mm.
2. Cut a thread M12 × 1.75.
3. Stop in the middle of a pass and carry on.
4. Change to inches and back.

- [ ] All three finish every task without help
- [ ] Every place where someone hesitated, guessed wrong or asked is written down. Those are the next changes to the screens

## 4. What the results decide

| Result | Consequence |
|---|---|
| Stages 1 to 5 pass | The controller board can be routed, after the changes below |
| "High" at the drive below 4.5 V | Stronger output stage on the board |
| Lost counts on encoder or scale | Filters or receivers on the board, or a lower limit for the speed |
| False alarms in stage 6 | Filter on the E-stop input, as in the [checklist](integration-test-checklist.md) |
| The groove test fails | Find the reason in the firmware first. No board |
| Stage 7 shows problems | Change the screens, then ask three other people |

Not tested here: cutting forces, backlash, the half-nut, X with a motor, and the spindle inverter. They follow on the lathe.

## 5. Record

Write down for every stage: date, firmware version (`git rev-parse --short HEAD`), what was connected, the measured values, and whether it passed. Keep the analyser's recordings of the groove test.
