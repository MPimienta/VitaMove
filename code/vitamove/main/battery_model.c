#include "battery_model.h"
#include <string.h>

void vm_battery_model_reset(vm_battery_model_t *m)
{
    memset(m, 0, sizeof(*m));
}

static uint16_t idx_newest(const vm_battery_model_t *m)
{
    return (uint16_t)((m->head + VM_BATT_MAX_SAMPLES - 1) % VM_BATT_MAX_SAMPLES);
}

static uint16_t idx_oldest(const vm_battery_model_t *m)
{
    return (uint16_t)((m->head + VM_BATT_MAX_SAMPLES - m->count) % VM_BATT_MAX_SAMPLES);
}

static void push_sample(vm_battery_model_t *m, int64_t now_ms, int pct)
{
    m->t_ms[m->head] = now_ms;
    m->pct[m->head]  = (uint8_t)pct;
    m->head = (uint16_t)((m->head + 1) % VM_BATT_MAX_SAMPLES);
    if (m->count < VM_BATT_MAX_SAMPLES) m->count++;   // else oldest is overwritten
}

static int compute_estimate(const vm_battery_model_t *m, int64_t now_ms)
{
    if (m->count < 2) return -1;

    const int64_t t_ref = m->t_ms[idx_newest(m)];
    if (t_ref - m->t_ms[idx_oldest(m)] < VM_BATT_MIN_SPAN_MS) return -1;

    // Drop check + means. x = minutes relative to newest sample (<= 0).
    int    pmax = 0, pmin = 100;
    double sx = 0.0, sy = 0.0;
    for (uint16_t k = 0; k < m->count; k++) {
        uint16_t i = (uint16_t)((idx_oldest(m) + k) % VM_BATT_MAX_SAMPLES);
        int p = m->pct[i];
        if (p > pmax) pmax = p;
        if (p < pmin) pmin = p;
        sx += (double)(m->t_ms[i] - t_ref) / 60000.0;
        sy += p;
    }
    if (pmax - pmin < VM_BATT_MIN_DROP_PCT) return -1;

    const double n = (double)m->count;
    const double mx = sx / n, my = sy / n;
    double sxy = 0.0, sxx = 0.0;
    for (uint16_t k = 0; k < m->count; k++) {
        uint16_t i = (uint16_t)((idx_oldest(m) + k) % VM_BATT_MAX_SAMPLES);
        double dx = (double)(m->t_ms[i] - t_ref) / 60000.0 - mx;
        sxy += dx * ((double)m->pct[i] - my);
        sxx += dx * dx;
    }
    if (sxx <= 0.0) return -1;

    const double slope = sxy / sxx;          // %/min, negative when discharging
    if (slope >= 0.0) return -1;

    // Fitted level now: smoother than the integer reading, less quantization error
    const double x_now = (double)(now_ms - t_ref) / 60000.0;
    double level = my + slope * (x_now - mx);
    if (level <= 0.0) return 0;

    double minutes = level / -slope;
    if (minutes > VM_BATT_MAX_ESTIMATE_MIN) return -1;   // reject, don't invent a cap
    return (int)(minutes + 0.5);
}

int vm_battery_estimate(vm_battery_model_t *m, int pct, bool discharging,
                        int64_t now_ms)
{
    if (!discharging || pct < 0 || pct > 100 || now_ms < 0) {
        vm_battery_model_reset(m);
        return -1;
    }

    if (m->count > 0) {
        const int newest_pct = m->pct[idx_newest(m)];
        const bool time_jump = now_ms < m->last_input_ms ||
                               now_ms - m->last_input_ms > VM_BATT_MAX_GAP_MS;
        // A real rise (more than gauge jitter) means the curve changed: restart
        const bool real_rise = pct > newest_pct + VM_BATT_JITTER_PCT;
        if (time_jump || real_rise) vm_battery_model_reset(m);
    }
    m->last_input_ms = now_ms;

    if (m->count == 0 ||
        now_ms - m->t_ms[idx_newest(m)] >= VM_BATT_SAMPLE_PERIOD_MS) {
        push_sample(m, now_ms, pct);
    }
    return compute_estimate(m, now_ms);
}
