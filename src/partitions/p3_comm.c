/* P3_COMM: UART0'in sahibi. Her periyotta once cekirdek mesajlarini (CONSOLE),
 * sonra islenmis ornekleri (PROC_DATA) tek satirlik CSV olarak bloklamadan
 * yazar (FR-4.5.7, FR-4.5.8, NFR-P-03). */
#include <stdio.h>
#include "partitions/common.h"
#include "drivers/uart_drv.h"

#define CONSOLE_MAX 96
#define CONSOLE_PER_PERIOD 16 /* bir periyotta en fazla; geri kalani sonra */

/* UART'a basilan CSV hizi (Hz). Sensor her durumda 100 Hz orneklenir; burada
 * yalniz her N. ornek basilir. CMake: -DAPEX_CSV_HZ=10. NFR-P-03 icin 100. */
#ifndef CSV_HZ
#define CSV_HZ 100
#endif
#define SAMPLE_HZ 100
_Static_assert(CSV_HZ >= 1 && CSV_HZ <= SAMPLE_HZ && SAMPLE_HZ % CSV_HZ == 0,
               "CSV_HZ 100'u tam bolmeli (1, 2, 4, 5, 10, 20, 25, 50, 100)");
#define CSV_EVERY_N (SAMPLE_HZ / CSV_HZ)

void p3_main(void)
{
    apex_port_t console = port_or_idle("CONSOLE");
    apex_port_t data = port_or_idle("PROC_DATA");
    uint32_t skip = 0; /* stack'te: yeniden baslatmada sifirlanir */
    for (;;)
    {
        char msg[CONSOLE_MAX];
        uint16_t len = 0;
        for (int i = 0; i < CONSOLE_PER_PERIOD &&
                        apex_receive_queuing(console, msg, sizeof msg, &len) == APEX_OK;
             i++)
            uart_drv_write(msg, len);

        sample_t s;
        while (apex_receive_queuing(data, &s, sizeof s, &len) == APEX_OK)
        {
            if (++skip < CSV_EVERY_N)
                continue; /* kuyruk yine bosaltilir; yalniz basilmaz */
            skip = 0;
            char line[80]; /* NFR-P-03: <= 80 bayt */
            int n = snprintf(line, sizeof line, "[%8lu] %.3f,%.3f,%.3f,%.1f,%.1f,%.1f\r\n",
                             (unsigned long)(apex_get_time() / 1000), s.d.ax, s.d.ay, s.d.az, s.d.gx,
                             s.d.gy, s.d.gz);
            if (n > 0)
                uart_drv_write(line, (uint32_t)(n < (int)sizeof line ? n : (int)sizeof line - 1));
        }
        apex_periodic_wait();
    }
}
