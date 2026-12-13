#include <stdio.h>
#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"
#include "drivers/uart_log.h"
#include "kernel/config.h"
#include "kernel/safe_state.h"
#include "kernel/sched.h"
#include "kernel/console.h"
#include "kernel/ports.h"
#include "kernel/klog.h"
#include "kernel/mpu.h"
#include "kernel/hm.h"

/* Faz 3: zaman tablosu zamanlayicisi + 4 partition + cekirdek konsolu. */

/* FreeRTOS gorev degisiminde stack deseni bozuk bulundu (PSPLIM'e takilmayan
 * tasma). Partition ise HM'ye bildirilir: eylem (yeniden baslatma) zamanlayici
 * gorevinde, partition tekrar calismadan uygulanir. Cekirdek gorevi ise
 * kurtarilamaz: guvenli durum (NFR-E-02). */
void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    uint8_t id = sched_partition_of_task(task);
    if (id)
    {
        hm_report(HM_EV_MEM_VIOLATION, id, sched_partition_stack_limit(id));
        return;
    }
    (void)name;
    safe_state_enter(SAFE_ERR_FAULT, "cekirdek gorevi stack tasmasi");
}

static void boot_check_config(void)
{
    // FR-4.1.11 - 4.1.14: CRC-32 dogrulamasi, basarisizsa guvenli durum
    switch (config_load())
    {
    case APEX_CFG_OK:
        break;
    case APEX_CFG_ERR_CRC:
        safe_state_enter(SAFE_ERR_CONFIG_CRC, "yapilandirma CRC-32 uyusmuyor");
    case APEX_CFG_ERR_FORMAT:
        safe_state_enter(SAFE_ERR_CONFIG_FORMAT, "yapilandirma bicimi bozuk");
    default:
        safe_state_enter(SAFE_ERR_CONFIG_LIMITS, "yapilandirma sinirlari asiyor");
    }
    uart_log("Yapilandirma dogrulandi: %u partition, major frame %u ms, minor frame %u ms, CRC=0x%08lX",
             g_config.n_partitions, g_config.major_ms, g_config.minor_ms,
             (unsigned long)g_config.crc);
}

int main(void)
{
    uart_log_init();
    sleep_ms(2000);
    uart_log("Sistem baslatiliyor");
    safe_state_report_last_reset();
    boot_check_config();

    ports_init();    /* port tamponlari (FR-4.4) */
    klog_init();
    mpu_init();      /* MPU bolgeleri + hata isleyicileri (FR-4.3) */
    sched_init();    /* partition bellekleri + gorevler */
    sched_start();   /* zaman tablosu */
    console_start();

    uart_log("FreeRTOS baslatiliyor");
    vTaskStartScheduler();

    // Buraya donulmemeli
    for (;;)
        tight_loop_contents();
}
