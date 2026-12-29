CC ?= gcc
CFLAGS = -Wall -Wextra -Werror -std=c11 -D_DEFAULT_SOURCE -g \
    -I ../../firmware/test/mocks \
    -I ../../firmware/src
LDFLAGS = -lm

FW_SRC = ../../firmware/src
MOCK_SRC = ../../firmware/test

.PHONY: test clean

SIM_SRCS = $(FW_SRC)/config.c $(FW_SRC)/protocol.c $(FW_SRC)/encoder.c \
    $(FW_SRC)/els.c $(FW_SRC)/els_fsm.c $(FW_SRC)/els_engine.c $(FW_SRC)/els_ramp.c $(FW_SRC)/jog_ramp.c $(FW_SRC)/follow.c $(FW_SRC)/travel.c $(FW_SRC)/mover.c $(FW_SRC)/cycle.c \
    $(FW_SRC)/stepper.c \
    $(MOCK_SRC)/mock_flash.c $(MOCK_SRC)/mock_spindle.c $(MOCK_SRC)/mock_safety.c

firmware_sim: firmware_sim.c $(SIM_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test: firmware_sim
	python3 test_e2e.py

clean:
	rm -f firmware_sim
