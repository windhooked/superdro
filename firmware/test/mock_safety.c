// Safety stubs for tests that link els_fsm.c but not safety.c.
#include <stdbool.h>

bool safety_estop_active(void) { return false; }
bool safety_alarm_clear(void)  { return true; }
