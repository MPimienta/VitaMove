"""Compile actual task with fake ESP-IDF read-only I2C and state sink."""
import pathlib, tempfile, subprocess
root=pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as td:
 p=pathlib.Path(td); (p/'freertos').mkdir()
 for n in ['power_management.c','power_management.h','battery_model.c','battery_model.h']:
  (p/n).write_bytes((root/'src'/n).read_bytes())
 (p/'pmu.h').write_text('''#include <stdint.h>
#include <stddef.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_STATE -1
extern void *pmu_dev_handle;
int i2c_master_transmit_receive(void *,const uint8_t *,size_t,uint8_t *,size_t,int);
''')
 (p/'app_state.h').write_text('''#include <stdint.h>
#include <stdbool.h>
void vm_state_set_energy(bool,uint8_t,bool,bool,const char *,int,int64_t);
''')
 (p/'esp_timer.h').write_text('#include <stdint.h>\nint64_t esp_timer_get_time(void);\n')
 (p/'freertos/FreeRTOS.h').write_text('#define pdMS_TO_TICKS(x) (x)\n')
 (p/'freertos/task.h').write_text('void vTaskDelay(int);\n')
 (p/'test.c').write_text('''#include "pmu.h"
#include "app_state.h"
#include "power_management.h"
#include <assert.h>
#include <setjmp.h>
#include <string.h>
#include <stdio.h>
void *pmu_dev_handle=(void*)1;
static jmp_buf done;
static int fail;
static uint8_t status, charge, pct;
static bool got_valid,got_charge,got_usb;
static int got_pct,got_rem;
static char got_state[20];
int64_t esp_timer_get_time(void){return 5000000;}
void vTaskDelay(int x){(void)x;longjmp(done,1);}
int i2c_master_transmit_receive(void *h,const uint8_t *r,size_t a,uint8_t *v,size_t b,int t){
 (void)h;(void)a;(void)b;(void)t;
 if(fail)return -1;
 assert(*r==0 || *r==1 || *r==0xB9);
 *v=*r==0?status:*r==1?charge:pct;return 0;
}
void vm_state_set_energy(bool valid,uint8_t pc,bool ch,bool usb,const char *s,int rem,int64_t ms){
 (void)ms;got_valid=valid;got_pct=pc;got_charge=ch;got_usb=usb;got_rem=rem;strcpy(got_state,s);
}
static void run(void){if(setjmp(done)==0)task_power_management(0);}
int main(void){
 status=0;charge=0x20;pct=67;run();assert(got_valid&&got_pct==67&&!got_charge&&!got_usb&&!strcmp(got_state,"discharging")&&got_rem==-1);
 status=0x20;charge=0x60;run();assert(got_valid&&got_charge&&got_usb&&!strcmp(got_state,"charging"));
 charge=0x20;run();assert(!got_charge&&!strcmp(got_state,"external_power"));
 pct=100;run();assert(!strcmp(got_state,"full"));
 pct=0x80;run();assert(!got_valid&&!strcmp(got_state,"unknown"));
 pct=101;run();assert(!got_valid);
 pct=0;status=0;run();assert(got_valid&&got_pct==0);
 charge=0;run();assert(!got_valid);
 fail=1;run();assert(!got_valid&&got_rem==-1);
 fail=0;pmu_dev_handle=0;run();assert(!got_valid);
 puts("PASS: task AXP202, estados, USB, porcentaje invalido, ausencia y fallo I2C");
}
''')
 subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-I'+td,str(p/'power_management.c'),str(p/'battery_model.c'),str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
