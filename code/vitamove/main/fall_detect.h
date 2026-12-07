#pragma once

#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// FALL DETECTION (wrist accelerometer, threshold based)
//
// Three stages, as in wrist fall detectors from the literature ("Speedy",
// Degen et al. 2003: fast movement towards the ground -> impact -> inactivity),
// plus the forearm-angle filter of the SFU smartwatch study (after a non-fall
// the arm usually ends hanging straight down).
//
//  1. DESCENT: just before the impact the wrist was dropping fast. Estimated
//     without knowing the wrist orientation: integral of (1 g - |a|) while the
//     magnitude is below 1 g (a body falling feels "lighter"), with a leak.
//     Required at LOW and MEDIUM. Deliberate arm movements (hand onto the
//     table, patting the thigh) only reach a fraction of it.
//  2. IMPACT: magnitude >= impact_g and SHARP (it rose at least rise_g above
//     the lowest reading of the 200 ms before).
//  3. SETTLE: FALL_SETTLE_MS skipped (bounces).
//  4. STILL: for still_ms the wrist barely moves and is at rest (~1 g).
//  5. ARM NOT HANGING DOWN (LOW/MEDIUM): the forearm is not within
//     FALL_ARM_DOWN_DEG of vertical (standing or sitting with the arm hanging).
//  6. ENOUGH EVIDENCE (points >= min_points): very hard impact 3 (it is also
//     strong), strong impact 1, wrist turned >= orient_deg 1, and at HIGH
//     (where the descent is optional) a descent 2.
// Movement during STILL cancels the candidate; a new impact restarts it.
//
// Presets: FALL_SENSITIVITY (app_config.h), table at the top of fall_detect.c.
// Each finished candidate leaves a verdict (fall_detect_take_verdict).
// Pure C (no ESP-IDF): builds and is unit-tested on a PC.
// ============================================================================

typedef enum {
    VM_FALL_SENS_LOW = 1,       // fewer false alarms, may miss soft falls
    VM_FALL_SENS_MEDIUM = 2,    // default
    VM_FALL_SENS_HIGH = 3,      // catches more, more false alarms
} vm_fall_sensitivity_t;

typedef struct {
    float    impact_g;          // peak magnitude of the impact
    bool     free_fall;         // fast drop (descent) seen before the impact
    float    orient_change_deg; // wrist orientation change, before vs. after
    int64_t  impact_ms;         // when the impact happened (esp_timer ms)
} vm_fall_info_t;

typedef enum {
    VM_FALL_OK = 0,             // confirmed fall
    VM_FALL_REJ_NO_DESCENT,     // no fast drop before the impact
    VM_FALL_REJ_SOFT,           // impact not sharp enough (slow movement)
    VM_FALL_REJ_MOVED,          // movement after the impact
    VM_FALL_REJ_NOT_RESTING,    // still, but not at rest (average far from 1 g)
    VM_FALL_REJ_ARM_DOWN,       // arm hanging straight down afterwards
    VM_FALL_REJ_EVIDENCE,       // still, but not enough points
} vm_fall_result_t;

typedef struct {
    vm_fall_result_t result;
    float    peak_g;            // impact peak
    float    rise_g;            // how sharp: peak minus the minimum just before
    float    descent_mps;       // drop speed estimate before the impact (m/s)
    bool     free_fall;         // descent_mps above the preset threshold
    float    orient_deg;        // only once the STILL phase ended, else -1
    float    arm_deg;           // forearm angle from vertical at the end, else -1
    float    still_sd_g;        // movement measured in the STILL phase
    float    still_mean_g;
    int      points;
    int      min_points;
} vm_fall_verdict_t;

void fall_detect_reset(void);

// Changes the preset (out-of-range values are ignored) and resets the detector.
void fall_detect_set_sensitivity(vm_fall_sensitivity_t level);
vm_fall_sensitivity_t fall_detect_get_sensitivity(void);

// One reading in g and its time in ms. Returns true (and fills *info) when a
// fall is confirmed, i.e. FALL_SETTLE_MS + still_ms after the impact.
bool fall_detect_add_sample(float ax, float ay, float az, int64_t now_ms, vm_fall_info_t *info);

// Verdict of the last finished candidate (confirmed or rejected). Returns
// true once per candidate, then false until another one finishes.
bool fall_detect_take_verdict(vm_fall_verdict_t *out);

const char *fall_detect_result_str(vm_fall_result_t r);
