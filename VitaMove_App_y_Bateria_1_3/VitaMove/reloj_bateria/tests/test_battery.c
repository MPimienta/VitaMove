#include "../src/battery_model.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    vm_battery_model_t m = {0};
    assert(vm_battery_estimate(&m, 80, true, 0) == -1);
    for (int t = 5000; t < 900000; t += 5000)
        assert(vm_battery_estimate(&m, 80, true, t) == -1);
    assert(vm_battery_estimate(&m, 78, true, 900000) == 585);
    assert(vm_battery_estimate(&m, 78, false, 905000) == -1);
    assert(vm_battery_estimate(&m, 78, true, 910000) == -1);
    assert(vm_battery_estimate(&m, 77, true, 1200000) == -1);
    assert(vm_battery_estimate(&m, -1, true, 1205000) == -1);
    assert(!m.started);
    assert(vm_battery_estimate(&m, 101, true, 1210000) == -1);
    assert(vm_battery_estimate(&m, 50, true, 1220000) == -1);
    assert(vm_battery_estimate(&m, 51, true, 1225000) == -1);
    assert(m.first_pct == 51);
    assert(vm_battery_estimate(&m, 50, true, 1000) == -1);
    assert(m.first_ms == 1000);
    puts("PASS: descarga, calentamiento, carga, huecos, errores y reinicios");
}
