package serial

import (
	"encoding/json"
	"fmt"
	"math"
	"strings"
	"testing"
)

const simHead = `"box":[0,15000,-40000,12000],"stock":[10000,0],"pitch":15000,"dir":"rh","starts":1`

// lathe is homed, with the tool at radius 12, 2 mm in front of a bar of 20 mm diameter.
func lathe(t *testing.T, xMotor bool) *simMachine {
	s := newSimMachine()
	for _, c := range []string{
		`{"cmd":"preset","axis":"x","value":12}`, `{"cmd":"preset","axis":"z","value":2}`,
		`{"cmd":"set_home","axis":"x","pos":-20}`, `{"cmd":"set_home","axis":"z","pos":-50}`,
		fmt.Sprintf(`{"cmd":"config_set","key":"x_motor","value":"%v"}`, xMotor),
	} {
		must(t, s, c)
	}
	return s
}

func loadCycle(t *testing.T, s *simMachine, blocks string) (bool, string) {
	t.Helper()
	list := strings.Fields(blocks)
	must(t, s, fmt.Sprintf(`{"cmd":"cycle_begin","id":7,"n":%d,%s}`, len(list), simHead))
	for i, b := range list {
		must(t, s, fmt.Sprintf(`{"cmd":"cycle_add","i":%d,"b":%s}`, i, b))
	}
	return order(t, s, `{"cmd":"cycle_check","rpm":[280,320]}`)
}

// runTo runs with the screen connected until this state, and returns the smallest
// radius and Z on the way.
func runTo(t *testing.T, s *simMachine, state string) (minX, minZ float64) {
	t.Helper()
	minX, minZ = math.Inf(1), math.Inf(1)
	for i := 0; i < 20000 && s.state != state; i++ {
		s.command(json.RawMessage(`{"cmd":"alive"}`))
		s.step(0.02)
		minX, minZ = math.Min(minX, s.x.pos), math.Min(minZ, s.z.pos)
	}
	if s.state != state {
		t.Fatalf("still %s in block %d, x %.3f z %.3f", s.state, s.cycle.i, s.x.pos, s.z.pos)
	}
	return minX, minZ
}

func near(t *testing.T, what string, got, want float64) {
	t.Helper()
	if math.Abs(got-want) > 0.01 {
		t.Errorf("%s is %.3f, want %.3f", what, got, want)
	}
}

const simTurning = `["r","x",9000] ["c",9000,-20000,200] ["r","x",11000] ["r","z",2000] ["w","pass",1]
	["r","x",8500] ["c",8500,-20000,200] ["r","x",11000] ["r","z",2000]`

func TestSimCycleTurnsWithTheXMotor(t *testing.T) {
	s := lathe(t, true)
	if ok, why := loadCycle(t, s, simTurning); !ok {
		t.Fatal(why)
	}
	must(t, s, `{"cmd":"cycle_start","id":7}`)
	x, z := runTo(t, s, "cycle_wait")
	near(t, "first pass", x, 9)
	near(t, "its end", z, -20)
	if !strings.Contains(string(s.status()), `"wait":"pass"`) || s.machineState() != "cycle" {
		t.Error(string(s.status()))
	}
	must(t, s, `{"cmd":"cycle_repeat"}`)
	x, _ = runTo(t, s, "cycle_wait")
	near(t, "repeated pass", x, 9)
	must(t, s, `{"cmd":"cycle_start"}`)
	x, _ = runTo(t, s, "idle")
	near(t, "second pass", x, 8.5)
	if !strings.Contains(string(s.status()), `"cyc_done":7`) {
		t.Error(string(s.status()))
	}
}

func TestSimCycleThreadsWithXByHand(t *testing.T) {
	s := lathe(t, false)
	ok, why := loadCycle(t, s, `["k",11000] ["r","z",6000] ["x",9700,20] ["t",-15000,0,0] ["k",10500] ["r","z",6000]`)
	if !ok {
		t.Fatal(why)
	}
	must(t, s, `{"cmd":"cycle_start"}`)
	runTo(t, s, "cycle_wait")
	must(t, s, `{"cmd":"cycle_start"}`)
	runTo(t, s, "cycle_wait")
	if ok, why := order(t, s, `{"cmd":"cycle_start"}`); ok || why != "X is not at the position asked for" {
		t.Error(ok, why)
	}
	for i := 0; i < 200; i++ { // the simulated operator dials
		s.step(0.02)
	}
	must(t, s, `{"cmd":"cycle_start"}`)
	x, z := runTo(t, s, "cycle_wait")
	near(t, "depth", x, 9.7)
	near(t, "end", z, -15)
	for i := 0; i < 200; i++ {
		s.step(0.02)
	}
	must(t, s, `{"cmd":"cycle_start"}`)
	runTo(t, s, "idle")
	near(t, "return", s.z.pos, 6)
}

func TestSimCycleHoldAndStop(t *testing.T) {
	thread := `["r","z",6000] ["r","x",9700] ["t",-15000,0,1300] ["r","z",6000]`
	start := func(blocks string) *simMachine {
		s := lathe(t, true)
		if ok, why := loadCycle(t, s, blocks); !ok {
			t.Fatal(why)
		}
		must(t, s, `{"cmd":"cycle_start"}`)
		for s.z.pos > -5 {
			s.command(json.RawMessage(`{"cmd":"alive"}`))
			s.step(0.02)
		}
		return s
	}

	s := start(simTurning)
	must(t, s, `{"cmd":"feed_hold"}`)
	run(s, 1)
	near(t, "x on hold", s.x.pos, 9)
	must(t, s, `{"cmd":"resume"}`)
	_, z := runTo(t, s, "cycle_wait")
	near(t, "end after a hold", z, -20)

	s = start(thread)
	must(t, s, `{"cmd":"feed_hold"}`)
	run(s, 1)
	near(t, "x pulled out of the thread", s.x.pos, 11)
	must(t, s, `{"cmd":"resume"}`)
	x, z := runTo(t, s, "idle")
	near(t, "depth of the repeated pass", x, 9.7)
	if z > -15 {
		t.Error("repeated pass ends at", z)
	}

	for _, blocks := range []string{simTurning, thread} {
		s = start(blocks)
		must(t, s, `{"cmd":"cycle_stop"}`)
		runTo(t, s, "idle")
		near(t, "x after a stop", s.x.pos, 11)
		if s.z.pos < -8 || s.z.pos > -4 {
			t.Error("stopped at", s.z.pos)
		}
	}

	s = start(simTurning) // nobody at the screen
	run(s, 2.5)
	if s.state != "cycle_hold" || s.cycle.why != "screen" {
		t.Error(s.state, s.cycle.why)
	}
}

func TestSimCycleCheckRefuses(t *testing.T) {
	for _, c := range []struct{ blocks, why string }{
		{`["r","x",9000] ["r","z",-5000]`, "rapid move into the workpiece"},
		{`["r","x",9000] ["c",9000,-41000,200]`, "outside the space for this operation"},
		{`["r","z",1500] ["t",-5000,0,2000]`, "too little room to catch up with the spindle before the thread"},
		{`["r","z",6000] ["t",-39500,0,2000]`, "too little room to stop after the thread"},
		{`["r","x",9000]`, "nothing to cut"},
	} {
		if ok, why := loadCycle(t, lathe(t, true), c.blocks); ok || why != c.why {
			t.Errorf("%s: %v %q", c.blocks, ok, why)
		}
	}
	if ok, why := loadCycle(t, lathe(t, false), simTurning); ok || why != "needs a motor on X" {
		t.Error(ok, why)
	}
	s := lathe(t, true)
	loadCycle(t, s, simTurning)
	if ok, _ := order(t, s, `{"cmd":"zero","axis":"x"}`); ok {
		t.Error("zeroed under a cycle")
	}
	for _, b := range []string{`["q",1]`, `["r","y",1]`, `["c",1,2]`, `"x"`, `[]`} {
		if ok, _ := order(t, s, `{"cmd":"cycle_add","i":0,"b":`+b+`}`); ok {
			t.Error("accepted", b)
		}
	}
}
