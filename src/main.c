#include <stdio.h>
#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"
#include "drivers/uart_log.h"
#include "drivers/mpu6050.h"
#include "drivers/sd_log.h"
#include "kernel/config.h"
#include "kernel/safe_state.h"

/* Faz 1: FreeRTOS uzerinde sensor gorevi + nabiz gorevi.
 * Partition/zaman tablosu yapisi sonraki fazlarda bu dosyanin yerini alacak. */

#define I2C_PORT i2c1
#define PIN_SDA 26
#define PIN_SCL 27

#define SENSOR_PERIOD_MS 10   // 100 Hz örnekleme (FR-4.5.3)
#define SD_LOG_EVERY_N 100    // her 100 okumada (1 Hz) bir SD'ye kayit
#define I2C_ERR_THRESHOLD 3   // art arda 3 hatada olay (FR-4.5.6)

#define SENSOR_STACK_WORDS 2048
#define HEARTBEAT_STACK_WORDS 512

static StaticTask_t s_sensor_tcb;
static StackType_t s_sensor_stack[SENSOR_STACK_WORDS];
static StaticTask_t s_hb_tcb;
static StackType_t s_hb_stack[HEARTBEAT_STACK_WORDS];

static void sensor_task(void *arg)
{
    (void)arg;

    // SD kart: basarisiz olursa sistem calismaya devam eder (hata izolasyonu)
    bool sd_ok = (sd_log_init() == SD_LOG_OK);
    if (sd_ok)
    {
        uart_log("SD log hazir, boot=%lu", (unsigned long)sd_log_boot_no());
        sd_log_event("SYS", "BOOT", SD_LOG_LVL_INFO, "LOG", "boot=%lu",
                     (unsigned long)sd_log_boot_no());
    }
    else
    {
        uart_log("SD log baslatilamadi, SD'siz devam ediliyor");
    }

    mpu6050_status_t st = mpu6050_init(I2C_PORT, PIN_SDA, PIN_SCL);
    if (st != MPU6050_OK)
    {
        if (sd_ok)
            sd_log_event("SENSOR", "INIT_FAIL", SD_LOG_LVL_FATAL, "STOP", "code=%d", (int)st);
        for (;;)
        {
            uart_log("MPU6050 baslatilamadi (kod=%d)", (int)st);
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }
    uart_log("MPU6050 hazir");
    if (sd_ok)
        sd_log_event("SENSOR", "INIT_OK", SD_LOG_LVL_INFO, "LOG", NULL);

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t count = 0;
    uint32_t i2c_err_run = 0; // art arda gelen hata sayisi

    for (;;)
    {
        mpu6050_raw_t raw;
        mpu6050_data_t d;

        if (mpu6050_read_raw(&raw) == MPU6050_OK)
        {
            if (i2c_err_run >= I2C_ERR_THRESHOLD)
            {
                uart_log("sensor okumasi duzeldi");
                if (sd_ok)
                    sd_log_event("SENSOR", "I2C_OK", SD_LOG_LVL_INFO, "LOG", "errors=%lu",
                                 (unsigned long)i2c_err_run);
            }
            i2c_err_run = 0;

            // Tek satirlik CSV, <= 80 bayt (FR-4.5.7, NFR-P-03): ax,ay,az [g], gx,gy,gz [dps]
            mpu6050_convert(&raw, &d);
            uart_log("%.3f,%.3f,%.3f,%.1f,%.1f,%.1f",
                     d.ax, d.ay, d.az, d.gx, d.gy, d.gz);

            if (sd_ok && (++count % SD_LOG_EVERY_N) == 0)
                sd_log_event("SENSOR", "SAMPLE", SD_LOG_LVL_INFO, "LOG",
                             "ax=%d ay=%d az=%d", raw.ax, raw.ay, raw.az);
        }
        else if (++i2c_err_run == I2C_ERR_THRESHOLD)
        {
            // Her hatada degil, yalnizca esik asildiginda bir kez bildirilir
            uart_log("I2C hatasi: art arda %d okuma basarisiz", I2C_ERR_THRESHOLD);
            if (sd_ok)
                sd_log_event("SENSOR", "I2C_ERR", SD_LOG_LVL_ERROR, "LOG", "count=%d",
                             I2C_ERR_THRESHOLD);
        }

        // Kayma olmadan sabit periyot
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
    }
}

static void heartbeat_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(5000));
        uart_log("RTOS calisiyor, tick=%lu", (unsigned long)xTaskGetTickCount());
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    uart_log("STACK OVERFLOW: %s", name);
    for (;;)
        tight_loop_contents();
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
    boot_check_config();

    xTaskCreateStatic(sensor_task, "sensor", SENSOR_STACK_WORDS, NULL,
                      tskIDLE_PRIORITY + 2, s_sensor_stack, &s_sensor_tcb);
    xTaskCreateStatic(heartbeat_task, "hb", HEARTBEAT_STACK_WORDS, NULL,
                      tskIDLE_PRIORITY + 1, s_hb_stack, &s_hb_tcb);

    uart_log("FreeRTOS baslatiliyor");
    vTaskStartScheduler();

    // Buraya donulmemeli
    for (;;)
        tight_loop_contents();
}
