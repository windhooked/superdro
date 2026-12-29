# Conversational Turning — Specification

Status, 29 December 2026: built and tested in simulation, **not yet run on a machine**. The open points are in sections 10 and 11. Builds on the electronic leadscrew (Phase 2) and replaces the outline of Phase 3 in `prd.md`.

The operator chooses an operation, fills in a few numbers, and the controller runs the passes. Nobody writes G-code.

## 1. Decisions

| Question | Decision |
|---|---|
| X axis | Works with or without a motor on the cross slide. Without one, the operator dials X and the controller runs Z |
| Operations | Turning, facing, threading, tapers, chamfers, grooving, parting |
| Automation | Pauses after every pass. A switch lets the remaining passes run through |
| Start | The cycle start button (GP17) or the screen |
| Jobs | One operation at a time. Finished operations are saved and can be repeated or adjusted |
| Inside work | Not in the first version. The data format leaves room for it |
| Cutting values | Suggested from material and tool, always editable, and remembered |
| E-stop | Normally closed switch to ground, so that a broken wire also stops the machine (section 9.1) |

### Not in this version

Boring and internal threads, job lists, starting the spindle or setting its speed, constant cutting speed, G-code, automatic tool change, taper pipe threads, and tapers that get smaller toward the chuck.

### Changes from `prd.md`

- The UI works out the passes. The controller checks and runs them (section 4). The PRD left this open.
- The screen can start a cycle. The PRD allowed only a physical button.
- Feeds are in mm per turn only. The PRD also listed mm/min, which would keep feeding into a stopped spindle.

## 2. What each setup can do

| Operation | X by hand | X with a motor |
|---|---|---|
| Turning to a shoulder | Yes. The operator dials each depth | Automatic |
| Facing | The controller sets Z for each pass and the operator cranks X | Automatic |
| Threading | Yes. The operator pulls the tool out and dials each depth | Automatic, with pull-out at the end |
| Chamfer, taper | No | Automatic |
| Grooving, parting | No. Use the readout | Automatic |

A new setting, `x_motor`, says which setup the machine has. It is off by default. Operations that need the motor stay visible, with the reason they are unavailable.

## 3. Operator flow

1. **Choose** an operation, or a saved one.
2. **Fill in** the numbers. The lathe picture shows the tool path and every pass as they change.
3. **Check.** The screen sends the operation to the controller, which checks it. Problems appear next to the number that causes them.
4. **Start** with the button or on the screen.
5. **After each pass** the tool is clear of the work and the cycle waits. The operator can measure, continue, repeat the last pass, or stop.
6. **Done.** The operation is saved with its values.

### 3.1 Start rules

- Check and Start are always two separate actions.
- The start controls are locked for 0.7 s after every change of state, as elsewhere in the UI.
- GP17 counts only when it goes from released to pressed after the check. A stuck button cannot start anything.
- GP17 also continues after a pause. It never resets an alarm.
- If any number changes after the check, the operation has to be checked again.

### 3.2 Pause mode

Pause mode is on at the start of every operation, including repeated ones. It can be switched at any time and takes effect at the next pause.

Some pauses cannot be skipped: dialling X by hand, moving the tool clear by hand, and the pause before the finishing pass if the operator asked for one.

### 3.3 X by hand

Each pass has two presses, because the operator's hand is on the cross slide:

1. The screen shows **"Dial X to Ø 28.133"** and the distance left, in large digits.
2. Start becomes available when X is within 0.02 mm on the diameter. It stays locked if X is too deep.
3. The controller cuts to the end position and stops there.
4. The screen shows **"Move the tool clear"**. Once X is clear by the set distance, a second press returns Z to the start.

The controller checks X itself on every press. If X moves inward by more than 0.07 mm on the diameter from the position asked for during a cut, the cycle holds.

**Compound slide:** the X scale cannot see it. When the operator feeds a thread with the compound, the screen shows the setting for each pass, but the controller can only check that X is back at the same position. The screen says so.

### 3.4 Screen

- **Cycles** becomes a fourth job in the run view, next to Turn, Thread and Feed.
- **Setup** fills the page: the operations as buttons with small drawings, the part, and the other values beside it. X, Z and the speed stay visible in a strip. After the check, the lathe picture with the large numbers takes over.
- **The part** is drawn as it will be, from the numbers entered, with a quarter cut out. The cut face shows the passes and, in green, what comes off. It shows only the end that is worked on, not the chuck.
- **Dimensions** are on the part. Tapping one opens the number pad, which shows the part with that dimension standing out. Values without a place on the part, such as speed and feed, are in the list beside it. All numbers use the unit on display.
- **While running**, large text shows the operation, "Pass 3 of 4", what happens next, and the distance left. Hold and Stop are always visible.
- **Picture:** the path is drawn to scale, and what is still to come off is green. Finished passes are removed from the drawn workpiece. This is the planned shape, not a measurement.
- X values are diameters or radii, following the readout. Depth of cut is always per side and labelled that way.

## 4. Architecture

```
UI (browser or tablet)            Controller (Pico)
------------------------          -----------------------------------
form -> planner -> blocks  --->   check all -> store -> run -> report
                   picture                      ^
                                   GP17, feed hold, E-stop
```

- **The planner is in the UI** (TypeScript). It turns an operation into a list of simple moves called blocks. The picture draws the same blocks, so what is shown is what runs.
- **The controller stores the complete list before it can start.** It needs nothing more from the screen to finish a move or to stop safely.
- **The controller does not trust the planner.** It checks every block against its own limits.
- **The simulator** (`webapp/internal/serial/sim.go`) runs the same blocks, so the whole flow can be tried without a machine.

### 4.1 Blocks

Positions are whole micrometres in the coordinates of the readout. X is always a radius.

| Block | Form | Meaning |
|---|---|---|
| Rapid | `["r","x",15567]` | Move one axis at rapid speed. Never two axes at once |
| Cut | `["c",14067,-39800,200]` | Straight line to X, Z at 200 µm per turn |
| Thread | `["t",-20000,0,1000]` | Follow the spindle to Z: start index, X pull-out at the end (0: stop in the thread). Pitch and hand are the same for the whole operation, see 8.3 |
| Dwell | `["d",2]` | Wait for 2 turns of the spindle |
| Wait | `["w","pass",1]` | Wait for the operator. 1: skipped when pause mode is off |
| Dial | `["x",14067,10]` | Wait until X is there by hand, within 10 µm on the radius, and Start is pressed |
| Clear | `["k",15567]` | Wait until X is at least this far out by hand, and Start is pressed |

An operation has at most 256 blocks. The planner reports an error if it needs more.

### 4.2 Coordinates

The controller converts all blocks to steps once, when the operation is checked. Until the operation ends it refuses `zero`, `preset`, `set_home`, tool changes, `jog` and `config_set`.

Passes are positioned by counting steps from that one reference, so every pass starts and ends at the same place. The glass scales check the result.

## 5. Operations

Every form also has: tool, material, feed, clearance (default 1 mm), and rpm (a suggestion only, since the operator sets the spindle).

### 5.1 Turning

**Inputs:** start diameter, end diameter, length, depth of cut, finishing allowance (default 0.2 mm per side), finishing feed, spring passes (default 0), optional edge chamfer (needs the X motor).

- Roughing passes are all equal and never deeper than the depth of cut.
- Roughing stops 0.2 mm before the shoulder. With an X motor, the finishing pass cuts to the shoulder and then faces it outward. By hand, the finishing pass ends at the shoulder.

**Example:** Ø 30 to Ø 24, 1 mm depth of cut, 0.2 mm allowance. Three roughing passes at Ø 28.133, 26.267 and 24.400, then finishing at Ø 24.000.

### 5.2 Facing

**Inputs:** outside diameter, amount to remove, depth of cut, finishing allowance, end diameter (default: just past centre by the tool's nose radius).

The tool cuts from the outside to the centre, moves away in Z, and returns in X. The finished face becomes Z0 only if the operator accepts that at the end.

### 5.3 Threading

**Inputs:** thread from the existing tables or a typed pitch, major diameter, length, hand, number of starts, depth, passes, spring passes (default 1), infeed (straight or along the flank).

- Pass depths use the existing schedule: equal chip area, then spring passes. M12 × 1.75 gives 1.073 mm depth in 6 cuts plus 1 spring pass. The first cut is 0.438 mm and the last is 0.094 mm.
- **Flank infeed** with an X motor moves the start in Z by depth × tan(29.5°). The angle is the existing setting `thread_compound_angle`.
- **Every pass starts at the same Z**, approached from the same side, and waits for the spindle index.
- **Several starts:** all starts are cut at one depth before going deeper.

**Room at both ends.** Z needs distance to catch up with the spindle and to stop. The form calculates both from pitch, rpm and acceleration (`a`), with `v = pitch × rpm / 60`:

| M12 × 1.75, a = 100 mm/s² | 300 rpm | 600 rpm |
|---|---|---|
| Run-in before the thread, up to 3 v²/a | 2.3 mm | 9.2 mm |
| Stopping distance after it, v²/2a | 0.4 mm | 1.5 mm |

The form shows the highest rpm that fits the room available.

- **X by hand:** Z slows down in the thread's end, so a relief groove at least as wide as the stopping distance is required.
- **X with a motor:** X pulls out while Z is still in step, and only then does Z stop. At 300 rpm and 100 mm/s² that takes about 0.7 turn, or 1.3 mm, for this thread.
- **Left-hand threads** start at the shoulder and need a groove as wide as the run-in.

### 5.4 Taper

**Inputs:** any two of large diameter, small diameter and angle or ratio, plus the length. The form calculates the rest and shows both the angle per side and the included angle.

- The small end is at the free end of the workpiece.
- Roughing uses straight passes that end short of the taper. Finishing follows the taper.
- **Nose radius:** the planner shifts the path for it. Without that, a 0.4 mm nose on a 5° taper leaves the diameter 0.067 mm too large.

### 5.5 Chamfer

**Inputs:** diameter, size along Z, angle (default 45°), Z of the edge. It works on edges that face the tailstock, alone or as part of turning, and also corrects for the nose radius.

### 5.6 Grooving

**Inputs:** Z position, groove width, bottom diameter, tool width, which corner of the tool Z refers to, peck depth, dwell (default 2 turns).

Wide grooves use side steps of at most 80% of the tool width, then one light pass along the bottom.

### 5.7 Parting

**Inputs:** diameter, Z position, end diameter (0, or the bore), tool width, peck depth, reduced feed below a chosen diameter.

- The tool always leaves in X only, never sideways in the cut.
- The cycle always pauses before the last 2 mm of diameter, even with pause mode off.
- The form asks whether a tailstock centre is in use and refuses to part between centres. It also reminds the operator to decide how the part is caught.

## 6. Cutting values

The screen suggests cutting speed, feed and depth from the material and the tool type. It calculates rpm as `1000 × speed / (π × diameter)`, limited by `spindle_max_rpm`, the operator's chuck limit, and for threads by the room at both ends.

Starting values for turning. They are deliberately cautious and must be checked on the machine:

| Material | HSS, m/min | Carbide, m/min | Rough depth per side | Rough / finish feed, mm/turn |
|---|---|---|---|---|
| Mild steel | 25 | 100 | 1.0 mm | 0.20 / 0.08 |
| Stainless steel | 15 | 70 | 0.7 mm | 0.15 / 0.08 |
| Cast iron | 18 | 70 | 1.0 mm | 0.20 / 0.10 |
| Aluminium | 75 | 200 | 1.5 mm | 0.20 / 0.08 |
| Brass | 60 | 150 | 1.0 mm | 0.15 / 0.08 |
| Plastic (POM) | 100 | 200 | 1.5 mm | 0.20 / 0.10 |

- Grooving and parting start at half the speed and 0.05 mm per turn.
- A changed value is remembered for that tool, material and operation. The spindle speed is remembered as a cutting speed, so that it stays right for another diameter. "Use suggestion" brings the original back.
- Each tool has a type, nose radius, width, and reference corner.
- The spindle may turn at 85% to 110% of the speed asked for. Run-in and stopping distances are worked out for the highest.

## 7. Saved operations

An operation is saved when it finishes, or on request. It has a name, all inputs, tool, material, date and result. It can be repeated, changed or deleted.

- Repeating an operation always goes through Check again. Zero points are not saved.
- The list is stored in that browser or tablet only, like the tools today. The 50 newest are kept, plus any that are pinned.
- The saved format has a version number, a side (`outside`) and a single operation, so inside work and job lists can be added later.

## 8. Controller

### 8.1 States

```
EMPTY -> LOADING -> READY -> RUNNING <-> WAITING
                               |  ^
                               v  |
                              HOLD
RUNNING / WAITING / HOLD -> STOPPING -> EMPTY   (stopped by the operator)
RUNNING -> DONE -> EMPTY
any state -> FAULT
```

`els_state` reports these as `cycle_ready`, `cycle_run`, `cycle_wait`, `cycle_hold` and `cycle_stop`.

### 8.2 Hold, stop and alarm

| Event | X with a motor | X by hand |
|---|---|---|
| **Hold** in a cut | Slows down on the path and keeps its place. Resume continues | The same |
| **Hold** in a thread | Pulls X out in step, then stops Z. Resume repeats the pass | Slows down in the groove. Resume meets the same groove, as today |
| **Stop** in a cut | Slows down, moves X clear, ends | Slows down, ends. The operator moves X clear |
| **Stop** in a thread | Pulls X out in step, then stops Z, ends | Slows down, ends |
| **E-stop** or alarm | Everything stops at once. No retract. The operation is lost | The same |
| **USB lost**, or no sign of life from the screen for 2 s | Hold | Hold |
| **Spindle stops** in a cut | The axes wait. After 2 s: hold | The same |

After an alarm the operation has to be checked again. The reference may have moved.

### 8.3 New commands

| Command | Meaning |
|---|---|
| `{"cmd":"cycle_begin","id":7,"n":18,"box":[11000,17000,-41000,3000],"stock":[15000,0],"pitch":17500,"dir":"rh","starts":1}` | Start loading 18 blocks. The box is the smallest and largest X and Z allowed. The stock is the radius and end face of the workpiece, which no rapid may enter. Threads: advance per turn in 0.1 µm, hand, number of starts |
| `{"cmd":"cycle_add","i":0,"b":["c",14067,-39800,200]}` | Block number `i` |
| `{"cmd":"cycle_check","rpm":[200,900]}` | Check everything. The reply gives the reason, and the block in `i`, if it fails |
| `{"cmd":"cycle_start","id":7}` | Start, continue after a wait, or resume. Refused if the id is not the one checked |
| `{"cmd":"cycle_pause","on":0}` | Switch pause mode |
| `{"cmd":"cycle_repeat"}` | Repeat the last pass. Only while waiting |
| `{"cmd":"cycle_stop"}` | Stop as in 8.2 |
| `{"cmd":"alive"}` | Sign of life from the page, every 500 ms while a cycle is loaded |

`feed_hold` and `resume` work as they do now. A command line can be at most 255 bytes. Blocks can be sent again if a reply is lost.

While a cycle is loaded the status message has `"cyc":{"id":7,"blk":4,"n":18,"wait":"pass","why":"none","pause":true,"off":[0,3]}`. `why` is the reason for a hold (`operator`, `screen`, `spindle`, `position`, `x_moved`), and `off` is scale minus motor for X and Z in µm. After an operation has come to its end the status has `"cyc_done":7`.

### 8.4 What changed in the firmware

`mover.c` makes the straight moves, `cycle.c` loads, checks and runs the blocks, `els_slave.h` is what it shares with the thread code.

| Before | Now |
|---|---|
| A feed or thread runs until someone stops it | Stop at a given position: begin to slow down in time to end exactly there |
| Every stop switches the motor drives off | Drives stay on from start to end of the cycle, or the axis can be pushed out of place |
| Z and X each follow the spindle on their own, and each slows down on its own | On a slanted cut, X follows the steps of Z (or Z those of X), so the tool stays on the line at every speed |
| Jog is the only move without the spindle | A rapid move to a position |
| X uses the speed and acceleration settings of Z | Own settings: `x_max_speed_mm_s`, `x_accel_mm_s2`, `x_backlash_mm`, `x_motor` |
| `z_backlash_mm` was stored but not used | When an axis reverses, the motor first makes the backlash (`z_backlash_mm`, `x_backlash_mm`) in extra steps |
| Pull-out in a thread is not possible | X moves out by a set distance while Z stays in step |
| GP17 is read but does nothing | Cycle start as in 3.1 |
| New settings change the size of the stored block, so its checksum fails and **all settings return to defaults** | A new settings version that reads the old one |

### 8.5 Position check

After every move that ends at rest, the scale is compared with the step count. More than 0.03 mm apart (adjustable) means hold, with the difference on the screen. Resume then goes on from what the scale says. The existing check for a scale that does not follow the motor stays active during moves.

## 9. Safety

### 9.1 E-stop

The firmware and the documents are done. The wiring and the test must be done before any cycle runs on the machine.

- **Wiring:** a switch with two normally closed contacts. One cuts the motor drives' enable or power without any help from firmware. The other connects GP14 to ground.
- **Firmware:** GP14 has a pull-up. A high signal means pressed or broken wire. Without a switch the controller stays in alarm; on the bench, join GP14 to ground.
- **Test:** pressing the switch and unplugging its wire must each stop a moving axis and raise the alarm.

### 9.2 Checks before a cycle can start

The controller refuses to start unless all of these are true:

- No alarm, nothing moving, E-stop released.
- Z and X have been homed since power-up, so that the travel limits are active.
- Every block is inside the travel limits and inside the box.
- Every feed and thread is within the axis speed limits at the highest rpm given.
- Thread run-in and stopping distance fit.
- No rapid enters the workpiece, and the first move starts outside it.
- Z and X are still where they were at the check, within 0.2 mm.
- The spindle is turning forward and its speed is within the given range.
- The screen has been heard from in the last 2 s.

The UI also checks that the cut ends at least 2 mm before the chuck jaws, based on the workpiece length entered. **The controller does not know where the chuck is.** A wrong length or zero point can still cause a crash, so the first pass of a new operation should be watched with a hand on feed hold.

### 9.3 Rules

- Nothing moves without a press, except the moves between passes when pause mode is off.
- Rapids move one axis at a time. X moves out before Z returns.
- A cycle never continues by itself after a hold, a lost connection or an alarm.

## 10. Delivery

The software of stages 1 to 5 is done, for both X setups. It has only run in simulation: the firmware against simulated spindle, motors and scales, and the screen against the simulated lathe. **Every hardware test below is still open**, and stage 0 comes first. The steps are in `docs/integration-test-checklist.md`.

Each stage is usable by itself. Hardware tests follow the stage they belong to.

| Stage | Content | Ready when |
|---|---|---|
| 0. Basis | E-stop change, and the ELS bring-up steps for Z, threads and limits | An axis stops on the real machine by button, limit and unplugged wire |
| 1. Turning with X by hand | Blocks, stop at position, GP17, sign of life, planner, Cycles screen, cutting values, saved operations | Ø 30 to Ø 24 × 40 mm: every pass ends within 0.05 mm of the same Z |
| 2. Threading with X by hand | Thread blocks, return to start, all passes | M12 × 1.75 over 7 passes in one groove, and a nut fits |
| 3. X motor | X settings, rapids, drives held, automatic turning, facing and threading with pull-out | Diameter within 0.03 mm over five parts, and no mark from the drives between passes |
| 4. Tapers and chamfers | Slanted cuts, nose radius | A 5° taper within 0.05° over 40 mm, including after a feed hold |
| 5. Grooving and parting | Plunging, pecking, side steps | A groove within 0.05 mm in width and depth, and a part cut off cleanly |

The tolerances are proposals. They depend on the lathe and should be set after stage 0.

### Tests without a machine

- **Planner:** every operation in both setups. No rapid enters the workpiece, no pass is deeper than asked, and the final shape matches the drawing.
- **Controller:** every refusal in 9.2, hold and stop in every state, and a stop position that is met exactly at every speed.
- **Whole flow:** each operation from form to finish on the simulated lathe, including a lost connection in the middle of a pass.

## 11. Open questions

1. **Tool post:** is it always in front of the work? The spec assumes so. A rear tool post reverses X.
2. **X motor:** which motor, driver and screw pitch? The defaults (3 mm pitch, 1000 steps per turn) give 0.006 mm on the diameter per step.
3. **Chuck limit:** should the highest allowed rpm be stored per chuck, or entered per job?
4. **Sign of life:** should a cycle also hold when only the screen is lost, as written in 8.2, even though the physical buttons still work?
5. **Tablet and browser:** should saved operations move between devices? That needs an export, or storage outside the browser.
