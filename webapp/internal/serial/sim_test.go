package serial

import (
	"encoding/json"
	"math"
	"testing"
)

func order(t *testing.T, s *simMachine, cmd string) (ok bool, why string) {
	t.Helper()
	var a struct {
		Ok  bool   `json:"ok"`
		Err string `json:"err"`
	}
	if err := json.Unmarshal(s.command(json.RawMessage(cmd)), &a); err != nil {
		t.Fatal(cmd, err)
	}
	return a.Ok, a.Err
}

func must(t *testing.T, s *simMachine, cmd string) {
	t.Helper()
	if ok, why := order(t, s, cmd); !ok {
		t.Fatalf("%s refused: %s", cmd, why)
	}
}

func run(s *simMachine, seconds float64) {
	for i := 0; i < int(seconds/0.02); i++ {
		s.step(0.02)
	}
}

func TestSimThreadsTowardTheChuckAtThePitch(t *testing.T) {
	s := newSimMachine()
	must(t, s, `{"cmd":"set_pitch","pitch":1.5,"dir":"rh"}`)
	must(t, s, `{"cmd":"engage"}`)
	if s.state != "threading_armed" {
		t.Fatal(s.state)
	}
	run(s, 4)
	from := s.z.pos
	run(s, 2)
	if want := -1.5 * simRPM / 60 * 2; math.Abs(s.z.pos-from-want) > 0.3 {
		t.Errorf("moved %.2f mm, want %.2f", s.z.pos-from, want)
	}
	if ok, why := order(t, s, `{"cmd":"set_pitch","pitch":2}`); ok || why != "stop the present motion first" {
		t.Error("pitch changed while cutting:", why)
	}
	must(t, s, `{"cmd":"feed_hold"}`)
	run(s, 1)
	held := s.z.pos
	run(s, 1)
	if s.z.pos != held || s.machineState() != "feed_hold" {
		t.Error("still moving on hold")
	}
}

func TestSimFeedsAndReportsIdleLikeTheController(t *testing.T) {
	s := newSimMachine()
	must(t, s, `{"cmd":"feed","um_rev":200,"axes":3,"dir":-1}`)
	x, z := s.x.pos, s.z.pos
	run(s, 2)
	if s.x.pos >= x || s.z.pos >= z {
		t.Error("feed did not go toward the centre and the chuck")
	}
	if s.machineState() != "idle" || s.state != "feed_engaged" {
		t.Error(s.machineState(), s.state)
	}
	must(t, s, `{"cmd":"disengage"}`)
	run(s, 1)
	if s.z.vel != 0 {
		t.Error("not stopped")
	}
}

func TestSimJogStopsByItselfAndInsideTheLimit(t *testing.T) {
	s := newSimMachine()
	must(t, s, `{"cmd":"jog","axis":"z","dir":-1,"ms":250}`)
	run(s, 3)
	if s.state != "idle" || s.z.pos >= 6 {
		t.Fatal(s.state, s.z.pos)
	}
	must(t, s, `{"cmd":"set_home","axis":"z","pos":-1}`)
	for i := 0; i < 40; i++ {
		order(t, s, `{"cmd":"jog","axis":"z","dir":1,"ms":250}`)
		run(s, 0.1)
	}
	if at := s.z.pos + s.z.offset; at > 0 || at < -0.2 {
		t.Errorf("stopped at %.3f, want just inside 0", at)
	}
	if ok, why := order(t, s, `{"cmd":"jog","axis":"z","dir":1}`); ok || why != "at travel limit" {
		t.Error(ok, why)
	}
}

func TestSimAlarmsWhenAFeedReachesTheLimit(t *testing.T) {
	s := newSimMachine()
	must(t, s, `{"cmd":"set_home","axis":"z","pos":-499}`)
	must(t, s, `{"cmd":"feed","um_rev":500}`)
	run(s, 3)
	if s.machineState() != "alarm" || s.fault != "soft_limit" {
		t.Fatal(s.machineState(), s.fault)
	}
	if ok, why := order(t, s, `{"cmd":"feed","um_rev":500}`); ok || why != "reset the alarm first" {
		t.Error(ok, why)
	}
	must(t, s, `{"cmd":"reset_fault"}`)
}

func TestSimPresetKeepsTheMachinePosition(t *testing.T) {
	s := newSimMachine()
	must(t, s, `{"cmd":"set_home","axis":"x","pos":0}`)
	must(t, s, `{"cmd":"preset","axis":"x","value":10}`)
	if s.x.pos != 10 || s.x.pos+s.x.offset != 0 {
		t.Error(s.x)
	}
	must(t, s, `{"cmd":"config_set","key":"z_steps_per_rev","value":"2000"}`)
	if got := s.stepsPerMm("z"); math.Abs(got-333.333) > 0.001 {
		t.Error(got)
	}
	if ok, _ := order(t, s, `{"cmd":"config_get","key":"nonsense"}`); ok {
		t.Error("unknown key accepted")
	}
}
