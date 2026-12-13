#include "kernel/safe_state.h"
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "drivers/uart_drv.h"

/* Watchdog scratch yazmaclari resetten sag cikar: guvenli durum kodu burada */
#define SCRATCH_MAGIC 0xA9E70653u

void safe_state_report_last_reset(void)
{
    /* yalniz watchdog_enable ile kurulan watchdog'un resetleri (SWD/flash resetleri degil) */
    if (!watchdog_enable_caused_reboot() || !(watchdog_hw->reason & WATCHDOG_REASON_TIMER_BITS))
        return; /* FORCE: SWD/OpenOCD veya yazilim resetinden */
    if (watchdog_hw->scratch[0] == SCRATCH_MAGIC)
        printf("[%8lu] Onceki reset: watchdog, guvenli durum kodu=%lu\r\n",
               (unsigned long)(time_us_64() / 1000), (unsigned long)watchdog_hw->scratch[1]);
    else
        printf("[%8lu] Onceki reset: watchdog zaman asimi (zamanlayici kilitlendi)\r\n",
               (unsigned long)(time_us_64() / 1000));
    watchdog_hw->scratch[0] = 0;
}

void safe_state_enter(safe_err_t code, const char *reason)
{
    /* Kesmeler kapatilir: zamanlayici ve partition'lar bir daha calismaz. */
    (void)save_and_disable_interrupts();
    watchdog_hw->scratch[0] = SCRATCH_MAGIC;
    watchdog_hw->scratch[1] = (uint32_t)code;

    for (;;)
    {
        /* Watchdog etkinse kart yeniden baslamasin diye beslenir; guvenli
         * durumda kalmak, hatali yapilandirmayla tekrar acmaktan iyidir. */
        watchdog_update();
        char line[96];
        snprintf(line, sizeof line, "[%8lu] [FATAL] Guvenli durum: kod=%d (%s)\r\n",
                 (unsigned long)(time_us_64() / 1000), (int)code, reason ? reason : "-");
        uart_drv_panic_puts(line); /* kesmeler kapali: yoklamali yazim */
        for (int i = 0; i < 20; i++) /* 2 s; watchdog 200 ms'den sik beslenir */
        {
            busy_wait_ms(100);
            watchdog_update();
        }
    }
}
