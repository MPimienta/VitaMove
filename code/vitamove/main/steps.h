#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

// ============================================================================
// DAILY STEPS
//
// The BMA423 counts steps by itself (bma423.c). This module turns its
// counter into "steps today":
//  - adds what the sensor counted since the last reading, so it does not
//    matter when the sensor's counter restarts (firmware reload, power loss);
//  - starts from 0 at local midnight and keeps one record per finished day
//    for ThingsBoard;
//  - saves the total in NVS (every few minutes and at day changes), so a
//    restart keeps today's steps;
//  - optional daily goal from the caregiver (shared attribute "step_goal"):
//    a pop-up when it is reached, once per day.
// Steps taken before the watch knows the date are added to the day it
// learns afterwards.
// Builds on a PC (no ESP-IDF) for unit tests.
// ============================================================================

#define VM_STEPS_GOAL_MAX       100000

typedef struct {
    bool     available;     // the sensor's counter works
    uint32_t today;
    uint32_t goal;          // 0 = no goal
    bool     goal_reached;  // today >= goal (goal > 0)
} vm_steps_info_t;

typedef struct {
    uint32_t seq;
    uint32_t day;           // YYYYMMDD
    uint32_t steps;
    uint32_t goal;
    int64_t  t_ms;          // when the day was closed (esp_timer ms)
} vm_steps_day_t;

void steps_init(void);      // loads NVS

// Called about once per second with the sensor counter (ok=false if it can't
// be read) and the local time (NULL if the clock is not set yet).
void steps_update(bool ok, uint32_t sensor_count, const struct tm *local, int64_t now_ms);

void steps_get(vm_steps_info_t *out);

// Caregiver goal (0 removes it). Values above VM_STEPS_GOAL_MAX are ignored.
// Returns false if the value was rejected.
bool steps_set_goal(int64_t goal);

// Goal pop-up: true once per day when the goal is reached; ack hides it.
bool steps_goal_popup_pending(void);
void steps_goal_popup_ack(void);

// Finished days waiting to be sent (oldest first)
size_t steps_peek_days(vm_steps_day_t *out, size_t max);
void   steps_commit_days(uint32_t last_seq);

// Saves now if anything changed (e.g. before a planned restart)
void steps_flush(int64_t now_ms);
