#ifndef APEX_SCHED_H
#define APEX_SCHED_H

/* Zaman tetiklemeli partition zamanlayicisi (FR-4.2).
 * Pencere sinirlarini donanim zamanlayici alarmi belirler; alarm kesmesi en
 * yuksek oncelikli zamanlayici gorevini uyandirir, gorev partition gecisini yapar. */

#include <stdbool.h>
#include <stdint.h>
#include "kernel/partition.h"
#include "FreeRTOS.h"
#include "task.h"

#define SCHED_JITTER_LIMIT_US 100 /* FR-4.2.9 */

/* Partition gorevlerini olusturur (zamanlayici calismaz). config_load() sonrasi. */
void sched_init(void);

/* Zamanlayici gorevini olusturur; vTaskStartScheduler()'dan once cagrilir. */
void sched_start(void);

/* APEX_SVC_PERIODIC_WAIT isleyicisi: partition isini bitirdi, sonraki
 * periyoduna kadar askiya alinir (A2.1). Yalniz SVC baglamindan. */
void sched_svc_periodic_wait(uint8_t id);

/* APEX_SVC_INIT_DONE: yeniden baslatma init'i bitti (sure asimi takibi baslar). */
void sched_svc_init_done(uint8_t id);

/* Hata isleyicisinden: partition'i STOPPED yapar ve askiya aldirir. */
void sched_partition_fault_stop(uint8_t id);

/* Partition stack'inin ust siniri (yeni cerceve kurmak icin). */
uint32_t sched_partition_stack_top(uint8_t id);

/* Su an penceresi acik olan partition (0 = yok / cekirdek). */
uint8_t sched_current_partition(void);

/* Calisan gorevin partition kimligi (0 = cekirdek gorevi). */
uint8_t sched_task_partition(void);

/* Gorevin partition kimligi (0 = cekirdek gorevi). */
uint8_t sched_partition_of_task(TaskHandle_t t);

/* Partition stack'inin PSPLIM degeri (koruma bandinin ustu). */
uint32_t sched_partition_stack_limit(uint8_t id);

partition_state_t sched_partition_state(uint8_t id);

/* HM yeniden baslatma istatistikleri (FR-4.6.4 - 4.6.7) */
uint32_t sched_restart_count(uint8_t id);
uint32_t sched_restart_latency_max_us(void);
uint32_t sched_restart_cost_max_us(void);

/* Tamamlanan major frame sayisi. */
uint32_t sched_major_frames(void);

/* FR-4.2.7 - 4.2.9: pencere zamanlama raporu (konsol gorevinden). */
void sched_print_timing_report(void);

#endif
