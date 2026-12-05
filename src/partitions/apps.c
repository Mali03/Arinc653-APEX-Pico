/* Faz 3: zaman tablosunu dogrulamak icin gecici partition uygulamalari.
 * Veri, Faz 4'teki APEX portlari gelene kadar cekirdek bellegindeki gecici
 * bir yapi uzerinden aktarilir (kritik bolumle korunur). */

#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "kernel/partition.h"
#include "kernel/sched.h"
#include "kernel/hm.h"
#include "drivers/mpu6050.h"
#include "drivers/sd_log.h"

#define I2C_PORT i2c1
#define PIN_SDA 26
#define PIN_SCL 27
#define I2C_ERR_THRESHOLD 3 /* FR-4.5.6 */
#define SD_LOG_EVERY_N 100  /* 1 Hz */
#define AVG_N 4             /* P2 hareketli ortalama */

typedef struct
{
    uint32_t seq;
    mpu6050_data_t d;
} sample_t;

static sample_t s_raw;  /* P1 -> P2 (gecici, Faz 4: SENSOR_SAMPLE) */
static sample_t s_proc; /* P2 -> P3/P4 (gecici, Faz 4: PROC_DATA / SD_SAMPLE) */
static bool s_mpu_ok, s_sd_ok;

static void put(sample_t *dst, const sample_t *src)
{
    taskENTER_CRITICAL();
    *dst = *src;
    taskEXIT_CRITICAL();
}

static void get(sample_t *dst, const sample_t *src) { put(dst, src); }

/* ---------------- P1: sensor ---------------- */
static void p1_init(void)
{
    mpu6050_status_t st = mpu6050_init(I2C_PORT, PIN_SDA, PIN_SCL);
    s_mpu_ok = (st == MPU6050_OK);
    printf("[P1] MPU6050 %s (kod=%d)\r\n", s_mpu_ok ? "hazir" : "baslatilamadi", (int)st);
}

static void p1_main(void)
{
    sample_t out = {0};
    uint32_t err_run = 0;
    if (!s_mpu_ok)
        hm_report(HM_EV_SENSOR_MISSING, 1, 0);
    for (;;)
    {
        mpu6050_raw_t raw;
        if (s_mpu_ok && mpu6050_read_raw(&raw) == MPU6050_OK)
        {
            err_run = 0;
            mpu6050_convert(&raw, &out.d);
            out.seq++;
            put(&s_raw, &out);
        }
        else if (s_mpu_ok && ++err_run == I2C_ERR_THRESHOLD)
        {
            hm_report(HM_EV_I2C_ERROR, 1, err_run);
        }
        sched_periodic_wait();
    }
}

/* ---------------- P2: isleme ---------------- */
static void p2_main(void)
{
    sample_t hist[AVG_N] = {0};
    uint32_t n = 0, last_seq = 0;
    for (;;)
    {
        sample_t in;
        get(&in, &s_raw);
        if (in.seq != last_seq)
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
            put(&s_proc, &out);
        }
        sched_periodic_wait();
    }
}

/* ---------------- P3: iletisim (UART CSV) ---------------- */
static void p3_main(void)
{
    uint32_t last_seq = 0;
    for (;;)
    {
        sample_t s;
        get(&s, &s_proc);
        if (s.seq != last_seq)
        {
            last_seq = s.seq;
            /* FR-4.5.7, NFR-P-03: tek satir CSV <= 80 bayt */
            printf("[%8lu] %.3f,%.3f,%.3f,%.1f,%.1f,%.1f\r\n", (unsigned long)(time_us_64() / 1000),
                   s.d.ax, s.d.ay, s.d.az, s.d.gx, s.d.gy, s.d.gz);
        }
        sched_periodic_wait();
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
    uint32_t n = 0;
    if (!s_sd_ok)
        hm_report(HM_EV_SD_MISSING, 4, 0);
    for (;;)
    {
        if (s_sd_ok && (++n % SD_LOG_EVERY_N) == 0)
        {
            sample_t s;
            get(&s, &s_proc);
            sd_log_event("P2_PROC", "SAMPLE", SD_LOG_LVL_INFO, "LOG", "seq=%lu az=%.3f",
                         (unsigned long)s.seq, s.d.az);
        }
        sched_periodic_wait();
    }
}

const partition_app_t g_partition_apps[APEX_MAX_PARTITIONS] = {
    {p1_init, p1_main},
    {NULL, p2_main},
    {NULL, p3_main},
    {p4_init, p4_main},
};
