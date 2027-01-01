# Integration Test Checklist

## Prerequisites
- [ ] Pico W flashed with `superdro.uf2`
- [ ] Android tablet with SuperDRO app installed
- [ ] USB-C/A cable connecting Pico W to tablet
- [ ] Spindle encoder wired to GP2/GP3/GP4
- [ ] X-axis scale wired to GP5/GP6
- [ ] E-stop: one normally closed contact between GP14 and ground, the other in the drives' enable or power
- [ ] Engage/feed hold/cycle start buttons on GP15/GP16/GP17

## Connection
- [ ] App detects Pico W on USB connection
- [ ] "No controller" changes to "Ready" once connected
- [ ] Reconnect after USB disconnect/reconnect
- [ ] No crash on rapid connect/disconnect

## DRO Display
- [ ] X and Z positions update when their scales move
- [ ] X and Z positions follow the scales when the axes are moved by hand, steppers off
- [ ] Fast hand traverse out and back returns to the same reading (no lost counts)
- [ ] RPM updates when spindle turns
- [ ] RPM reads 0 when spindle stopped
- [ ] RPM reading is stable (no flicker at constant speed)
- [ ] The numbers and the picture move smoothly on the tablet, with no torn or garbled parts

## Zero / Preset
- [ ] Touch ZERO on X axis — X reads 0.000
- [ ] Touch ZERO on Z axis — Z reads 0.000
- [ ] Touch SET on X axis — enter value — X reads entered value
- [ ] Preset handles negative values correctly

## Unit Conversion
- [ ] mm/in toggle converts displayed values
- [ ] Ø/R toggle doubles/halves X reading
- [ ] Zero works correctly in both unit modes
- [ ] Preset accepts values in current display unit

## Jog (nothing near the chuck, hand on the E-stop)
- [ ] A slide moves only while its key is held, and stops when the finger lifts or slides off
- [ ] It stops when the cable is pulled or the app is left while a key is held
- [ ] The arrows match the direction of movement for Z and X
- [ ] The slide stops within the distance shown beside the keys

## Configuration
- [ ] Settings → Machine settings shows the parameters of the Pico W
- [ ] Editing a value marks it as dirty
- [ ] SAVE sends changed values and persists to flash
- [ ] Derived values (z_steps_per_mm) update after save
- [ ] Config survives Pico W power cycle

## Safety
- [ ] E-stop triggers ALARM state on tablet display, also when idle
- [ ] RESET is refused while the E-stop is still pressed
- [ ] Unplugging the wire at GP14 raises the same alarm, and RESET is refused until it is back
- [ ] The E-stop stops the drives with the Pico unplugged
- [ ] Turning the spindle does not trigger the E-stop
- [ ] LED blinks fast during alarm, slow heartbeat normally
- [ ] Releasing the E-stop and pressing RESET clears the alarm; no axis moves

## Edge Cases
- [ ] App handles malformed JSON from Pico gracefully
- [ ] Very high RPM (>3000) displays correctly
- [ ] Large position values (>400mm) display correctly
- [ ] Negative positions display with sign

---

## Phase 2 — ELS (requires hardware + logic analyser)

See `docs/els-bring-up.md` for the full step-by-step procedure. This section is a condensed pass/fail checklist.

### Prerequisites
- [ ] CL57T closed-loop stepper wired to GP8 (step) / GP9 (dir) / GP10 (enable)
- [ ] Spindle encoder on GP2/GP3 (quad) / GP4 (index), 1000+ PPR optical
- [ ] LS 486C X-axis scale: Ua1+→GP5, Ua2+→GP6, Ua0+→GP7 via 1kΩ/2kΩ dividers
      (or YL-128 MAX490 modules × 3 for proper RS-422 receive; 3.3V VCC bench, 5V production)
- [ ] E-stop wired as above (without a switch the controller stays in alarm; on the bench, join GP14 to ground)
- [ ] Engage / feed-hold / cycle-start buttons on GP15 / GP16 / GP17
- [ ] Logic analyser or oscilloscope available for step pulse verification

### Step 1 — Spindle encoder ring buffer
- [ ] At 300 RPM, `spindle_read_rate_eps()` returns plausible value (within 5%)
- [ ] Index pulse fires once per revolution
- [ ] `spindle_index_fault()` triggers if index is lost for 1.5 revolutions while threading
- [ ] No index fault when the spindle starts or changes speed

### Step 2 — Single-start threading (M3×0.5)
- [ ] `els_set_pitch(0.5)` + `els_engage()` → state = THREADING_ARMED
- [ ] First index pulse → state transitions to THREADING_ENGAGED
- [ ] Webapp: pick a pitch, ENGAGE with the spindle stopped → ARMED, CANCEL returns to DISENGAGED
- [ ] Webapp: ENGAGE with the spindle turning → ENGAGED, Z follows, DISENGAGE stops it
- [ ] Rocking the chuck by about 1° while armed or stopped in mid thread does not fault
- [ ] Step pulses visible on LA at correct rate relative to spindle
- [ ] `els_disengage()` slows Z down to a stop, then state = IDLE
- [ ] M10×1.5 at 200, 500 and 800 RPM: no fault, and scribe passes at all three speeds share one groove after the run-in
- [ ] Spindle forward: RH thread moves toward the chuck (Z decreases), LH away from it; check without a workpiece
- [ ] Direction is right from the first step after jogging the other way

### Step 3 — Soft limits
- [ ] After power-up both UIs show NO LIMITS, and a jog runs at 5 mm/s at most
- [ ] HOME on each axis → LIMITS ON; ZERO and SET do not change where the limits are
- [ ] Jog into each limit at full speed: slows down and stops inside it, no fault
- [ ] Carriage at Z_min: further threading attempt faults with SOFT_LIMIT
- [ ] Z scale unplugged: jog faults with SCALE_MISMATCH within a few mm
- [ ] `config_save` keeps the settings after a power cycle; refused while an axis moves
- [ ] RESET clears fault, returns to IDLE

### Step 4 — Feed hold / resume
- [ ] `els_feed_hold()` while threading → state = THREADING_HOLD, Z slows down and stops
- [ ] `els_feed_hold()` while feeding → state = FEED_HOLD, Z slows down and stops; resume continues
- [ ] Hold and disengage at 5, 10 and 20 mm/s: smooth stop, no driver alarm, overrun about v² / (2 × `z_accel_mm_s2`) (0.13, 0.5 and 2 mm at 100 mm/s²)
- [ ] Threading resume waits for the spindle, then follows the same groove (scribe pass)
- [ ] `els_resume()` → state = THREADING_ENGAGED, Z resumes in sync

### Step 5 — Multi-start threads (2-start M3×1)
- [ ] `CMD_SET_STARTS` with starts=2, start_idx=0 then start_idx=1 produce
      helices offset by exactly 180° (verify with thread gauge or LA)

### Step 6 — Power feed
- [ ] `CMD_START_FEED` on Z axis: carriage moves at correct mm/rev, toward the chuck by default and away from it with `dir` 1
- [ ] The same on X: toward the centre by default (X decreases), away from it with `dir` 1
- [ ] Reversal (spindle direction change) reverses carriage

### Step 7 — Jog
- [ ] `CMD_JOG_START` / `CMD_JOG_STOP` on Z: smooth accel/decel ramp
- [ ] No step pulses after `CMD_JOG_STOP` completes
- [ ] Jog stops by itself when the command is not repeated
- [ ] Feed hold, disengage and unplugging USB each ramp a jog down to a stop

### Step 8 — E-stop
- [ ] LA on the step pins GP8, GP11 and GP18: no pulse at power-up, and none after an alarm or the E-stop except one that is already in progress; every pulse 4 µs long (5 µs on GP18), and at least 2.5 µs between two
- [ ] Trigger E-stop during threading → state = FAULT, Z stops immediately
- [ ] Unplug the GP14 wire during a jog → the same
- [ ] Motors and VFD running for 5 minutes: no false E-stop. If there is one, add 1 kΩ from GP14 to 3.3 V and 100 nF to ground at the Pico
- [ ] `CMD_RESET_FAULT` clears to IDLE

## Turning cycles

Do these after the ELS bring-up and the E-stop test. Start **without a workpiece and with the tool well away from the chuck**, then in plastic or aluminium, and keep a hand on feed hold. Set the machine zero of Z and X first.

### Without cutting

- [ ] Check refuses while Z or X has no machine zero, and names the pass when a limit is in the way
- [ ] Start refuses while the spindle stands, runs backward, or runs at another speed
- [ ] GP17 starts, continues after a pause and resumes after a hold; holding it down does nothing more
- [ ] Feed hold in a pass stops the slide; Resume ends the pass at the same Z
- [ ] Stop moves X clear (with an X motor) and releases the drives
- [ ] E-stop and its unplugged wire stop a running cycle at once, and it has to be checked again
- [ ] Unplug the USB cable in a pass: the slide stops within about 2 s
- [ ] Stop the spindle in a pass: the slide stops with it, and the cycle holds after 2 s
- [ ] With an indicator: Z ends within 0.05 mm of the same place in ten passes. Set `z_backlash_mm` and `x_backlash_mm` until the position hold no longer comes up

### X by hand

- [ ] Ø 30 to Ø 24 × 40 mm: the screen asks for each diameter, and Start stays locked until X is there
- [ ] Turning X inward during a pass makes the cycle hold
- [ ] M12 × 1.75 over all passes stays in one groove, and a nut fits

### X with a motor

- [ ] X moves the right way: a positive move goes away from the centre
- [ ] The diameter is within 0.03 mm over five parts
- [ ] The tool leaves a thread cleanly, and Z stops before the shoulder
- [ ] Feed hold in a thread pulls the tool out, and Resume meets the same groove
- [ ] A 5° taper is within 0.05° over 40 mm, also after a feed hold
- [ ] A groove is within 0.05 mm in width and depth
- [ ] Parting off stops before the last 2 mm, and the part comes off cleanly
