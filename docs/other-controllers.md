# Which controller — Comparison and decision

Status, 1 January 2027. Compares the Pico W with LinuxCNC, grblHAL and the electronic leadscrews made for hobby lathes. Nothing described here for LinuxCNC or grblHAL has been built or tried.

## 1. Decision

**The Pico W stays**, and is meant to become a kit or product that others can buy.

| Question | Decision |
|---|---|
| What makes it worth buying | Ease of use first: clear screens, pictures, guided cycles |
| Glass scales | Optional. They add the true position while turning by hand, and a check on the motors |
| G-code | Later, on the Pico: a small set of commands that uses the same checked moves as the cycles |
| LinuxCNC, grblHAL | Not pursued. Sections 2 to 8 keep the findings in case that changes |
| Next step | The [bench test](bench-test.md). The controller board is routed after it |

### 1.1 What already exists

SuperDRO is **not the only one**. Others cover large parts of it:

| | Drives | Automatic cycles | Glass scales | Screen | To buy |
|---|---|---|---|---|---|
| **SuperDRO** | Z, or Z and X | Turning, facing, threads, tapers, chamfers, grooves, parting | Needed today | Tablet or browser | Not yet |
| **NanoELS H5** | Z and X | Turning, facing, cones, parting, threads, G-code | Terminals exist, "aren't used in the code yet" | Touch screen, keyboard; web page "experimental" | Parts list and board files |
| **Rocketronics ELS 4** | Not checked | Threads, also tapered and multi-start | Not checked | Colour display and keys | Yes, finished |
| **Clough42 ELS** | Z | None: it replaces the change gears | No | Digits and keys | Build it yourself |
| **TouchDRO** | Nothing | None, a readout only | Yes | Tablet | Yes |

No product was found that checks the motors against glass scales and leaves the handwheels usable. That is not proof: the maker's site of the ELS 4 could not be reached, and one hobby build with a Teensy 4.1 and a glass scale was not looked into. NanoELS is the one to measure against: it already has G-code and the same cycles in large part.

### 1.2 What this means for the work

1. **The bench test** comes first. Nothing has run on real hardware.
2. **Working without scales** has to be built. Today cycles and travel limits are refused or stop with a fault without them. Without scales the position comes from the motor's steps, so it is lost when someone turns a handwheel, and the screen has to say so.
3. **Testing with other people**, early and repeatedly, because ease of use is the main argument.
4. **Setting up without help:** motor direction, steps per mm, encoder and limits, led by the screen. Today these are entries in a list.
5. **Rules for selling it.** In the EU the new Machinery Regulation (2023/1230) applies from 20 January 2027. Whether a control for retrofitting falls under it, and which other rules apply, needs a specialist before the design is final, because it can change the E-stop circuit and the housing.

## 2. The controllers compared

| | Pico W, today | LinuxCNC + Mesa | LinuxCNC + Stepper Ninja | grblHAL |
|---|---|---|---|---|
| Runs on | Pico W | PC with Ethernet | PC, or Raspberry Pi 4 | Microcontroller board |
| G-code | No | Yes | Yes | Yes |
| Threading | Yes, not yet tried on a machine | Yes: G33, G76 | Yes, through LinuxCNC | Listed as complete on STM32F7 and H7, unfinished on Teensy 4.x, not available on the Pico |
| Encoder inputs | 3 | 1 on the 7I96S, 4 more on the 7I85S | Up to 8 on a Pico, 12 on a Pico 2 | 1 on a Teensy 4.1 |
| Readout follows the handwheels | Yes | Yes, with the drives off (section 4) | The same | No support found for scales |
| Hold during a thread | Yes | After the pass | After the pass | Not checked |
| Ready-made hardware | No, own board | Yes | Partly: breakout boards exist | Yes |
| Maturity | Tested in simulation | In wide use | Small project, no releases published | Established; spindle sync is called "preliminary" |
| Cost of the electronics | About $44 a board at five, estimated | $149 + $69 = $218, plus a PC | Not priced | Not priced |

**Mesa.** Each encoder input takes RS-422 or 5 V TTL and has an index. Mesa's manual names the 7I85S as a card for the 7I96S's expansion connector. The 7I95T does it on one card, with six encoders, for $249, but was out of stock. None of these cards is specified for a scale with 1 Vpp sine signals, so the X scale's label has to be read first here too.

**Stepper Ninja** is LinuxCNC as well, so the software in this plan works with both. It needs a wired Ethernet chip (W5500 or W5100S) and doesn't mention the Pico W. The existing board design would not fit as it is: on the W5500-EVB-Pico the Ethernet chip takes GP16 to GP21, which the board uses for feed hold, cycle start, the spindle inverter and the Z scale.

**grblHAL** needs no PC. It fits lathes that are always driven by motors, and can be added later for their owners (section 7, step 6). It does not meet the handwheel requirement.

## 3. What could be reused

| Part | Lines | With LinuxCNC or grblHAL |
|---|---|---|
| Screens, lathe picture, cycle planner (`webapp/ui`) | 3,270 | Kept. Only `link.ts` knows how the controller is connected. Some texts and buttons depend on what the controller can do |
| Web server (`webapp`) | | Kept. Gets a choice of controllers |
| Cycle checks (`simcycle.go`) | | Kept. The simulator already has the checks in Go: limits, speeds, run-in, rapids into the work. They move out of it |
| JSON messages | | Kept as the common language between screens and controllers |
| Firmware: motion and cycles | 2,460 | Not used. LinuxCNC or grblHAL does this |
| Firmware: messages | 760 | Not used |
| Firmware: Pico hardware | 1,170 | Not used |
| Android app | | Not used at first. It only speaks USB. The tablet opens the page in its browser instead |
| Controller board | | Not used with Mesa |

The motion code could be moved to a Teensy: most of it has no Pico hardware calls. That would give neither G-code nor ready-made hardware, so it is not part of this plan.

## 4. Turning by hand under LinuxCNC

LinuxCNC expects to be the only one that moves an axis. Its source code shows what happens when someone else does:

- **Machine off:** the commanded position is set to the measured one all the time. Crank the slide and the readout follows. When the machine is switched on, it carries on from there.
- **Machine on:** if the measured position leaves the commanded one by more than the allowed error, LinuxCNC reports a fault and switches off.

So the screens need two modes, and have to show clearly which one is active:

| Mode | Drives | Who moves | Used for |
|---|---|---|---|
| **By hand** | Off | The handwheels | Readout, turning by hand |
| **Driven** | On | The motors | Power feed, jogging, threading, cycles, G-code |

Starting a feed, jog, thread or cycle switches to *driven*. Its end or a stop switches back. This switch may only happen at rest.

| Today | Under LinuxCNC |
|---|---|
| Power feed until stopped | `G95 G1` to the travel limit. Hold, resume and stop work |
| Arm and engage a thread, disengage at any moment | `G33` to a **Z position entered beforehand**. Disengaging means aborting: the tool stops in the groove |
| Hold in a thread pulls the tool out or slows down, then meets the same groove | The pass runs to its end, then it holds |
| Cycles with X by hand | Possible. X must then be set up as an axis without feedback, with its scale read separately, or dialling a depth causes a fault |
| Motor and scale are compared | Has to be added, for example as the allowed following error |
| Opening the half-nut while driven | Causes that fault, if the scale is compared |

**To settle on the bench:** where LinuxCNC gets the position from while driven. The proposal is to copy today's behaviour: the scale by hand, the motor's steps while driven, and a comparison of the two. Feeding the scale straight into the motor control is the other way. Users report that it needs careful tuning.

## 5. Structure

```
 Browser or tablet
   screens, cycle planner              (unchanged)
        |  JSON over WebSocket
 superdro-web (Go)
   controller: Pico over USB | simulator | LinuxCNC | grblHAL later
   cycle checks, cycle -> G-code       (new place, new)
        |  JSON, this computer only
 superdro-linuxcnc (small Python program, new)
   LinuxCNC's own Python interface, and the encoder values from HAL
        |
 LinuxCNC -> HAL -> Mesa cards or Stepper Ninja -> drives, scales, spindle encoder
```

- **Python** is used only because LinuxCNC offers its interface there: it sends moves, starts and pauses programs, and reports position and state.
- **Safety functions stay below the Python program**, in LinuxCNC's hardware layer (HAL): E-stop, travel limits, the feed hold button, and a hold when the Python program stops responding.
- **What the controller can do** becomes a new message on connecting: scales, motor on X, hold in a thread, G-code, settings it accepts. The screens hide or explain the rest, as they already do without a motor on X.

### 5.1 State

| On screen | LinuxCNC |
|---|---|
| E-stop | E-stop state |
| Fault | Error message, and the machine switched itself off |
| By hand, at rest | Machine off, E-stop released |
| Feed, thread, cycle | Driven, program or command running. The adapter remembers which |
| Waiting | At rest between passes, the adapter holds back the next one |
| Spindle speed, positions | Encoder values from HAL, not LinuxCNC's commanded ones |

### 5.2 Cycles

The planner's list of moves stays. The server translates it, one pass at a time, and sends the next pass only after a press or with pause mode off. Pausing, measuring and repeating a pass then work as today and need no stops in the G-code.

Every pass starts with `G8 G18 G21 G90 G95`: X as a radius, lathe plane, mm, absolute positions, feed per turn.

| Move | G-code |
|---|---|
| Rapid, X or Z | `G0 X…` or `G0 Z…` |
| Cut to X, Z | `G1 X… Z… F…` |
| Thread to Z | `G33 Z… K…`, with K the advance per turn |
| Pull-out at the end of a thread | A second `G33 X… Z… K…` directly after it. K counts along the slanted path, so it is larger than the advance |
| Another start of a thread | Begin one pitch further away in Z for each start. The development version also has `G33 … D…`, an angle after the index; version 2.9 does not |
| Dwell, in turns | `G4 P…`, in seconds, from the spindle speed |
| Wait for the operator | End of the pass. The server waits |
| Dial X, move X clear | End of the pass. The server reads the X scale and releases the start button |

`G33` is refused unless LinuxCNC believes the spindle is on. On a lathe whose spindle is started by hand, the adapter sends `M3` with the measured speed, and the output goes nowhere.

`G76` is not used for the cycles. It would replace the planner's own depths and passes, which the picture shows.

## 6. Safety

What the firmware does today and someone else has to do:

| Today in the firmware | Then |
|---|---|
| E-stop cuts the drives without software | Stays in the wiring, with a second contact to LinuxCNC |
| Travel limits | LinuxCNC's own, after setting machine zero. Needed after every power-up, as now |
| Checks before a cycle | The server's checks, plus LinuxCNC's own |
| Screen lost for 2 s: hold | The Python program holds. If that fails too, HAL does |
| Spindle stops in a cut: the axes wait, then hold | To be tested. `G95` follows the measured speed |
| Spindle outside the checked speed range | The server checks before every pass |
| Motor and scale disagree | See section 4 |

Two points are new:

- **A hold in a thread takes until the end of the pass.** The screen has to say "Holds after this pass". Only E-stop, or an abort with the tool in the groove, is faster.
- **The page is reachable over the network** when a tablet uses it. It has no login: whoever can open it can move the machine. Put the computer and the tablet on their own network, or add a login first.

## 7. Steps, if LinuxCNC is taken up again

| Step | Content | Done when |
|---|---|---|
| **1. Separate screens and controller** | One interface in the server for Pico and simulator. Cycle checks out of the simulator. The "what I can do" message | Everything works as before with Pico and simulator, all tests pass |
| **2. LinuxCNC in simulation** | The Python program, the translation into G-code, by-hand and driven mode, on LinuxCNC's simulated lathe. No hardware | All seven operations run, and the tool path matches the planner's |
| **3. On the bench** | Mesa cards, a spindle encoder, one scale, one motor | Section 4 is settled, a thread meets its groove ten times, E-stop and lost connection stop the motor |
| **4. On the lathe** | Wiring, limits, the existing [test checklist](integration-test-checklist.md) adapted | The checklist passes, first in air, then in material |
| **5. G-code programs** | Load a file, see its path, run it, hold it | A program from a CAM system runs |
| **6. Other lathes** | Installation guide. An adapter for grblHAL, without scales | Someone else's lathe runs with it |

**Two decisions on the way**

- **After step 2: buy the cards?** Up to then nothing has been spent, and the work also benefits the Pico version.
- **After step 3: keep the Pico version?** If turning by hand or threading is clearly worse under LinuxCNC, the Pico stays for lathes used mainly by hand, and LinuxCNC is for lathes that run G-code.

## 8. Risks

| Risk | How it is met |
|---|---|
| Switching between by hand and driven feels clumsy, or the slide jumps | Tried in step 2, measured in step 3, before anything is built into the lathe |
| No hold in a thread is not acceptable | Decide before step 3. A gear-like link between spindle and motor inside HAL could avoid it; a [project by another LinuxCNC user](https://github.com/tinic/ElectronicLeadscrew) works like a gearbox, but would leave G-code and cycles to be combined with it |
| The PC is too slow or irregular for the control loop | LinuxCNC's latency test on that PC before buying the cards |
| The X scale gives 1 Vpp sine signals | Read its label now. It would need a converter in front of any of these controllers |
| Backlash of a normal leadscrew spoils G-code contours | Measure it. Backlash compensation helps when only one side of the screw is loaded |
| Two controllers to maintain | One set of tests that every controller has to pass, and the decision after step 3 |

**Licences.** SuperDRO is under the MIT licence, grblHAL under GPL version 3. Talking to it from a separate program keeps the two apart. Code built into grblHAL would have to be under its licence. LinuxCNC is under GPL version 2. What that means for the Python program, which uses LinuxCNC's own library, has to be settled before it is published.

## 9. Open questions

The first one also matters for the bench test and the board. The others only for LinuxCNC.

1. What does the X scale's label say: the exact model, and 1 Vpp or TTL?
2. Is a hold at the end of the thread pass acceptable?
3. Which motor and screw for X? G-code needs both axes driven.
4. Is there a PC for the lathe? It needs an Ethernet port for the cards.
5. Should the Android app stay, with a network connection, or is the tablet's browser enough?

## 10. Sources

Read on 1 January 2027. Prices and stock change.

- LinuxCNC: [G33, G95](https://linuxcnc.org/docs/html/gcode/g-code.html), [Python interface](https://linuxcnc.org/docs/html/config/python-interface.html), [motion pins](https://linuxcnc.org/docs/html/man/man9/motion.9.html), and the source code of the development version: [`control.c`](https://github.com/LinuxCNC/linuxcnc/blob/master/src/emc/motion/control.c) for hand moves and the hold button, [`tp.c`](https://github.com/LinuxCNC/linuxcnc/blob/master/src/emc/tp/tp.c) for pausing in a thread. Version 2.9 has the same lines for hand moves and for pausing in a thread
- Scale as motor feedback: [LinuxCNC forum](https://forum.linuxcnc.org/49-basic-configuration/34750-stepper-motors-and-linear-scale-closed-loop-setup), first page only
- Mesa: [7I96S](https://store.mesanet.com/index.php?route=product/product&product_id=374) and its [manual](http://www.mesanet.com/pdf/parallel/7i96sman.pdf), [7I85S](https://store.mesanet.com/index.php?route=product/product&product_id=125) and its [manual](http://www.mesanet.com/pdf/parallel/7i85sman.pdf), [7I95T](https://store.mesanet.com/index.php?route=product/product&product_id=383)
- Stepper Ninja: [project page](https://github.com/atrex66/stepper-ninja). Pins of the W5500-EVB-Pico: [NuttX](https://nuttx.apache.org/docs/latest/platforms/arm/rp2040/boards/w5500-evb-pico/index.html)
- Leadscrews: [NanoELS H5](https://github.com/kachurovskiy/nanoels/tree/main/h5), [Clough42](https://github.com/clough42/electronic-leadscrew), [TouchDRO](https://www.touchdro.com/), [Rocketronics ELS 4](https://www.rocketronics.de/en/els/) (only as quoted by a search engine), [Teensy 4.1 build](https://hobby-machinist.com/threads/an-electronic-lead-screw-controller-using-a-teensy-4-1.99609/page-51) (not read)
- Machinery Regulation: [European Commission](https://single-market-economy.ec.europa.eu/sectors/mechanical-engineering/machinery_da), [BAuA](https://www.baua.de/EN/Topics/Work-design/Machine-and-operational-safety/Machinery/Machinery-Directive-Revision)
- grblHAL: [boards and what they support](https://github.com/grblHAL/drivers), [Teensy 4.x](https://github.com/grblHAL/iMXRT1062), [spindle sync](https://github.com/grblHAL/core/wiki/Spindle-sync), [idea of using linear encoders](https://github.com/grblHAL/core/discussions/563)
