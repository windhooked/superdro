#include "protocol.h"
#include "config.h"
#include "encoder.h"
#include "els.h"
#include "els_fsm.h"   // CMD_* opcodes, els_fsm_event
#include "stepper.h"   // stepper_axis_t
#include "travel.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"

#define RX_BUF_SIZE 256
#define TX_BUF_SIZE 1024   // enlarged for config_list with ELS keys

static char rx_buf[RX_BUF_SIZE];
static size_t rx_pos;

void protocol_init(void) {
    rx_pos = 0;
}

// ---- Minimal JSON helpers — no external dependency ----

static void json_send(const char *json) {
    printf("%s\n", json);
}

void protocol_send_ack(const char *cmd, bool ok, const char *err) {
    char buf[TX_BUF_SIZE];
    if (ok) {
        snprintf(buf, sizeof(buf), "{\"ack\":\"%s\",\"ok\":true}", cmd);
    } else {
        snprintf(buf, sizeof(buf), "{\"ack\":\"%s\",\"ok\":false,\"err\":\"%s\"}", cmd, err ? err : "unknown");
    }
    json_send(buf);
}

static bool json_get_string(const char *json, const char *key, char *out, size_t out_len) {
    char search[64];
    snprintf(search, sizeof(search), "\"%s\":\"", key);
    const char *start = strstr(json, search);
    if (!start) return false;
    start += strlen(search);
    const char *end = strchr(start, '"');
    if (!end) return false;
    size_t len = (size_t)(end - start);
    if (len >= out_len) len = out_len - 1;
    memcpy(out, start, len);
    out[len] = '\0';
    return true;
}

static bool json_get_float(const char *json, const char *key, float *out) {
    char search[64];
    snprintf(search, sizeof(search), "\"%s\":", key);
    const char *start = strstr(json, search);
    if (!start) return false;
    start += strlen(search);
    while (*start == ' ' || *start == '"') start++;
    *out = strtof(start, NULL);
    return true;
}

static bool json_get_int(const char *json, const char *key, int32_t *out) {
    float f;
    if (!json_get_float(json, key, &f)) return false;
    *out = (int32_t)f;
    return true;
}

// Axis as a number (0=Z, 1=X, 2=C) or a letter. False if missing or unknown.
static bool json_get_axis(const char *json, stepper_axis_t *out) {
    char name[4];
    int32_t n;
    if (json_get_string(json, "axis", name, sizeof(name))) {
        if      (strcmp(name, "z") == 0) *out = AXIS_Z;
        else if (strcmp(name, "x") == 0) *out = AXIS_X;
        else if (strcmp(name, "c") == 0) *out = AXIS_C;
        else return false;
        return true;
    }
    if (!json_get_int(json, "axis", &n) || n < 0 || n >= AXIS_COUNT) return false;
    *out = (stepper_axis_t)n;
    return true;
}

// Threads and feeds only start at rest. Tells the UI why if not.
static bool at_rest(const char *cmd) {
    els_state_t st = els_get_state();
    if (st == ELS_STATE_IDLE) return true;
    protocol_send_ack(cmd, false, st == ELS_STATE_FAULT ? "reset the alarm first"
                                                        : "stop the present motion first");
    return false;
}

// Whether a thread can be set up now. Tells the UI why if not. *left_hand is set from
// "dir" ("rh" or "lh") if there is one.
static bool ready_for_thread(const char *cmd, const char *json, bool *left_hand) {
    char hand[8];
    if (json_get_string(json, "dir", hand, sizeof(hand))) {
        *left_hand = strcmp(hand, "lh") == 0;
        if (!*left_hand && strcmp(hand, "rh") != 0) {
            protocol_send_ack(cmd, false, "dir must be rh or lh");
            return false;
        }
    }
    return at_rest(cmd);
}

// ---- ELS state/fault → string ----

static const char *els_state_str(els_state_t st) {
    switch (st) {
        case ELS_STATE_IDLE:               return "idle";
        case ELS_STATE_THREADING_ARMED:    return "threading_armed";
        case ELS_STATE_THREADING_ENGAGED:  return "threading_engaged";
        case ELS_STATE_THREADING_HOLD:     return "threading_hold";
        case ELS_STATE_FEED_ENGAGED:       return "feed_engaged";
        case ELS_STATE_JOG:                return "jog";
        case ELS_STATE_TAPER_ENGAGED:      return "taper_engaged";
        case ELS_STATE_INDEXING:           return "indexing";
        case ELS_STATE_FAULT:              return "fault";
        case ELS_STATE_FEED_HOLD:          return "feed_hold";
        default:                           return "unknown";
    }
}

static const char *els_fault_str(els_fault_code_t f) {
    switch (f) {
        case ELS_FAULT_NONE:            return "none";
        case ELS_FAULT_BACKLOG:         return "backlog";
        case ELS_FAULT_SOFT_LIMIT:      return "soft_limit";
        case ELS_FAULT_RATE_EXCEEDED:   return "rate_exceeded";
        case ELS_FAULT_REVERSAL:        return "reversal";
        case ELS_FAULT_INDEX_LOST:      return "index_lost";
        case ELS_FAULT_ESTOP:           return "estop";
        case ELS_FAULT_BAD_RATIO:       return "bad_ratio";
        case ELS_FAULT_MULTISTART_PPR:  return "multistart_ppr";
        case ELS_FAULT_SCALE_MISMATCH:  return "scale_mismatch";
        default:                        return "unknown";
    }
}

// Answer a command that should have armed a thread
static void send_armed_ack(const char *cmd, bool ok) {
    els_fault_code_t f = els_fsm_get_fault();
    protocol_send_ack(cmd, ok, f == ELS_FAULT_NONE ? "cannot engage" : els_fault_str(f));
}

// ---- Status serialisation ----

static const char *mm_or_null(char *out, size_t len, bool valid, float mm) {
    if (valid) snprintf(out, len, "%.3f", mm);
    else       snprintf(out, len, "null");
    return out;
}

void protocol_send_status(const status_snapshot_t *s) {
    char buf[TX_BUF_SIZE];
    char x_mach[16], z_mach[16];
    const char *state_str;
    switch (s->state) {
        case STATE_IDLE:      state_str = "idle"; break;
        case STATE_JOGGING:   state_str = "jogging"; break;
        case STATE_THREADING: state_str = "threading"; break;
        case STATE_CYCLE:     state_str = "cycle"; break;
        case STATE_FEED_HOLD: state_str = "feed_hold"; break;
        case STATE_ALARM:     state_str = "alarm"; break;
        default:              state_str = "unknown"; break;
    }

    snprintf(buf, sizeof(buf),
        "{\"pos\":{\"x\":%.3f,\"z\":%.3f},\"rpm\":%.0f,\"state\":\"%s\","
        "\"fh\":%s,\"pitch\":%.3f,\"dir\":\"%s\","
        "\"els_state\":\"%s\",\"els_fault\":\"%s\","
        "\"z_backlog\":%ld,\"x_backlog\":%ld,"
        "\"z_pos_steps\":%ld,\"x_pos_steps\":%ld,"
        "\"spindle_count\":%ld,\"c_pos\":%ld,"
        "\"x_mach\":%s,\"z_mach\":%s,"
        "\"index_latched\":%s,\"estop\":%s}",
        s->x_pos_mm, s->z_pos_mm, s->rpm, state_str,
        s->feed_hold ? "true" : "false",
        s->pitch_mm, s->left_hand ? "lh" : "rh",
        els_state_str(s->els_state),
        els_fault_str(s->els_fault),
        (long)s->z_backlog, (long)s->x_backlog,
        (long)s->z_pos_steps, (long)s->x_pos_steps,
        (long)s->spindle_count, (long)s->c_pos_steps,
        mm_or_null(x_mach, sizeof(x_mach), s->x_homed, s->x_mach_mm),
        mm_or_null(z_mach, sizeof(z_mach), s->z_homed, s->z_mach_mm),
        s->index_latched ? "true" : "false",
        s->estop ? "true" : "false");
    json_send(buf);
}

// ---- Command dispatch ----

static void handle_command(const char *json) {
    char cmd[32];
    if (!json_get_string(json, "cmd", cmd, sizeof(cmd))) {
        return;
    }

    // ---- DRO commands (Phase 1) ----

    if (strcmp(cmd, "zero") == 0) {
        char axis[4];
        if (json_get_string(json, "axis", axis, sizeof(axis))) {
            if (strcmp(axis, "x") == 0) {
                x_axis_zero();
                protocol_send_ack("zero", true, NULL);
            } else if (strcmp(axis, "z") == 0) {
                z_axis_zero();
                protocol_send_ack("zero", true, NULL);
            } else {
                protocol_send_ack("zero", false, "unknown axis");
            }
        }

    } else if (strcmp(cmd, "preset") == 0) {
        char axis[4];
        float value;
        if (json_get_string(json, "axis", axis, sizeof(axis)) &&
            json_get_float(json, "value", &value)) {
            if (strcmp(axis, "x") == 0) {
                x_axis_preset(value);
                protocol_send_ack("preset", true, NULL);
            } else if (strcmp(axis, "z") == 0) {
                z_axis_preset(value);
                protocol_send_ack("preset", true, NULL);
            } else {
                protocol_send_ack("preset", false, "unsupported axis");
            }
        }

    // ---- Config commands ----

    } else if (strcmp(cmd, "config_get") == 0) {
        char key[64], value[32];
        if (json_get_string(json, "key", key, sizeof(key))) {
            if (config_get(key, value, sizeof(value))) {
                char buf[TX_BUF_SIZE];
                snprintf(buf, sizeof(buf),
                    "{\"ack\":\"config_get\",\"ok\":true,\"key\":\"%s\",\"value\":%s}",
                    key, value);
                json_send(buf);
            } else {
                protocol_send_ack("config_get", false, "unknown key");
            }
        }

    } else if (strcmp(cmd, "config_set") == 0) {
        char key[64], value[32];
        if (json_get_string(json, "key", key, sizeof(key))) {
            if (!json_get_string(json, "value", value, sizeof(value))) {
                float fval;
                if (json_get_float(json, "value", &fval)) {
                    snprintf(value, sizeof(value), "%g", fval);
                } else {
                    protocol_send_ack("config_set", false, "missing value");
                    return;
                }
            }
            if (config_set(key, value)) {
                protocol_send_ack("config_set", true, NULL);
            } else {
                protocol_send_ack("config_set", false, "unknown key");
            }
        }

    } else if (strcmp(cmd, "config_save") == 0) {
        // Neither core may run from flash while it is erased and written
        if (els_fsm_park_core0()) {
            config_save();
            els_fsm_release_core0();
            protocol_send_ack("config_save", true, NULL);
        } else {
            protocol_send_ack("config_save", false, "stop motion first");
        }

    } else if (strcmp(cmd, "config_list") == 0) {
        char buf[TX_BUF_SIZE];
        int pos = snprintf(buf, sizeof(buf),
            "{\"ack\":\"config_list\",\"ok\":true,\"params\":{");
        char val[32];
        bool first = true;
        static const char *keys[] = {
            // DRO / spindle
            "spindle_ppr", "spindle_max_rpm",
            "z_scale_resolution_mm", "z_leadscrew_pitch_mm",
            "z_steps_per_rev", "z_belt_ratio", "z_steps_per_mm",
            "x_scale_resolution_mm", "x_is_diameter",
            // ELS — step rates
            "z_max_step_rate", "x_max_step_rate", "c_max_step_rate",
            // Travel limits
            "z_travel_min_mm", "z_travel_max_mm",
            "x_travel_min_mm", "x_travel_max_mm",
            // ELS — backlog
            "z_backlog_threshold", "x_backlog_threshold",
            // Speed and acceleration (Z and X), indexing ramp
            "z_max_speed_mm_s", "z_accel_mm_s2",
            "c_ramp_min_delay", "c_ramp_delta",
            // ELS — C-axis
            "c_steps_per_rev", "c_pulse_width_us",
            "thread_table_count",
            NULL
        };
        for (int i = 0; keys[i]; i++) {
            if (config_get(keys[i], val, sizeof(val))) {
                pos += snprintf(buf + pos, sizeof(buf) - pos,
                    "%s\"%s\":%s", first ? "" : ",", keys[i], val);
                first = false;
            }
        }
        pos += snprintf(buf + pos, sizeof(buf) - pos, "}}");
        json_send(buf);

    // ---- ELS legacy commands (Phase 1 compat) ----

    // set_pitch: {"cmd":"set_pitch","pitch":1.5,"dir":"rh"}  for the next engage.
    // Either one can be left out to keep it as it is.
    } else if (strcmp(cmd, "set_pitch") == 0) {
        float pitch = els_get_pitch();
        bool  left  = els_get_left_hand();
        bool  given = json_get_float(json, "pitch", &pitch);
        if (!given && strstr(json, "\"dir\"") == NULL) {
            protocol_send_ack("set_pitch", false, "missing pitch");
        } else if (ready_for_thread("set_pitch", json, &left)) {
            if (!given || els_set_pitch(pitch)) {
                els_set_left_hand(left);
                protocol_send_ack("set_pitch", true, NULL);
            } else {
                protocol_send_ack("set_pitch", false, "invalid pitch or would exceed max step rate");
            }
        }

    // engage: {"cmd":"engage"}  arms with the pitch, hand and starts last set
    } else if (strcmp(cmd, "engage") == 0 || strcmp(cmd, "els_engage") == 0) {
        bool left = els_get_left_hand();
        if (els_get_pitch() <= 0.0f) {
            protocol_send_ack(cmd, false, "set a pitch first");
        } else if (ready_for_thread(cmd, json, &left)) {
            els_set_left_hand(left);
            send_armed_ack(cmd, els_engage());
        }

    } else if (strcmp(cmd, "els_disengage") == 0) {
        els_disengage();
        protocol_send_ack("els_disengage", true, NULL);

    } else if (strcmp(cmd, "els_feed_hold") == 0) {
        els_feed_hold();
        protocol_send_ack("els_feed_hold", true, NULL);

    } else if (strcmp(cmd, "els_resume") == 0) {
        els_resume();
        protocol_send_ack("els_resume", true, NULL);

    // ---- ELS Phase 2 commands ----

    // arm: {"cmd":"arm","pitch":1.0,"dir":"rh","starts":1,"start_index":0}
    } else if (strcmp(cmd, "arm") == 0) {
        float pitch = 0.0f;
        int32_t starts = 1, start_idx = 0;
        bool left = false;
        json_get_int(json, "starts", &starts);
        json_get_int(json, "start_index", &start_idx);
        if (!json_get_float(json, "pitch", &pitch)) {
            protocol_send_ack("arm", false, "missing pitch");
        } else if (ready_for_thread("arm", json, &left)) {
            if (!els_set_pitch(pitch)) {
                protocol_send_ack("arm", false, "invalid pitch or would exceed max step rate");
                return;
            }
            els_set_left_hand(left);
            send_armed_ack("arm", els_arm_pitch(pitch, (uint8_t)starts, (uint8_t)start_idx));
        }

    // disarm: {"cmd":"disarm"}
    } else if (strcmp(cmd, "disarm") == 0) {
        els_fsm_event(CMD_DISARM, 0);
        protocol_send_ack("disarm", true, NULL);

    // disengage: {"cmd":"disengage"}
    } else if (strcmp(cmd, "disengage") == 0) {
        els_disengage();
        protocol_send_ack("disengage", true, NULL);

    // feed_hold: {"cmd":"feed_hold"}
    } else if (strcmp(cmd, "feed_hold") == 0) {
        els_feed_hold();
        protocol_send_ack("feed_hold", true, NULL);

    // resume: {"cmd":"resume"}
    } else if (strcmp(cmd, "resume") == 0) {
        els_resume();
        protocol_send_ack("resume", true, NULL);

    // feed: {"cmd":"feed","um_rev":100,"axes":1,"dir":-1}  axes bitmask: 1=Z, 2=X, 3=both
    // dir: -1 (default) toward the chuck and the centre, 1 away from them
    } else if (strcmp(cmd, "feed") == 0) {
        int32_t um_rev = 0, axes = 1, dir = -1;
        json_get_int(json, "axes", &axes);
        json_get_int(json, "dir", &dir);
        if (!json_get_int(json, "um_rev", &um_rev) || um_rev <= 0 || um_rev > 0xFFFF) {
            protocol_send_ack("feed", false, "missing or invalid um_rev");
        } else if (axes < 1 || axes > 3) {
            protocol_send_ack("feed", false, "axes must be 1, 2 or 3");
        } else if (dir != 1 && dir != -1) {
            protocol_send_ack("feed", false, "dir must be 1 or -1");
        } else if (at_rest("feed")) {
            bool ok = els_start_feed((uint32_t)um_rev, (uint8_t)axes, (int8_t)dir);
            protocol_send_ack("feed", ok, "feed failed");
        }

    // jog: {"cmd":"jog","axis":0,"dir":1,"ms":250}  axis: 0=Z, 1=X, 2=C
    // Stops by itself after "ms" (default 250); repeat the command to keep moving.
    } else if (strcmp(cmd, "jog") == 0) {
        stepper_axis_t axis;
        int32_t dir = 0, ms = ELS_JOG_DEFAULT_MS;
        if (!json_get_axis(json, &axis)) {
            protocol_send_ack("jog", false, "missing or unknown axis");
            return;
        }
        if (!json_get_int(json, "dir", &dir) || dir == 0) {
            protocol_send_ack("jog", false, "missing dir");
            return;
        }
        json_get_int(json, "ms", &ms);
        if (els_jog_start(axis, dir > 0 ? 1 : -1, ms > 0 ? (uint32_t)ms : 0u)) {
            protocol_send_ack("jog", true, NULL);
        } else if (travel_at_limit(axis, dir > 0)) {
            protocol_send_ack("jog", false, "at travel limit");
        } else {
            protocol_send_ack("jog", false, "jog failed");
        }

    // set_home: {"cmd":"set_home","axis":"z","pos":0}
    // Makes the current position "pos" in machine coordinates (default 0), which
    // is what the travel limits are measured in. Needed after every power-up.
    } else if (strcmp(cmd, "set_home") == 0) {
        stepper_axis_t axis;
        float pos = 0.0f;
        els_state_t st = els_get_state();
        json_get_float(json, "pos", &pos);
        if (!json_get_axis(json, &axis)) {
            protocol_send_ack("set_home", false, "missing or unknown axis");
        } else if (st != ELS_STATE_IDLE && st != ELS_STATE_FAULT) {
            protocol_send_ack("set_home", false, "stop motion first");
        } else if (!travel_set_home(axis, pos)) {
            protocol_send_ack("set_home", false, "axis has no scale");
        } else {
            protocol_send_ack("set_home", true, NULL);
        }

    // jog_stop: {"cmd":"jog_stop"} or {"cmd":"jog_stop","axis":0}
    } else if (strcmp(cmd, "jog_stop") == 0) {
        int32_t axis = 0;
        json_get_int(json, "axis", &axis);
        els_jog_stop((stepper_axis_t)axis);
        protocol_send_ack("jog_stop", true, NULL);

    // index: {"cmd":"index","angle_tenths":1800}  (0.1° units; 1800 = 180°)
    } else if (strcmp(cmd, "index") == 0) {
        int32_t angle = 0;
        if (!json_get_int(json, "angle_tenths", &angle)) {
            protocol_send_ack("index", false, "missing angle_tenths");
            return;
        }
        if (els_index_to((uint16_t)angle)) {
            protocol_send_ack("index", true, NULL);
        } else {
            protocol_send_ack("index", false, "index failed");
        }

    // set_starts: {"cmd":"set_starts","starts":2,"start_index":1}
    } else if (strcmp(cmd, "set_starts") == 0) {
        int32_t starts = 1, start_idx = 0;
        json_get_int(json, "starts", &starts);
        json_get_int(json, "start_index", &start_idx);
        els_set_starts((uint8_t)starts, (uint8_t)start_idx);
        protocol_send_ack("set_starts", true, NULL);

    // reset_fault: {"cmd":"reset_fault"}
    } else if (strcmp(cmd, "reset_fault") == 0) {
        if (els_reset_fault()) {
            protocol_send_ack("reset_fault", true, NULL);
        } else {
            protocol_send_ack("reset_fault", false, "E-stop still pressed, or its wire is loose");
        }

    } else {
        protocol_send_ack(cmd, false, "unknown command");
    }
}

void protocol_process_rx(void) {
    int c;
    while ((c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
        if (c == '\n' || c == '\r') {
            if (rx_pos > 0) {
                rx_buf[rx_pos] = '\0';
                handle_command(rx_buf);
                rx_pos = 0;
            }
        } else if (rx_pos < RX_BUF_SIZE - 1) {
            rx_buf[rx_pos++] = (char)c;
        }
    }
}
