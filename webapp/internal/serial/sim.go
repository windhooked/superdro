package serial

import (
	"context"
	"encoding/json"
	"fmt"
	"math"
	"strconv"
	"time"

	"go.uber.org/zap"
)

// The simulated lathe: a running spindle and two driven slides. It takes the controller's
// commands, and refuses what the controller refuses, so that the UI can be tried without
// a machine. It is not a model of how well the real one follows the spindle.

const (
	simStep      = 20 * time.Millisecond
	simIndexWait = 1.2 // s from ENGAGE to the start. Longer than on a machine, so that it can be seen
	simRPM       = 420.0
	jogDefaultMs = 250.0
	jogMaxMs     = 2000.0
	atLimitMm    = 0.05
)

type simAxis struct {
	pos    float64 // mm, as displayed
	vel    float64 // mm/s
	owed   float64 // mm the spindle is ahead of the slide
	homed  bool
	offset float64 // machine position minus displayed position
}

type simMachine struct {
	x, z      simAxis
	t         float64
	rpm       float64
	rpmSet    float64
	cycle     simCycle
	state     string // the controller's els_state
	fault     string
	pitch     float64
	leftHand  bool
	feedMm    float64 // per turn
	feedAxes  int     // 1 = Z, 2 = X, 3 = both
	feedDir   float64
	armedAt   float64
	jog       *simAxis
	jogDir    float64
	jogUntil  float64
	config    map[string]float64
	booleans  map[string]bool
	listOrder []string
}

func newSimMachine() *simMachine {
	return &simMachine{
		x:   simAxis{pos: 14},
		z:   simAxis{pos: 6},
		rpm: simRPM, rpmSet: simRPM,
		state: "idle",
		fault: "none",
		config: map[string]float64{
			"spindle_ppr": 1000, "spindle_quadrature": 4, "spindle_counts_per_rev": 4000,
			"spindle_max_rpm":       3500,
			"z_scale_resolution_mm": 0.005, "z_leadscrew_pitch_mm": 6, "z_steps_per_rev": 1000,
			"z_belt_ratio": 1, "z_max_speed_mm_s": 50, "z_accel_mm_s2": 100, "z_backlash_mm": 0,
			"z_travel_min_mm": -500, "z_travel_max_mm": 0, "z_max_step_rate": 150000,
			"x_scale_resolution_mm": 0.005, "x_steps_per_rev": 1000, "x_leadscrew_pitch_mm": 3,
			"x_belt_ratio": 1, "x_travel_min_mm": -200, "x_travel_max_mm": 0,
			"x_max_speed_mm_s": 20, "x_accel_mm_s2": 100, "x_backlash_mm": 0, "position_tolerance_mm": 0.03,
			"thread_retract_mode": 0, "thread_retract_x_mm": 1, "thread_compound_angle": 29.5,
		},
		booleans: map[string]bool{"x_is_diameter": true, "x_motor": false},
		listOrder: []string{ // what the controller puts in config_list; the rest needs config_get
			"spindle_ppr", "spindle_max_rpm", "z_scale_resolution_mm", "z_leadscrew_pitch_mm",
			"z_steps_per_rev", "z_belt_ratio", "z_steps_per_mm", "x_scale_resolution_mm",
			"x_is_diameter", "z_max_step_rate", "z_travel_min_mm", "z_travel_max_mm",
			"x_travel_min_mm", "x_travel_max_mm", "z_max_speed_mm_s", "z_accel_mm_s2",
		},
	}
}

func (s *simMachine) configValue(key string) (interface{}, bool) {
	switch key { // worked out from the others
	case "spindle_counts_per_rev":
		return s.config["spindle_ppr"] * s.config["spindle_quadrature"], true
	case "z_steps_per_mm", "x_steps_per_mm":
		a := key[:1]
		perMm := s.config[a+"_steps_per_rev"] * s.config[a+"_belt_ratio"] / s.config[a+"_leadscrew_pitch_mm"]
		return math.Round(perMm*1000) / 1000, true
	}
	if b, ok := s.booleans[key]; ok {
		return b, true
	}
	v, ok := s.config[key]
	return v, ok
}

func (s *simMachine) stepsPerMm(axis string) float64 {
	v, _ := s.configValue(axis + "_steps_per_mm")
	return v.(float64)
}

// axis finds "x"/1 or "z"/0, as the controller does.
func (s *simMachine) axis(name interface{}) *simAxis {
	switch name {
	case "x", 1.0:
		return &s.x
	case "z", 0.0:
		return &s.z
	}
	return nil
}

func (s *simMachine) limits(a *simAxis) (min, max float64) {
	name := s.name(a)
	return s.config[name+"_travel_min_mm"], s.config[name+"_travel_max_mm"]
}

func (s *simMachine) name(a *simAxis) string {
	if a == &s.x {
		return "x"
	}
	return "z"
}

// room is the distance left before the travel limit, infinite until the axis is homed.
func (s *simMachine) room(a *simAxis, dir float64) float64 {
	if !a.homed {
		return math.Inf(1)
	}
	min, max := s.limits(a)
	if dir > 0 {
		return max - (a.pos + a.offset)
	}
	return a.pos + a.offset - min
}

func (s *simMachine) fail(fault string) {
	s.state, s.fault = "fault", fault
	s.x.vel, s.z.vel, s.x.owed, s.z.owed = 0, 0, 0, 0
}

// approach changes a slide's speed within the acceleration limit and moves it.
func (s *simMachine) approach(a *simAxis, want, dt float64) {
	change := s.config[s.name(a)+"_accel_mm_s2"] * dt
	a.vel += math.Max(-change, math.Min(change, want-a.vel))
	a.pos += a.vel * dt
}

func (s *simMachine) step(dt float64) {
	s.t += dt
	s.rpm = s.rpmSet + 4*math.Sin(s.t*0.7) + 2*math.Sin(s.t*2.3)

	if inCycle(s.state) {
		s.stepCycle(dt)
		return
	}
	if s.state == "threading_armed" && s.t-s.armedAt >= simIndexWait {
		s.state = "threading_engaged"
	}

	var zPerTurn, xPerTurn float64
	switch s.state {
	case "threading_engaged":
		zPerTurn = -s.pitch
		if s.leftHand {
			zPerTurn = s.pitch
		}
	case "feed_engaged":
		if s.feedAxes&1 != 0 {
			zPerTurn = s.feedMm * s.feedDir
		}
		if s.feedAxes&2 != 0 {
			xPerTurn = s.feedMm * s.feedDir
		}
	case "jog":
		s.stepJog(dt)
		return
	}
	for _, m := range []struct {
		a       *simAxis
		perTurn float64
	}{{&s.x, xPerTurn}, {&s.z, zPerTurn}} {
		if m.perTurn == 0 {
			m.a.owed = 0
			s.approach(m.a, 0, dt)
			continue
		}
		target := m.perTurn * s.rpm / 60
		m.a.owed += target * dt
		before := m.a.pos
		s.approach(m.a, target+m.a.owed*4, dt)
		m.a.owed -= m.a.pos - before
		if s.room(m.a, m.perTurn) < 0 {
			s.fail("soft_limit")
			return
		}
	}
}

func (s *simMachine) stepJog(dt float64) {
	want := 0.0
	if s.t < s.jogUntil {
		accel := s.config[s.name(s.jog)+"_accel_mm_s2"]
		room := math.Max(0, s.room(s.jog, s.jogDir)-atLimitMm/2)
		want = s.jogDir * math.Min(s.config[s.name(s.jog)+"_max_speed_mm_s"], math.Sqrt(2*accel*room)*0.9)
	}
	s.approach(s.jog, want, dt)
	if s.jog.vel == 0 || (want == 0 && math.Abs(s.jog.vel) < 1e-6) {
		s.state, s.jog = "idle", nil
	}
}

func (s *simMachine) machineState() string {
	switch s.state {
	case "threading_engaged":
		return "threading"
	case "threading_hold", "feed_hold", "cycle_hold":
		return "feed_hold"
	case "cycle_run", "cycle_wait", "cycle_stop":
		return "cycle"
	case "jog":
		return "jogging"
	case "fault":
		return "alarm"
	}
	return "idle" // also while armed and in power feed, as the controller reports it
}

func (s *simMachine) status() json.RawMessage {
	mach := func(a *simAxis) interface{} {
		if !a.homed {
			return nil
		}
		return round3(a.pos + a.offset)
	}
	dir := "rh"
	if s.leftHand {
		dir = "lh"
	}
	status := map[string]interface{}{
		"pos":       map[string]float64{"x": round3(s.x.pos), "z": round3(s.z.pos)},
		"rpm":       math.Round(s.rpm),
		"state":     s.machineState(),
		"fh":        s.machineState() == "feed_hold",
		"pitch":     round3(s.pitch),
		"dir":       dir,
		"els_state": s.state,
		"els_fault": s.fault,
		"z_backlog": math.Round(s.z.owed * s.stepsPerMm("z")),
		"x_backlog": math.Round(s.x.owed * s.stepsPerMm("x")),
		"x_mach":    mach(&s.x),
		"z_mach":    mach(&s.z),
		"estop":     false,
	}
	if inCycle(s.state) {
		status["cyc"] = s.cycleStatus()
	} else if s.cycle.doneID != 0 {
		status["cyc_done"] = s.cycle.doneID
	}
	data, _ := json.Marshal(status)
	return data
}

func round3(v float64) float64 { return math.Round(v*1000) / 1000 }

// atRest says why nothing new can start now. Empty if it can.
func (s *simMachine) atRest() string {
	switch s.state {
	case "idle":
		return ""
	case "fault":
		return "reset the alarm first"
	}
	return "stop the present motion first"
}

type simCommand struct {
	Cmd   string      `json:"cmd"`
	Axis  interface{} `json:"axis"`
	Value interface{} `json:"value"`
	Key   string      `json:"key"`
	Pos   float64     `json:"pos"`
	Pitch *float64    `json:"pitch"`
	Dir   interface{} `json:"dir"` // "rh"/"lh" for a thread, 1/-1 for a feed or jog
	UmRev float64     `json:"um_rev"`
	Axes  *int        `json:"axes"`
	Ms    *float64    `json:"ms"`

	// Turning cycles
	ID    int             `json:"id"`
	N     int             `json:"n"`
	Box   []float64       `json:"box"`   // um
	Stock []float64       `json:"stock"` // um
	I     int             `json:"i"`
	B     json.RawMessage `json:"b"`
	RPM   []float64       `json:"rpm"`
	On    int             `json:"on"`
}

// setHand takes the direction of a thread. It returns why not, or nothing.
func (s *simMachine) setHand(dir interface{}) string {
	switch dir {
	case nil:
	case "rh":
		s.leftHand = false
	case "lh":
		s.leftHand = true
	default:
		return "dir must be rh or lh"
	}
	return ""
}

// command carries out one command and returns the controller's answer.
func (s *simMachine) command(raw json.RawMessage) json.RawMessage {
	var c simCommand
	if err := json.Unmarshal(raw, &c); err != nil || c.Cmd == "" {
		return nil
	}
	if c.Cmd == "alive" {
		s.cycle.alive = s.t
		return nil
	}
	answer := map[string]interface{}{}
	refused := s.carryOut(&c, answer)
	answer["ack"], answer["ok"] = c.Cmd, refused == ""
	if refused != "" {
		answer["err"] = refused
	}
	data, _ := json.Marshal(answer)
	return data
}

func (s *simMachine) carryOut(c *simCommand, answer map[string]interface{}) string {
	if why, handled := s.cycleCommand(c, answer); handled {
		return why
	}
	switch c.Cmd {
	case "zero", "preset":
		a := s.axis(c.Axis)
		if a == nil {
			return "unknown axis"
		}
		value, _ := c.Value.(float64)
		a.offset += a.pos - value
		a.pos = value

	case "set_home":
		a := s.axis(c.Axis)
		if a == nil {
			return "missing or unknown axis"
		}
		if s.state != "idle" && s.state != "fault" {
			return "stop motion first"
		}
		a.homed, a.offset = true, c.Pos-a.pos

	case "set_pitch":
		if c.Pitch == nil && c.Dir == nil {
			return "missing pitch"
		}
		if why := s.atRest(); why != "" {
			return why
		}
		if c.Pitch != nil {
			rate := *c.Pitch * s.stepsPerMm("z") * s.config["spindle_max_rpm"] / 60
			if *c.Pitch <= 0 || rate > s.config["z_max_step_rate"] {
				return "invalid pitch or would exceed max step rate"
			}
		}
		if why := s.setHand(c.Dir); why != "" {
			return why
		}
		if c.Pitch != nil {
			s.pitch = *c.Pitch
		}

	case "engage":
		if s.pitch <= 0 {
			return "set a pitch first"
		}
		if why := s.atRest(); why != "" {
			return why
		}
		if why := s.setHand(c.Dir); why != "" {
			return why
		}
		s.state, s.armedAt = "threading_armed", s.t

	case "feed":
		axes, dir := 1, -1.0
		if c.Axes != nil {
			axes = *c.Axes
		}
		if d, ok := c.Dir.(float64); ok {
			dir = d
		}
		switch {
		case c.UmRev <= 0 || c.UmRev > 0xFFFF:
			return "missing or invalid um_rev"
		case axes < 1 || axes > 3:
			return "axes must be 1, 2 or 3"
		case dir != 1 && dir != -1:
			return "dir must be 1 or -1"
		}
		if why := s.atRest(); why != "" {
			return why
		}
		s.feedMm, s.feedAxes, s.feedDir = c.UmRev/1000, axes, dir
		s.state = "feed_engaged"

	case "disengage", "disarm":
		if s.state != "fault" && s.state != "jog" {
			s.state = "idle"
		}

	case "feed_hold":
		switch s.state {
		case "threading_armed":
			s.state = "idle" // not started yet: a hold cancels it
		case "threading_engaged":
			s.state = "threading_hold"
		case "feed_engaged":
			s.state = "feed_hold"
		}

	case "resume":
		switch s.state {
		case "threading_hold":
			s.state = "threading_engaged"
		case "feed_hold":
			s.state = "feed_engaged"
		}

	case "jog":
		a := s.axis(c.Axis)
		dir, _ := c.Dir.(float64)
		if a == nil {
			return "missing or unknown axis"
		}
		if dir == 0 {
			return "missing dir"
		}
		dir = math.Copysign(1, dir)
		if s.room(a, dir) <= atLimitMm {
			return "at travel limit"
		}
		if s.state != "idle" && (s.state != "jog" || s.jog != a || s.jogDir != dir) {
			return "jog failed"
		}
		ms := jogDefaultMs
		if c.Ms != nil {
			ms = math.Min(*c.Ms, jogMaxMs)
		}
		s.state, s.jog, s.jogDir, s.jogUntil = "jog", a, dir, s.t+ms/1000

	case "jog_stop":
		s.jogUntil = 0

	case "reset_fault":
		if s.state == "fault" {
			s.state, s.fault = "idle", "none"
		}

	case "config_get":
		v, ok := s.configValue(c.Key)
		if !ok {
			return "unknown key"
		}
		answer["key"], answer["value"] = c.Key, v

	case "config_set":
		if _, ok := s.booleans[c.Key]; ok {
			s.booleans[c.Key] = c.Value == "true" || c.Value == "1" || c.Value == true
			return ""
		}
		if _, ok := s.config[c.Key]; !ok {
			return "unknown key"
		}
		v, err := strconv.ParseFloat(fmt.Sprint(c.Value), 64)
		if err != nil {
			return "missing value"
		}
		s.config[c.Key] = v

	case "config_save":
		if s.state != "idle" && s.state != "fault" {
			return "stop motion first"
		}

	case "config_list":
		params := map[string]interface{}{}
		for _, key := range s.listOrder {
			params[key], _ = s.configValue(key)
		}
		answer["params"] = params

	default:
		return "unknown command"
	}
	return ""
}

func (m *Manager) runSimulated(ctx context.Context) {
	m.logger.Info("Simulated lathe running", zap.Float64("rpm", simRPM))
	m.sendMeta(true, "simulated")

	s := newSimMachine()
	ticker := time.NewTicker(simStep)
	defer ticker.Stop()
	send := func(msg json.RawMessage) {
		if msg == nil {
			return
		}
		select {
		case m.statusCh <- msg:
		default:
		}
	}
	for n := 0; ; n++ {
		select {
		case cmd := <-m.commandCh:
			send(s.command(cmd))
		case <-ticker.C:
			s.step(simStep.Seconds())
			if n%2 == 0 {
				send(s.status())
			}
		case <-ctx.Done():
			return
		}
	}
}
