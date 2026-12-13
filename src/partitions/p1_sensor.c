/* P1_SENSOR: MPU6050'yi (I2C1) her periyotta (10 ms, 100 Hz) okur ve
 * SENSOR_SAMPLE sampling portuna yazar (FR-4.5.3). Art arda 3 okuma hatasinda
 * HM'ye bir kez I2C_ERROR bildirir (FR-4.5.6). */
#include <stdio.h>
#include "kernel/klog.h" /* init ayricalikli calisir: UART yerine CONSOLE portu */
#include "partitions/common.h"

#define I2C_PORT i2c1
#define PIN_SDA 26
#define PIN_SCL 27
#define I2C_ERR_THRESHOLD 3

static bool s_mpu_ok PARTITION_BSS(1);

void p1_init(void)
{
    mpu6050_status_t st = mpu6050_init(I2C_PORT, PIN_SDA, PIN_SCL);
    s_mpu_ok = (st == MPU6050_OK);
    klog("[P1] MPU6050 %s (kod=%d)", s_mpu_ok ? "hazir" : "baslatilamadi", (int)st);
}

void p1_main(void)
{
    apex_port_t out_port = port_or_idle("SENSOR_SAMPLE");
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
