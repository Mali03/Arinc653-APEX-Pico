#include "kernel/inject.h"
#include "hardware/sync.h"
#include "kernel/config.h"

static const char *const k_names[INJ_COUNT] = {
    "-", "MEM_WRITE_KERNEL", "MEM_READ_OTHER", "EXEC_XN", "STACK_OVERFLOW", "TIME_OVERRUN", "PORT_UNAUTH",
};

static uint8_t s_pending[APEX_MAX_PARTITIONS];
static uint32_t s_pending_seq[APEX_MAX_PARTITIONS];
static uint32_t s_active_seq[APEX_MAX_PARTITIONS];
#ifdef APEX_TEST_BUILD
static uint32_t s_seq;
#endif

const char *inject_type_name(uint8_t type) { return type < INJ_COUNT ? k_names[type] : "?"; }

const char *inject_request(uint8_t type, uint8_t partition, uint32_t *seq_out)
{
#ifndef APEX_TEST_BUILD
    (void)type;
    (void)partition;
    (void)seq_out;
    return "enjeksiyon yalniz test derlemesinde (APEX_TEST_BUILD)";
#else
    const apex_cfg_partition_t *p = config_partition(partition);
    if (type == INJ_NONE || type >= INJ_COUNT)
        return "gecersiz tur (1-6)";
    if (!p)
        return "gecersiz partition";
    if (p->privileged && type <= INJ_EXEC_XN)
        return "ayricalikli partition MPU ile kisitlanmaz (K-04), bu tur uygulanamaz";
    uint32_t irq = save_and_disable_interrupts();
    if (s_pending[partition - 1])
    {
        restore_interrupts(irq);
        return "bu partition icin bekleyen enjeksiyon var";
    }
    s_pending[partition - 1] = type;
    s_pending_seq[partition - 1] = ++s_seq;
    *seq_out = s_seq;
    restore_interrupts(irq);
    return 0;
#endif
}

uint8_t inject_fetch(uint8_t partition)
{
    uint32_t irq = save_and_disable_interrupts();
    uint8_t t = s_pending[partition - 1];
    if (t)
    {
        s_active_seq[partition - 1] = s_pending_seq[partition - 1];
        s_pending[partition - 1] = INJ_NONE;
    }
    restore_interrupts(irq);
    return t;
}

uint32_t inject_take_seq(uint8_t partition)
{
    if (partition < 1 || partition > APEX_MAX_PARTITIONS)
        return 0;
    uint32_t irq = save_and_disable_interrupts();
    uint32_t s = s_active_seq[partition - 1];
    s_active_seq[partition - 1] = 0;
    restore_interrupts(irq);
    return s;
}
