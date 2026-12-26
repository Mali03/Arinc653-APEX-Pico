/* P4_LOGGER: SD kartin (SPI0) tek sahibi (FR-4.5.14). Her periyotta (100 ms)
 * HM_LOG'daki saglik olaylarini ERROR seviyesinde (ayni periyotta tek sync, FR-4.6.12) ve
 * saniyede bir SD_SAMPLE'daki son ornegi INFO seviyesinde kaydeder.
 * Calisirken olusan ilk yazma/sync hatasinda HM'ye bir kez SD_ERROR bildirir ve
 * SD kaydini birakir: olayin kendisi SD'ye yazilmaya calisilip dongu olusturmaz,
 * yanit vermeyen kart her periyotta P4'u bekletmez. */
#include <stdio.h>
#include "kernel/klog.h" /* init ayricalikli calisir: UART yerine CONSOLE portu */
#include "partitions/common.h"
#include "drivers/sd_log.h"
#include "kernel/hm.h"

#define SAMPLE_EVERY_N 10 /* 100 ms periyot -> 1 Hz */

static bool s_sd_ok PARTITION_BSS(4);

void p4_init(void)
{
    sd_log_status_t st = sd_log_init();
    s_sd_ok = (st == SD_LOG_OK);
    if (s_sd_ok)
    {
        klog("[P4] SD log hazir, boot=%lu", (unsigned long)sd_log_boot_no());
        sd_log_event("SYS", "BOOT", SD_LOG_LVL_INFO, "LOG", "boot=%lu", (unsigned long)sd_log_boot_no());
    }
    else
    {
        klog("[P4] SD log baslatilamadi (kod=%d, fr=%d), SD'siz devam ediliyor", (int)st,
             sd_log_last_fresult());
    }
}

/* Olay detayi: sd_log_status_t (5 = yazma, 6 = sync) */
static void sd_check(sd_log_status_t st)
{
    if (st == SD_LOG_OK || !s_sd_ok)
        return;
    s_sd_ok = false;
    apex_report_error(APEX_EV_SD_ERROR, (uint32_t)st);
}

void p4_main(void)
{
    apex_port_t hm_port = port_or_idle("HM_LOG");
    apex_port_t sample_port = port_or_idle("SD_SAMPLE");
    uint32_t n = 0;
    if (!s_sd_ok)
        apex_report_error(APEX_EV_SD_MISSING, 0);
    for (;;)
    {
        hm_record_t r;
        uint16_t len = 0;
        while (apex_receive_queuing(hm_port, &r, sizeof r, &len) == APEX_OK)
        {
            if (!s_sd_ok || len != sizeof r)
                continue; /* kuyruk yine de bosaltilir */
            char part[4] = {'P', (char)('0' + r.partition), 0, 0};
            sd_check(sd_log_event(r.partition ? part : "KERNEL", hm_event_name(r.event), SD_LOG_LVL_ERROR,
                                  hm_action_name(r.action), "t_us=%llu detail=%lu seq=%lu",
                                  (unsigned long long)r.tick_us, (unsigned long)r.detail, (unsigned long)r.seq));
        }

        sample_t s;
        if (s_sd_ok && (++n % SAMPLE_EVERY_N) == 0 &&
            apex_read_sampling(sample_port, &s, sizeof s, &len) == APEX_OK)
            sd_check(sd_log_event("P2_PROC", "SAMPLE", SD_LOG_LVL_INFO, "LOG", "seq=%lu az=%.3f",
                                  (unsigned long)s.seq, s.d.az));
        if (s_sd_ok)
            sd_check(sd_log_sync_pending()); /* periyottaki tum HM kayitlari icin tek sync */
        apex_periodic_wait();
    }
}
