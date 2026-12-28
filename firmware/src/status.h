#ifndef STATUS_H
#define STATUS_H

#include "els_fsm.h"
#include "protocol.h"

// Build the snapshot sent to the UI from the latest ELS status and the X/Z
// scale readings. Axis positions come from the scales, so they follow the
// carriage however it is moved; step counts are reported separately.
// Core 1.
void status_build(status_snapshot_t *out, const els_status_t *els);

#endif // STATUS_H
