#ifndef APEX_MPU_H
#define APEX_MPU_H

/* Mekansal bolutleme (FR-4.3): ARMv8-M MPU + yetkisiz partition modu.
 *
 * Yetkisiz bir partition calisirken yalniz su bolgeler tanimlidir:
 *   FLASH (kod+sabitler, salt-okunur, calistirilabilir), kendi RAM bolgesi
 *   (RW, XN), TIMER0 sayac yazmaclari (salt-okunur) ve system.json'da ona
 *   verilen cevre birimleri (RW). Diger her erisim MemManage hatasi uretir.
 * Cekirdek gorevleri ve ayricalikli partition'lar PRIVDEFENA ile calisir. */

#include <stdint.h>

void mpu_init(void);

/* FreeRTOSConfig.h traceTASK_SWITCHED_IN: PendSV icinde, ayricalikli. */
void apex_on_task_switched_in(void);

/* Partition'in son bellek ihlali (konsol 'health'). */
typedef struct
{
    uint32_t count;
    uint32_t addr;
    uint32_t pc;
    uint32_t cfsr;
} mpu_fault_info_t;

const mpu_fault_info_t *mpu_fault_info(uint8_t id);

/* Yeniden baslatma: partition init'i kendi gorevinde AYRICALIKLI calisir;
 * init bitince (APEX_SVC_INIT_DONE) yetkisiz moda gecer. */
void mpu_begin_init_phase(uint8_t id);
void mpu_end_init_phase(uint8_t id); /* SVC isleyicisinden */
const char *mpu_fault_kind(uint32_t cfsr);

#endif
