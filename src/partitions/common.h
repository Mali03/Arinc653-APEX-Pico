#ifndef PARTITIONS_COMMON_H
#define PARTITIONS_COMMON_H

/* Partition'lar arasi mesaj bicimleri ve ortak yardimcilar. */

#include <stdint.h>
#include "apex/apex.h"
#include "kernel/partition.h"
#include "drivers/mpu6050.h"

/* SENSOR_SAMPLE, PROC_DATA, SD_SAMPLE mesaji: 28 B <= max_msg 32 */
typedef struct
{
    uint32_t seq;
    mpu6050_data_t d; /* ax,ay,az [g]; gx,gy,gz [dps] */
} sample_t;

/* Port adini cozer; yapilandirma hatasinda partition bos dongude bekler. */
static inline apex_port_t port_or_idle(const char *name)
{
    apex_port_t p = 0;
    if (apex_get_port(name, &p) != APEX_OK)
        for (;;)
            apex_periodic_wait();
    return p;
}


#endif
