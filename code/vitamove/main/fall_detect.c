#include "fall_detect.h"

#include <math.h>
#include <string.h>
#include "app_config.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// TUNING: sensitivity presets. FALL_SENSITIVITY (app_config.h) chooses one.
// At the wrist, everyday gestures reach 2-3 g, turn the wrist and then rest,
// so LOW and MEDIUM also require a fast drop before the impact and an arm
// that does not end hanging straight down.
// ============================================================================
typedef struct {
    float   impact_g;       // starts a candidate
    float   strong_g;       // "strong impact" evidence (1 point)
    float   hard_g;         // "very hard impact" evidence (2 more points)
    float   rise_g;         // sharpness: peak - minimum of the 200 ms before
    float   descent_mps;    // fast drop before the impact (m/s)
    bool    need_descent;   // descent required (else it is worth 2 points)
    float   orient_deg;     // wrist turned (1 point)
    bool    arm_check;      // reject if the forearm ends hanging down
    int     still_ms;       // how long it must stay still after FALL_SETTLE_MS
    float   still_sd_g;     // "still": std. deviation of the magnitude below this
    int     min_points;
} preset_t;

static const preset_t PRESETS[] = {
    //  impact strong hard  rise  descent need  orient arm  still_ms sd   points
    [VM_FALL_SENS_LOW]    = { 3.5f, 4.0f, 5.5f, 2.2f, 1.3f, true,  50.0f, true,  15000, 0.08f, 2 },
    [VM_FALL_SENS_MEDIUM] = { 3.0f, 3.5f, 5.0f, 1.8f, 1.0f, true,  45.0f, true,  10000, 0.10f, 2 },
    [VM_FALL_SENS_HIGH]   = { 2.5f, 3.0f, 4.0f, 1.2f, 0.7f, false, 35.0f, false,  5000, 0.12f, 1 },
};

#ifndef FALL_SENSITIVITY
#define FALL_SENSITIVITY VM_FALL_SENS_MEDIUM
#endif
#ifndef FALL_FOREARM_AXIS
#define FALL_FOREARM_AXIS 1         // 0 = X, 1 = Y, -1 = no forearm check
#endif
#ifndef FALL_ARM_DOWN_DEG
#define FALL_ARM_DOWN_DEG 25.0f     // SFU study: 0-25 deg = "arm hanging down"
#endif

// After the impact the wrist must be at rest: average magnitude ~1 g
#define REST_MIN_G          0.80f
#define REST_MAX_G          1.20f

// Low-pass filter of the acceleration vector = where "down" is for the wrist.
// Time constant ~1 s: reflects the posture before the impact, not the impact.
#define GRAVITY_LP_TAU_MS   1000.0f

// Descent estimate: leaky integral of (1 g - |a|), never below 0
#define DESCENT_LEAK_MS     1000.0f
#define G_MPS2              9.81f

#define PRE_N               10      // magnitudes kept for sharpness (200 ms)
#define DESC_N              50      // descent values kept (1 s before the impact)

typedef enum { ST_IDLE = 0, ST_SETTLE, ST_STILL } state_t;

static vm_fall_sensitivity_t s_level = FALL_SENSITIVITY;

static struct {
    state_t  st;
    int64_t  last_ms;
    bool     have_last;

    // posture (low-pass)
    float    lp[3];
    bool     lp_init;

    // recent history (rings)
    float    pre_mag[PRE_N];
    int      pre_n, pre_i;
    float    desc[DESC_N];
    int      desc_n, desc_i;
    float    v_drop;                // current descent estimate (m/s)

    // current candidate
    float    pre[3];                // posture before the impact
    float    pre_min;               // lowest magnitude just before the impact
    float    peak_g;
    float    descent;               // highest descent in the second before
    int64_t  impact_ms;

    // STILL phase statistics (Welford on the magnitude + mean vector)
    uint32_t n;
    double   mean, m2;
    double   sum[3];

    // last verdict
    vm_fall_verdict_t verdict;
    bool     verdict_new;
} s;
static bool s_inited;

static const preset_t *P(void) { return &PRESETS[s_level]; }

void fall_detect_reset(void)
{
    memset(&s, 0, sizeof(s));
    s_inited = true;
}

void fall_detect_set_sensitivity(vm_fall_sensitivity_t level)
{
    if (level < VM_FALL_SENS_LOW || level > VM_FALL_SENS_HIGH) return;
    s_level = level;
    fall_detect_reset();
}

vm_fall_sensitivity_t fall_detect_get_sensitivity(void) { return s_level; }

const char *fall_detect_result_str(vm_fall_result_t r)
{
    switch (r) {
    case VM_FALL_OK:              return "CAÍDA";
    case VM_FALL_REJ_NO_DESCENT:  return "descartado: sin bajada rápida antes";
    case VM_FALL_REJ_SOFT:        return "descartado: impacto poco brusco";
    case VM_FALL_REJ_MOVED:       return "descartado: movimiento después";
    case VM_FALL_REJ_NOT_RESTING: return "descartado: no está en reposo";
    case VM_FALL_REJ_ARM_DOWN:    return "descartado: brazo colgando";
    case VM_FALL_REJ_EVIDENCE:    return "descartado: pocas pruebas";
    }
    return "?";
}

static float angle_deg(const float a[3], const float b[3])
{
    double na = sqrt((double)a[0] * a[0] + (double)a[1] * a[1] + (double)a[2] * a[2]);
    double nb = sqrt((double)b[0] * b[0] + (double)b[1] * b[1] + (double)b[2] * b[2]);
    if (na < 1e-6 || nb < 1e-6) return 0.0f;
    double c = ((double)a[0] * b[0] + (double)a[1] * b[1] + (double)a[2] * b[2]) / (na * nb);
    if (c > 1.0) c = 1.0;
    if (c < -1.0) c = -1.0;
    return (float)(acos(c) * 180.0 / M_PI);
}

// Angle between the forearm and the vertical (0 = pointing straight down or up)
static float arm_angle_deg(const float g[3])
{
#if FALL_FOREARM_AXIS >= 0 && FALL_FOREARM_AXIS <= 2
    double n = sqrt((double)g[0] * g[0] + (double)g[1] * g[1] + (double)g[2] * g[2]);
    if (n < 1e-6) return 90.0f;
    double c = fabs((double)g[FALL_FOREARM_AXIS]) / n;
    if (c > 1.0) c = 1.0;
    return (float)(acos(c) * 180.0 / M_PI);
#else
    (void)g;
    return -1.0f;
#endif
}

static void start_candidate(float mag, int64_t now_ms)
{
    s.st = ST_SETTLE;
    memcpy(s.pre, s.lp, sizeof(s.pre));
    s.pre_min = mag;
    for (int i = 0; i < s.pre_n; i++) {
        if (s.pre_mag[i] < s.pre_min) s.pre_min = s.pre_mag[i];
    }
    s.descent = 0;
    for (int i = 0; i < s.desc_n; i++) {
        if (s.desc[i] > s.descent) s.descent = s.desc[i];
    }
    s.peak_g = mag;
    s.impact_ms = now_ms;
}

static void finish(vm_fall_result_t r, float orient, float arm, double sd, double mean, int points)
{
    s.verdict = (vm_fall_verdict_t){
        .result = r,
        .peak_g = s.peak_g,
        .rise_g = s.peak_g - s.pre_min,
        .descent_mps = s.descent,
        .free_fall = s.descent >= P()->descent_mps,
        .orient_deg = orient,
        .arm_deg = arm,
        .still_sd_g = (float)sd,
        .still_mean_g = (float)mean,
        .points = points,
        .min_points = P()->min_points,
    };
    s.verdict_new = true;
    s.st = ST_IDLE;
}

bool fall_detect_take_verdict(vm_fall_verdict_t *out)
{
    if (!s.verdict_new) return false;
    s.verdict_new = false;
    if (out) *out = s.verdict;
    return true;
}

bool fall_detect_add_sample(float ax, float ay, float az, int64_t now_ms, vm_fall_info_t *info)
{
    if (!s_inited) fall_detect_reset();
    const preset_t *p = P();

    float mag = sqrtf(ax * ax + ay * ay + az * az);
    float dt = s.have_last ? (float)(now_ms - s.last_ms) : 0.0f;
    if (s.have_last && (dt < 0 || dt > 1000)) {
        // Time jump or long gap (task stalled): nothing can be concluded
        fall_detect_reset();
        dt = 0;
    }
    s.have_last = true;
    s.last_ms = now_ms;

    bool confirmed = false;

    switch (s.st) {
    case ST_IDLE:
        if (mag >= p->impact_g) start_candidate(mag, now_ms);
        break;

    case ST_SETTLE:
        if (mag > s.peak_g) s.peak_g = mag;
        if (now_ms - s.impact_ms >= FALL_SETTLE_MS) {
            if (p->need_descent && s.descent < p->descent_mps) {
                finish(VM_FALL_REJ_NO_DESCENT, -1, -1, 0, 0, 0);
                break;
            }
            if (s.peak_g - s.pre_min < p->rise_g) {
                finish(VM_FALL_REJ_SOFT, -1, -1, 0, 0, 0);
                break;
            }
            s.st = ST_STILL;
            s.n = 0; s.mean = s.m2 = 0;
            s.sum[0] = s.sum[1] = s.sum[2] = 0;
        }
        break;

    case ST_STILL: {
        if (mag >= p->impact_g) {               // a new impact: start over from it
            start_candidate(mag, now_ms);
            break;
        }
        s.n++;
        double d = mag - s.mean;
        s.mean += d / s.n;
        s.m2 += d * (mag - s.mean);
        s.sum[0] += ax; s.sum[1] += ay; s.sum[2] += az;

        // Early cancel: clear movement (checked once there are enough readings)
        if (s.n >= 10) {
            double sd = sqrt(s.m2 / (s.n - 1));
            if (sd > 2.0 * p->still_sd_g) {
                finish(VM_FALL_REJ_MOVED, -1, -1, sd, s.mean, 0);
                break;
            }
        }
        if (now_ms - s.impact_ms >= FALL_SETTLE_MS + p->still_ms) {
            double sd = s.n > 1 ? sqrt(s.m2 / (s.n - 1)) : 0.0;
            float post[3] = { (float)(s.sum[0] / s.n), (float)(s.sum[1] / s.n), (float)(s.sum[2] / s.n) };
            float orient = angle_deg(s.pre, post);
            float arm = arm_angle_deg(post);

            int points = 0;
            if (s.peak_g >= p->hard_g)      points += 2;
            if (s.peak_g >= p->strong_g)    points += 1;
            if (orient >= p->orient_deg)    points += 1;
            if (!p->need_descent && s.descent >= p->descent_mps) points += 2;

            vm_fall_result_t r;
            if (sd >= p->still_sd_g)                                r = VM_FALL_REJ_MOVED;
            else if (s.mean < REST_MIN_G || s.mean > REST_MAX_G)    r = VM_FALL_REJ_NOT_RESTING;
            else if (p->arm_check && arm >= 0 && arm < FALL_ARM_DOWN_DEG) r = VM_FALL_REJ_ARM_DOWN;
            else if (points < p->min_points)                        r = VM_FALL_REJ_EVIDENCE;
            else                                                    r = VM_FALL_OK;

            if (r == VM_FALL_OK) {
                confirmed = true;
                if (info) {
                    info->impact_g = s.peak_g;
                    info->free_fall = s.descent >= p->descent_mps;
                    info->orient_change_deg = orient;
                    info->impact_ms = s.impact_ms;
                }
            }
            finish(r, orient, arm, sd, s.mean, points);
        }
        break;
    }
    }

    // History, after the impact check so it compares with the past
    if (dt > 0) {
        s.v_drop *= 1.0f - dt / (DESCENT_LEAK_MS + dt);
        s.v_drop += (1.0f - mag) * G_MPS2 * dt / 1000.0f;
        if (s.v_drop < 0) s.v_drop = 0;
    }
    s.desc[s.desc_i] = s.v_drop;
    s.desc_i = (s.desc_i + 1) % DESC_N;
    if (s.desc_n < DESC_N) s.desc_n++;

    s.pre_mag[s.pre_i] = mag;
    s.pre_i = (s.pre_i + 1) % PRE_N;
    if (s.pre_n < PRE_N) s.pre_n++;

    // Posture filter last, so the impact itself does not move "before"
    if (!s.lp_init) {
        s.lp[0] = ax; s.lp[1] = ay; s.lp[2] = az;
        s.lp_init = true;
    } else if (s.st == ST_IDLE && dt > 0) {
        float k = dt / (GRAVITY_LP_TAU_MS + dt);
        s.lp[0] += k * (ax - s.lp[0]);
        s.lp[1] += k * (ay - s.lp[1]);
        s.lp[2] += k * (az - s.lp[2]);
    }
    return confirmed;
}
