CC ?= gcc
CFLAGS = -Wall -Wextra -Werror -std=c11 -D_DEFAULT_SOURCE -g -I mocks -I ../src
LDFLAGS = -lm

SRC_DIR = ../src
MOCK_SRCS = mock_flash.c
MOCK_SPINDLE = mock_spindle.c
MOCK_SAFETY = mock_safety.c
ELS_SRCS = $(SRC_DIR)/els_engine.c $(SRC_DIR)/els_ramp.c
FSM_SRCS = $(SRC_DIR)/els_fsm.c $(SRC_DIR)/jog_ramp.c $(SRC_DIR)/follow.c $(SRC_DIR)/travel.c $(ELS_SRCS)
TESTS = test_config test_protocol test_encoder test_stepper test_els \
        test_bresenham test_ramp test_ratio test_softlimit test_fsm test_multistart \
        test_spindle test_status test_estop \
        test_motion test_pulses

.PHONY: all clean test

all: $(TESTS)

test: $(TESTS)
	@echo "=== Running firmware unit tests ==="
	@for t in $(TESTS); do echo "--- $$t ---" && ./$$t || exit 1; done
	@echo "=== All firmware tests passed ==="

test_config: test_config.c $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

FSM_SRCS = $(SRC_DIR)/els_fsm.c $(SRC_DIR)/jog_ramp.c $(SRC_DIR)/follow.c $(SRC_DIR)/travel.c $(ELS_SRCS)

test_protocol: test_protocol.c $(SRC_DIR)/protocol.c $(SRC_DIR)/els.c $(SRC_DIR)/stepper.c $(SRC_DIR)/config.c $(FSM_SRCS) $(MOCK_SRCS) $(MOCK_SPINDLE) $(MOCK_SAFETY) mock_encoder.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_encoder: test_encoder.c $(SRC_DIR)/encoder.c $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

# Finds pio_sim/hardware/pio.h and the real program before the mocks
test_pulses: test_pulses.c pio_sim/hardware/pio.h pio_sim/stepper.pio.h $(SRC_DIR)/stepper.c $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) -Ipio_sim $(CFLAGS) -o $@ $(filter %.c,$^) $(LDFLAGS)

test_stepper: test_stepper.c $(SRC_DIR)/stepper.c $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_els: test_els.c $(SRC_DIR)/els.c $(SRC_DIR)/stepper.c $(SRC_DIR)/config.c $(FSM_SRCS) $(MOCK_SRCS) $(MOCK_SPINDLE) $(MOCK_SAFETY) mock_encoder.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_bresenham: test_bresenham.c $(ELS_SRCS) $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_ramp: test_ramp.c $(SRC_DIR)/els_ramp.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_ratio: test_ratio.c $(ELS_SRCS) $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_softlimit: test_softlimit.c $(ELS_SRCS) $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_fsm: test_fsm.c $(FSM_SRCS) $(SRC_DIR)/config.c $(MOCK_SRCS) mock_encoder.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_multistart: test_multistart.c
	$(CC) $(CFLAGS) -o $@ $^

test_spindle: test_spindle.c $(SRC_DIR)/spindle.c $(SRC_DIR)/config.c $(MOCK_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_status: test_status.c $(SRC_DIR)/status.c $(SRC_DIR)/protocol.c $(SRC_DIR)/encoder.c $(SRC_DIR)/els.c $(SRC_DIR)/stepper.c $(SRC_DIR)/config.c $(FSM_SRCS) $(MOCK_SRCS) $(MOCK_SPINDLE) $(MOCK_SAFETY)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_estop: test_estop.c $(SRC_DIR)/safety.c $(SRC_DIR)/status.c $(SRC_DIR)/protocol.c $(SRC_DIR)/encoder.c $(SRC_DIR)/els.c $(SRC_DIR)/stepper.c $(SRC_DIR)/config.c $(FSM_SRCS) $(MOCK_SRCS) $(MOCK_SPINDLE)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_motion: test_motion.c $(SRC_DIR)/els.c $(SRC_DIR)/protocol.c $(SRC_DIR)/config.c $(FSM_SRCS) $(MOCK_SRCS) $(MOCK_SAFETY) mock_encoder.c
	$(CC) $(CFLAGS) -pthread -o $@ $^ $(LDFLAGS)

clean:
	rm -f $(TESTS)
