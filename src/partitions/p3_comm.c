/* P3_COMM: UART0'in sahibi. Her periyotta once cekirdek mesajlarini (CONSOLE),
 * sonra islenmis ornekleri (PROC_DATA) tek satirlik CSV olarak bloklamadan
 * yazar (FR-4.5.7, FR-4.5.8, NFR-P-03). */
#include <stdio.h>
#include "partitions/common.h"
#include "drivers/uart_drv.h"

#define CONSOLE_MAX 96
#define CONSOLE_PER_PERIOD 16 /* bir periyotta en fazla; geri kalani sonra */

void p3_main(void)
{
    apex_port_t console = port_or_idle("CONSOLE");
    apex_port_t data = port_or_idle("PROC_DATA");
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
