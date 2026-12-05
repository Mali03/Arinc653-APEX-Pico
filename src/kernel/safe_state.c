#include "kernel/safe_state.h"
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"

void safe_state_enter(safe_err_t code, const char *reason)
{
    /* Kesmeler kapatilir: zamanlayici ve partition'lar bir daha calismaz. */
    (void)save_and_disable_interrupts();

    for (;;)
    {
        /* Watchdog etkinse kart yeniden baslamasin diye beslenir; guvenli
         * durumda kalmak, hatali yapilandirmayla tekrar acmaktan iyidir. */
        watchdog_update();
        printf("[%8lu] [FATAL] Guvenli durum: kod=%d (%s)\r\n",
               (unsigned long)(time_us_64() / 1000), (int)code, reason ? reason : "-");
        busy_wait_ms(2000);
    }
}
