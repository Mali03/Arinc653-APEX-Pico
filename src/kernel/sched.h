#ifndef APEX_SCHED_H
#define APEX_SCHED_H

/* Zaman tetiklemeli partition zamanlayicisi (FR-4.2).
 * Pencere sinirlarini donanim zamanlayici alarmi belirler; alarm kesmesi en
 * yuksek oncelikli zamanlayici gorevini uyandirir, gorev partition gecisini yapar. */

#include <stdbool.h>
#include <stdint.h>
#include "kernel/partition.h"

#define SCHED_JITTER_LIMIT_US 100 /* FR-4.2.9 */

/* Partition gorevlerini olusturur (zamanlayici calismaz). config_load() sonrasi. */
void sched_init(void);

/* Zamanlayici gorevini olusturur; vTaskStartScheduler()'dan once cagrilir. */
void sched_start(void);

/* Partition: isini bitirdi, bir sonraki penceresine kadar bekler (A2.1). */
void sched_periodic_wait(void);

/* Su an penceresi acik olan partition (0 = yok / cekirdek). */
uint8_t sched_current_partition(void);

/* Calisan gorevin partition kimligi (0 = cekirdek gorevi). */
uint8_t sched_task_partition(void);

partition_state_t sched_partition_state(uint8_t id);

/* Tamamlanan major frame sayisi. */
uint32_t sched_major_frames(void);

/* FR-4.2.7 - 4.2.9: pencere zamanlama raporu (konsol gorevinden). */
void sched_print_timing_report(void);

#endif
