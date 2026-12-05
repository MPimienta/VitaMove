#include "battery_model.h"
#include <string.h>

int vm_battery_estimate(vm_battery_model_t *m, int pct, bool discharging,
                        int64_t now_ms)
{
    if (!discharging || pct < 0 || pct > 100 || now_ms < 0) {
        memset(m, 0, sizeof(*m));
        return -1;
    }
    if (!m->started || now_ms < m->last_ms ||
        now_ms - m->last_ms > 120000 || pct > m->last_pct ||
        now_ms - m->first_ms > 3600000) {
        *m = (vm_battery_model_t){true, pct, pct, now_ms, now_ms};
        return -1;
    }
    m->last_ms = now_ms;
    m->last_pct = pct;
    int drop = m->first_pct - pct;
    int64_t elapsed = now_ms - m->first_ms;
    if (elapsed < 900000 || drop < 2) return -1;
    int64_t minutes = (int64_t)pct * elapsed / (60000LL * drop);
    /* Reject implausibly long estimates instead of inventing a cap. */
    return minutes <= 10080 ? (int)minutes : -1;
}
