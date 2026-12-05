/* P2_PROC: SENSOR_SAMPLE'dan taze ve yeni ornegi alir, 4 orneklik hareketli
 * ortalama uygular; sonucu PROC_DATA kuyruguna (P3) ve SD_SAMPLE'a (P4) yazar. */
#include "partitions/common.h"

#define AVG_N 4

static uint32_t s_queue_full PARTITION_BSS(2); /* PROC_DATA dolu oldugu icin atilan */

void p2_main(void)
{
    apex_port_t in_port = port_or_idle("SENSOR_SAMPLE");
    apex_port_t out_port = port_or_idle("PROC_DATA");
    apex_port_t sd_port = port_or_idle("SD_SAMPLE");
    sample_t hist[AVG_N] = {0};
    uint32_t n = 0, last_seq = 0;
    for (;;)
    {
        sample_t in;
        uint16_t len = 0;
        if (apex_read_sampling(in_port, &in, sizeof in, &len) == APEX_OK && len == sizeof in &&
            in.seq != last_seq)
        {
            last_seq = in.seq;
            hist[n++ % AVG_N] = in;
            uint32_t k = n < AVG_N ? n : AVG_N;
            sample_t out = {.seq = in.seq};
            for (uint32_t i = 0; i < k; i++)
            {
                out.d.ax += hist[i].d.ax / k;
                out.d.ay += hist[i].d.ay / k;
                out.d.az += hist[i].d.az / k;
                out.d.gx += hist[i].d.gx / k;
                out.d.gy += hist[i].d.gy / k;
                out.d.gz += hist[i].d.gz / k;
            }
            if (apex_send_queuing(out_port, &out, sizeof out) == APEX_ERR_FULL)
                s_queue_full++;
            apex_write_sampling(sd_port, &out, sizeof out);
        }
        apex_periodic_wait();
    }
}
