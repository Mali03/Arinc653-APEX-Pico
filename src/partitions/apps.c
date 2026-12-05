/* Partition uygulamalari (Faz 4: veri akisi APEX portlari uzerinden).
 *   P1 MPU6050 -> SENSOR_SAMPLE (sampling) -> P2 hareketli ortalama
 *   P2 -> PROC_DATA (queuing) -> P3 UART CSV
 *   P2 -> SD_SAMPLE (sampling) -> P4 SD kaydi
 * init fonksiyonlari ayricalikli calisir (acilis); main'ler yalniz APEX kullanir. */

#include <stdio.h>
#include "pico/stdlib.h"
#include "apex/apex.h"
#include "kernel/partition.h"
#include "drivers/mpu6050.h"
#include "drivers/sd_log.h"

#define I2C_PORT i2c1
#define PIN_SDA 26
#define PIN_SCL 27
#define I2C_ERR_THRESHOLD 3 /* FR-4.5.6 */
#define AVG_N 4             /* P2 hareketli ortalama */
#define SD_LOG_EVERY_N 10   /* P4 periyodu 100 ms -> 1 Hz */

typedef struct
{
    uint32_t seq;
    mpu6050_data_t d; /* 24 B */
} sample_t;           /* 28 B <= port max_msg 32 */

static bool s_mpu_ok PARTITION_BSS(1);
static bool s_sd_ok PARTITION_BSS(4);

static apex_port_t port_or_halt(const char *name)
{
    apex_port_t p = 0;
    if (apex_get_port(name, &p) != APEX_OK)
        for (;;)
            apex_periodic_wait(); /* yapilandirma hatasi: partition bir sey yapmaz */
    return p;
}

/* ---------------- P1: sensor ---------------- */
static void p1_init(void)
{
    mpu6050_status_t st = mpu6050_init(I2C_PORT, PIN_SDA, PIN_SCL);
    s_mpu_ok = (st == MPU6050_OK);
    printf("[P1] MPU6050 %s (kod=%d)\r\n", s_mpu_ok ? "hazir" : "baslatilamadi", (int)st);
}

static void p1_main(void)
{
    apex_port_t out_port = port_or_halt("SENSOR_SAMPLE");
    sample_t out = {0};
    uint32_t err_run = 0;
    if (!s_mpu_ok)
        apex_report_error(APEX_EV_SENSOR_MISSING, 0);
    for (;;)
    {
        mpu6050_raw_t raw;
        if (s_mpu_ok && mpu6050_read_raw(&raw) == MPU6050_OK)
        {
            err_run = 0;
            mpu6050_convert(&raw, &out.d);
            out.seq++;
            apex_write_sampling(out_port, &out, sizeof out);
        }
        else if (s_mpu_ok && ++err_run == I2C_ERR_THRESHOLD)
        {
            apex_report_error(APEX_EV_I2C_ERROR, err_run);
        }
        apex_periodic_wait();
    }
}

/* ---------------- P2: isleme ---------------- */
static void p2_main(void)
{
    apex_port_t in_port = port_or_halt("SENSOR_SAMPLE");
    apex_port_t out_port = port_or_halt("PROC_DATA");
    apex_port_t sd_port = port_or_halt("SD_SAMPLE");
    sample_t hist[AVG_N] = {0};
    uint32_t n = 0, last_seq = 0, dropped = 0;
    for (;;)
    {
        sample_t in;
        uint16_t len = 0;
        /* yalniz taze (refresh_ms icinde yazilmis) ve yeni ornek islenir */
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
                dropped++;
            apex_write_sampling(sd_port, &out, sizeof out);
        }
        apex_periodic_wait();
    }
}

/* ---------------- P3: iletisim (UART CSV) ---------------- */
static void p3_main(void)
{
    apex_port_t in_port = port_or_halt("PROC_DATA");
    for (;;)
    {
        sample_t s;
        uint16_t len = 0;
        while (apex_receive_queuing(in_port, &s, sizeof s, &len) == APEX_OK)
        {
            /* FR-4.5.7, NFR-P-03: tek satir CSV <= 80 bayt */
            printf("[%8lu] %.3f,%.3f,%.3f,%.1f,%.1f,%.1f\r\n", (unsigned long)(apex_get_time() / 1000),
                   s.d.ax, s.d.ay, s.d.az, s.d.gx, s.d.gy, s.d.gz);
        }
        apex_periodic_wait();
    }
}

/* ---------------- P4: kayit (SD) ---------------- */
static void p4_init(void)
{
    s_sd_ok = (sd_log_init() == SD_LOG_OK);
    if (s_sd_ok)
    {
        printf("[P4] SD log hazir, boot=%lu\r\n", (unsigned long)sd_log_boot_no());
        sd_log_event("SYS", "BOOT", SD_LOG_LVL_INFO, "LOG", "boot=%lu", (unsigned long)sd_log_boot_no());
    }
    else
    {
        printf("[P4] SD log baslatilamadi, SD'siz devam ediliyor\r\n");
    }
}

static void p4_main(void)
{
    apex_port_t in_port = port_or_halt("SD_SAMPLE");
    uint32_t n = 0;
    if (!s_sd_ok)
        apex_report_error(APEX_EV_SD_MISSING, 0);
    for (;;)
    {
        sample_t s;
        uint16_t len = 0;
        if (s_sd_ok && (++n % SD_LOG_EVERY_N) == 0 &&
            apex_read_sampling(in_port, &s, sizeof s, &len) == APEX_OK)
        {
            sd_log_event("P2_PROC", "SAMPLE", SD_LOG_LVL_INFO, "LOG", "seq=%lu az=%.3f",
                         (unsigned long)s.seq, s.d.az);
        }
        apex_periodic_wait();
    }
}

const partition_app_t g_partition_apps[APEX_MAX_PARTITIONS] = {
    {p1_init, p1_main},
    {NULL, p2_main},
    {NULL, p3_main},
    {p4_init, p4_main},
};
