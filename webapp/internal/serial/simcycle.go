package serial

import (
	"encoding/json"
	"math"
)

// Turning cycles on the simulated lathe: the controller's commands, checks and states
// (firmware/src/cycle.c) with much simpler motion. Where a real machine needs hands, the
// simulator has them: it sets the spindle to a speed that was checked, and moves X to
// where the screen asks when X has no motor.

const (
	screenLostS     = 2.0
	simThreadWait   = 0.3 // s until the spindle is at the thread's start
	simHandDelay    = 1.0 // s before the operator reaches for the handwheel
	simHandSpeed    = 2.0 // mm/s
	simCycleClear   = 1.0 // mm outside the workpiece, for a retract
	simMaxBlocks    = 256
	simLimitMargin  = 0.05
	simSettleS      = 0.1
	microPerMm      = 1000.0
	pitchUnitsPerMm = 10000.0
)

type simBlock struct {
	kind     string // r c t d w x k
	word     string // r: the axis, w: what for
	x, z, a  float64
	optional bool
}

// simMove is a straight line, with a speed profile along it.
type simMove struct {
	fromX, fromZ, toX, toZ float64
	done, v                float64 // mm along the line
	perTurn                float64 // 0: rapid
	ofBlock                bool    // not a move back to the start of the pass
}

type simCycle struct {
	id, n        int
	box          [4]float64
	stockX       float64
	stockZ       float64
	pitch        float64
	left         bool
	blocks       []*simBlock
	loading      bool
	driven       bool // the motor moves X
	lo, hi       float64
	i            int
	wait, why    string
	noPause      bool
	doneID       int
	move         *simMove
	extra        []simMove // before the next block, only the ends count
	pulling      bool
	since        float64 // s, when the present wait began
	passI        int
	passZ        float64
	ending, redo bool
	alive        float64
}

func inCycle(state string) bool {
	return len(state) > 6 && state[:6] == "cycle_"
}

func parseSimBlock(raw json.RawMessage) *simBlock {
	var list []interface{}
	if json.Unmarshal(raw, &list) != nil || len(list) == 0 {
		return nil
	}
	b := &simBlock{}
	b.kind, _ = list[0].(string)
	list = list[1:]
	if b.kind == "r" || b.kind == "w" {
		if len(list) == 0 {
			return nil
		}
		b.word, _ = list[0].(string)
		list = list[1:]
	}
	v := [3]float64{}
	for i, n := range list {
		f, ok := n.(float64)
		if !ok || i > 2 {
			return nil
		}
		v[i] = f
	}
	want := map[string]int{"r": 1, "c": 3, "t": 3, "d": 1, "x": 2, "k": 1}
	if n, ok := want[b.kind]; b.kind != "w" && (!ok || n != len(list)) {
		return nil
	}
	switch b.kind {
	case "r":
		if b.word != "x" && b.word != "z" {
			return nil
		}
		b.x, b.z = v[0]/microPerMm, v[0]/microPerMm
	case "c":
		b.x, b.z, b.a = v[0]/microPerMm, v[1]/microPerMm, v[2]/microPerMm
	case "t":
		b.z, b.a = v[0]/microPerMm, v[2]/microPerMm
	case "d":
		b.a = v[0]
	case "w":
		if b.word != "pass" && b.word != "measure" && b.word != "part" {
			return nil
		}
		b.optional = v[0] != 0
	case "x":
		b.x, b.a = v[0]/microPerMm, v[1]/microPerMm
	case "k":
		b.x = v[0] / microPerMm
	}
	return b
}

func (s *simMachine) cycleBegin(c *simCommand) string {
	if s.state == "cycle_ready" {
		s.state = "idle"
	}
	if why := s.atRest(); why != "" {
		return why
	}
	if len(c.Box) != 4 || len(c.Stock) != 2 {
		return "needs id, n, box and stock"
	}
	if c.ID <= 0 || c.N < 1 || c.N > simMaxBlocks {
		return "bad id or number of blocks"
	}
	noPause := s.cycle.noPause
	s.cycle = simCycle{
		id: c.ID, n: c.N, blocks: make([]*simBlock, c.N), loading: true, noPause: noPause,
		stockX: c.Stock[0] / microPerMm, stockZ: c.Stock[1] / microPerMm, left: c.Dir == "lh",
	}
	for i, v := range c.Box {
		s.cycle.box[i] = v / microPerMm
	}
	if c.Pitch != nil {
		s.cycle.pitch = *c.Pitch / pitchUnitsPerMm
	}
	return ""
}

func (s *simMachine) checkPoint(a *simAxis, v float64) string {
	cy := &s.cycle
	lo, hi := cy.box[0], cy.box[1]
	name := "X"
	if a == &s.z {
		lo, hi, name = cy.box[2], cy.box[3], "Z"
	}
	if v < lo-1e-9 || v > hi+1e-9 {
		return "outside the space for this operation"
	}
	min, max := s.limits(a)
	if v+a.offset < min+simLimitMargin || v+a.offset > max-simLimitMargin {
		return "outside the " + name + " travel limits"
	}
	return ""
}

// checkBlock follows the program: x and z are where the tool is.
func (s *simMachine) checkBlock(b *simBlock, x, z *float64) string {
	cy := &s.cycle
	turns := cy.hi / 60
	const into = "rapid move into the workpiece"
	switch b.kind {
	case "r":
		if b.word == "x" {
			if why := s.checkPoint(&s.x, b.x); why != "" {
				return why
			}
			if b.x < *x && b.x < cy.stockX && *z < cy.stockZ {
				return into
			}
			cy.driven, *x = true, b.x
			return ""
		}
		if why := s.checkPoint(&s.z, b.z); why != "" {
			return why
		}
		if *x < cy.stockX && (*z < cy.stockZ || b.z < cy.stockZ) {
			return into
		}
		*z = b.z
	case "c":
		if why := s.checkPoint(&s.x, b.x); why != "" {
			return why
		}
		if why := s.checkPoint(&s.z, b.z); why != "" {
			return why
		}
		if b.a <= 0 || b.a > 5 {
			return "bad feed"
		}
		dx, dz := math.Abs(b.x-*x), math.Abs(b.z-*z)
		if l := math.Hypot(dx, dz); l > 0 && (b.a*turns*dz/l > 0.95*s.config["z_max_speed_mm_s"] ||
			b.a*turns*dx/l > 0.95*s.config["x_max_speed_mm_s"]) {
			return "feed too fast at this spindle speed"
		}
		if dx > 1e-9 {
			cy.driven = true
		}
		*x, *z = b.x, b.z
	case "t":
		v, a := cy.pitch*turns, s.config["z_accel_mm_s2"]
		switch {
		case cy.pitch < 0.1:
			return "bad thread"
		case (b.z >= *z) != cy.left:
			return "thread runs the wrong way"
		case v > 0.9*s.config["z_max_speed_mm_s"]:
			return "thread too fast at this spindle speed"
		case !cy.left && *z-cy.stockZ < 3*v*v/a:
			return "too little room to catch up with the spindle before the thread"
		}
		*z = b.z
		if b.a > 0 {
			cy.driven = true
			*x += b.a
			if why := s.checkPoint(&s.x, *x); why != "" {
				return why
			}
			over := v*(2*math.Sqrt(b.a/s.config["x_accel_mm_s2"])+0.02) + v*v/(2*a)
			if cy.left {
				over = -over
			}
			*z -= over
			if s.checkPoint(&s.z, *z) != "" {
				return "too little room to stop after the thread"
			}
			return ""
		}
		return s.checkPoint(&s.z, *z)
	case "x", "k":
		*x = b.x
		return s.checkPoint(&s.x, b.x)
	}
	return ""
}

func (s *simMachine) cycleCheck(c *simCommand, answer map[string]interface{}) string {
	cy := &s.cycle
	answer["i"] = -1
	if !cy.loading {
		return "begin first"
	}
	if why := s.atRest(); why != "" {
		return why
	}
	if !s.x.homed || !s.z.homed {
		return "set the machine zero of Z and X first"
	}
	if len(c.RPM) != 2 || c.RPM[0] <= 0 || c.RPM[1] < c.RPM[0] || c.RPM[1] > s.config["spindle_max_rpm"] {
		return "bad spindle speed"
	}
	cy.lo, cy.hi = c.RPM[0], c.RPM[1]
	cy.driven = false
	x, z, cuts, hand := s.x.pos, s.z.pos, false, false
	for i, b := range cy.blocks {
		answer["i"] = i
		if b == nil {
			return "block missing"
		}
		if why := s.checkBlock(b, &x, &z); why != "" {
			return why
		}
		cuts = cuts || b.kind == "c" || b.kind == "t" || b.kind == "x"
		hand = hand || b.kind == "x" || b.kind == "k"
	}
	answer["i"] = -1
	switch {
	case !cuts:
		return "nothing to cut"
	case cy.driven && hand:
		return "X is moved both by hand and by motor"
	case cy.driven && !s.booleans["x_motor"]:
		return "needs a motor on X"
	}
	cy.loading = false
	cy.alive = s.t
	s.rpmSet = (cy.lo + cy.hi) / 2
	s.state = "cycle_ready"
	return ""
}

func (s *simMachine) cycleStart() string {
	cy := &s.cycle
	switch s.state {
	case "cycle_ready":
		cy.i, cy.passI, cy.passZ = 0, 0, s.z.pos
	case "cycle_wait":
		b := cy.blocks[cy.i]
		if b.kind == "x" && math.Abs(s.x.pos-b.x) > b.a+1e-9 {
			return "X is not at the position asked for"
		}
		if b.kind == "k" && s.x.pos < b.x-1e-9 {
			return "move the tool clear first"
		}
		if b.kind == "x" {
			cy.passI, cy.passZ = cy.i, s.z.pos
		} else if b.kind == "w" {
			cy.passI, cy.passZ = cy.i+1, s.z.pos
		}
		cy.i++
	case "cycle_hold":
		if cy.redo && cy.move != nil {
			return "still stopping"
		}
		if cy.redo {
			cy.redo = false
			s.backToPass()
		}
	case "cycle_run", "cycle_stop":
		return "already running"
	default:
		return "no cycle is loaded"
	}
	cy.alive = s.t
	cy.wait, cy.why = "none", "none"
	cy.since = s.t
	s.state = "cycle_run"
	return ""
}

// backToPass moves the tool clear, and to where the pass began unless the cycle ends.
func (s *simMachine) backToPass() {
	cy := &s.cycle
	cy.extra = nil
	x := s.x.pos
	if clear := math.Min(cy.stockX+simCycleClear, cy.box[1]); cy.driven && x < clear {
		x = clear
		cy.extra = append(cy.extra, simMove{toX: x, toZ: s.z.pos})
	}
	if !cy.ending {
		cy.extra = append(cy.extra, simMove{toX: x, toZ: cy.passZ})
		cy.i = cy.passI
	}
}

func (s *simMachine) cycleStop() {
	cy := &s.cycle
	if s.state == "cycle_ready" {
		s.state = "idle"
		return
	}
	if !inCycle(s.state) || s.state == "cycle_stop" {
		return
	}
	cy.ending, cy.redo = true, false
	cy.wait, cy.why = "none", "none"
	s.state = "cycle_stop"
	if s.pullOut() {
		return
	}
	if cy.move != nil {
		cy.move.stopHere()
		cy.move.ofBlock = true
	} else {
		s.backToPass()
	}
}

// pullOut ends a thread early, if one is being cut and X has a motor.
func (s *simMachine) pullOut() bool {
	cy := &s.cycle
	if cy.move == nil || cy.pulling || !cy.move.ofBlock || cy.blocks[cy.i].kind != "t" || cy.blocks[cy.i].a == 0 {
		return cy.pulling
	}
	cy.pulling = true
	cy.move = &simMove{fromX: s.x.pos, fromZ: s.z.pos, toX: s.x.pos + cy.blocks[cy.i].a, toZ: s.z.pos}
	return true
}

func (s *simMachine) cycleHold(why string) {
	if s.state != "cycle_run" {
		return
	}
	s.state, s.cycle.why = "cycle_hold", why
	if !s.cycle.pulling && s.pullOut() {
		s.cycle.redo = true
	}
}

// stopHere lets a move end as soon as it has slowed down.
func (m *simMove) stopHere() {
	f := 0.0
	if l := math.Hypot(m.toX-m.fromX, m.toZ-m.fromZ); l > 0 {
		f = m.done / l
	}
	m.toX, m.toZ = m.fromX+(m.toX-m.fromX)*f, m.fromZ+(m.toZ-m.fromZ)*f
}

// advance moves along the line and reports whether it is at the end.
func (s *simMachine) advance(m *simMove, hold bool, dt float64) bool {
	dx, dz := m.toX-m.fromX, m.toZ-m.fromZ
	l := math.Hypot(dx, dz)
	if l < 1e-9 || m.done >= l {
		s.x.pos, s.z.pos, s.x.vel, s.z.vel = m.toX, m.toZ, 0, 0
		return true
	}
	ux, uz := math.Abs(dx)/l, math.Abs(dz)/l
	most, accel := math.Inf(1), math.Inf(1)
	for _, a := range []struct {
		share float64
		name  string
	}{{ux, "x"}, {uz, "z"}} {
		if a.share > 1e-9 {
			most = math.Min(most, s.config[a.name+"_max_speed_mm_s"]/a.share)
			accel = math.Min(accel, s.config[a.name+"_accel_mm_s2"]/a.share)
		}
	}
	want := most
	if m.perTurn > 0 {
		want = math.Min(most, m.perTurn*s.rpm/60)
	}
	if hold {
		want = 0
	}
	want = math.Min(want, math.Sqrt(2*accel*(l-m.done))+0.05)
	if want > m.v {
		m.v = math.Min(want, m.v+accel*dt)
	} else {
		m.v = math.Max(want, m.v-accel*dt)
	}
	m.done = math.Min(l, m.done+m.v*dt)
	s.x.pos, s.z.pos = m.fromX+dx*m.done/l, m.fromZ+dz*m.done/l
	s.x.vel, s.z.vel = m.v*dx/l, m.v*dz/l
	return false
}

func (s *simMachine) stepCycle(dt float64) {
	cy := &s.cycle
	if s.state == "cycle_ready" {
		return
	}
	if s.state == "cycle_run" && s.t-cy.alive > screenLostS {
		s.cycleHold("screen")
	}
	held := s.state == "cycle_hold"

	if s.state == "cycle_wait" {
		s.dialByHand(dt)
		return
	}
	if cy.move != nil {
		if cy.pulling { // Z goes on along the thread meanwhile
			dir := -1.0
			if cy.left {
				dir = 1
			}
			z := dir * cy.pitch * s.rpm / 60 * dt
			cy.move.fromZ += z
			cy.move.toZ += z
		}
		if !s.advance(cy.move, held && !cy.pulling, dt) {
			return
		}
		s.moveDone()
		return
	}
	if held {
		return
	}
	if len(cy.extra) > 0 {
		m := cy.extra[0]
		cy.extra = cy.extra[1:]
		m.fromX, m.fromZ = s.x.pos, s.z.pos
		cy.move = &m
		return
	}
	if cy.ending || cy.i >= cy.n {
		if !cy.ending {
			cy.doneID = cy.id
		}
		s.state = "idle"
		return
	}
	s.beginBlock()
}

func (s *simMachine) moveDone() {
	cy := &s.cycle
	move := cy.move
	cy.move, cy.since = nil, s.t
	switch {
	case cy.pulling:
		cy.pulling = false
		if cy.ending {
			s.backToPass()
		} else if !cy.redo {
			cy.i++
		}
	case !move.ofBlock:
	case cy.ending:
		s.backToPass()
	case cy.blocks[cy.i].kind == "t" && cy.blocks[cy.i].a > 0:
		cy.move = move // the end of the thread
		s.pullOut()
	default:
		cy.i++
	}
}

func (s *simMachine) beginBlock() {
	cy := &s.cycle
	b := cy.blocks[cy.i]
	x, z := s.x.pos, s.z.pos
	switch b.kind {
	case "r":
		if b.word == "x" {
			x = b.x
		} else {
			z = b.z
		}
		cy.move = &simMove{fromX: s.x.pos, fromZ: s.z.pos, toX: x, toZ: z, ofBlock: true}
	case "c":
		if cy.driven {
			x = b.x
		}
		cy.move = &simMove{fromX: s.x.pos, fromZ: s.z.pos, toX: x, toZ: b.z, perTurn: b.a, ofBlock: true}
	case "t":
		if s.t-cy.since < simThreadWait {
			return
		}
		cy.move = &simMove{fromX: x, fromZ: z, toX: x, toZ: b.z, perTurn: cy.pitch, ofBlock: true}
	case "d":
		if s.t-cy.since >= b.a*60/s.rpm {
			cy.i++
		}
	default:
		if b.optional && cy.noPause {
			cy.i++
			cy.passI, cy.passZ = cy.i, s.z.pos
			return
		}
		cy.wait = map[string]string{"x": "dial", "k": "clear", "w": b.word}[b.kind]
		cy.since = s.t
		s.state = "cycle_wait"
	}
}

// dialByHand is the operator at the cross slide.
func (s *simMachine) dialByHand(dt float64) {
	b := s.cycle.blocks[s.cycle.i]
	if (b.kind != "x" && b.kind != "k") || s.t-s.cycle.since < simHandDelay {
		return
	}
	to := b.x
	if b.kind == "k" {
		to = math.Max(b.x+0.1, s.x.pos)
	}
	s.x.pos += math.Max(-simHandSpeed*dt, math.Min(simHandSpeed*dt, to-s.x.pos))
}

func (s *simMachine) cycleStatus() map[string]interface{} {
	cy := &s.cycle
	return map[string]interface{}{
		"id": cy.id, "blk": cy.i, "n": cy.n, "wait": orNone(cy.wait), "why": orNone(cy.why),
		"pause": !cy.noPause, "off": []int{0, 0},
	}
}

func orNone(s string) string {
	if s == "" {
		return "none"
	}
	return s
}

// cycleCommand carries out what belongs to cycles. handled is false for anything else.
func (s *simMachine) cycleCommand(c *simCommand, answer map[string]interface{}) (why string, handled bool) {
	cy := &s.cycle
	switch c.Cmd {
	case "cycle_begin":
		return s.cycleBegin(c), true
	case "cycle_add":
		answer["i"] = c.I
		b := parseSimBlock(c.B)
		switch {
		case b == nil:
			return "bad block", true
		case !cy.loading:
			return "begin first", true
		case c.I < 0 || c.I >= cy.n:
			return "block number out of range", true
		}
		cy.blocks[c.I] = b
		return "", true
	case "cycle_check":
		return s.cycleCheck(c, answer), true
	case "cycle_start":
		if c.ID != 0 && c.ID != cy.id {
			return "another cycle is loaded", true
		}
		return s.cycleStart(), true
	case "cycle_repeat":
		if s.state != "cycle_wait" || (!cy.driven && math.Abs(s.z.pos-cy.passZ) > 1e-6) {
			return "there is no pass to repeat now", true
		}
		cy.wait, s.state = "none", "cycle_run"
		s.backToPass()
		return "", true
	case "cycle_stop":
		s.cycleStop()
		return "", true
	case "cycle_pause":
		cy.noPause = c.On == 0
		return "", true
	}
	if !inCycle(s.state) {
		return "", false
	}
	switch c.Cmd {
	case "zero", "preset", "config_set", "set_home":
		return "stop the cycle first", true
	case "disengage", "disarm":
		s.cycleStop()
	case "feed_hold":
		s.cycleHold("operator")
	case "resume":
		if s.state == "cycle_hold" {
			s.cycleStart()
		}
	default:
		return "", false
	}
	return "", true
}
