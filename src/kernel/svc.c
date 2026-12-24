#include "kernel/svc.h"
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "hardware/exception.h"
#include "hardware/structs/scb.h"
#include "apex/apex.h"
#include "apex/apex_svc.h"
#include "kernel/config.h"
#include "kernel/hm.h"
#include "kernel/ports.h"
#include "kernel/sched.h"
#include "kernel/inject.h"
#include "kernel/mpu.h"

/* SVC onceligi: FreeRTOS "FromISR" API'lerini cagirabilmek icin
 * configMAX_SYSCALL_INTERRUPT_PRIORITY (16) ve ustu; zamanlayici alarmiyla ayni. */
#define APEX_SVC_PRIORITY 0x80

extern void isr_svcall(void); /* FreeRTOS SVC_Handler (portmacro.h eslemesi) */
void svc_dispatch(uint32_t *frame, uint32_t num);

__attribute__((naked)) static void svc_trampoline(void)
{
    __asm volatile(
        "   tst lr, #4              \n"
        "   ite eq                  \n"
        "   mrseq r0, msp           \n"
        "   mrsne r0, psp           \n"
        "   ldr r1, [r0, #24]       \n" /* yigindaki PC */
        "   ldrb r1, [r1, #-2]      \n" /* svc komutunun imm8 alani */
        "   cmp r1, #0x80           \n"
        "   bhs 1f                  \n"
        "   ldr r2, =isr_svcall     \n"
        "   bx r2                   \n" /* FreeRTOS: lr (EXC_RETURN) degismedi */
        "1: ldr r2, =svc_dispatch   \n"
        "   bx r2                   \n" /* r0 = cerceve, r1 = numara */
        "   .ltorg                  \n");
}

/* ---- tampon adresi denetimi: cekirdek, partition adina yalniz onun bolgesine
 * yazar ve yalniz onun bolgesinden ya da FLASH'tan okur ---- */
static bool in_region(uint8_t pid, uintptr_t a, uint32_t len)
{
    const apex_cfg_partition_t *c = config_partition(pid);
    return c && a >= c->mem_base && a + len <= c->mem_base + c->mem_size && a + len >= a;
}

static bool user_ptr_ok(uint8_t pid, const void *p, uint32_t len, bool kernel_writes)
{
    uintptr_t a = (uintptr_t)p;
    if (len == 0)
        return true;
    if (in_region(pid, a, len))
        return true;
    if (!kernel_writes && a >= XIP_BASE && a + len <= XIP_BASE + PICO_FLASH_SIZE_BYTES)
        return true;
    return false;
}

static apex_ret_t bad_ptr(uint8_t pid, const void *p)
{
    hm_report(HM_EV_MEM_VIOLATION, pid, (uint32_t)p);
    return APEX_ERR_PARAM;
}

void svc_dispatch(uint32_t *f, uint32_t num)
{
    uint8_t pid = sched_task_partition();
    if (!pid)
    {
        f[0] = APEX_ERR_PARAM; /* cekirdek gorevleri APEX SVC kullanmaz */
        return;
    }
    apex_ret_t r = APEX_OK;
    uint16_t n = 0;

    switch (num)
    {
    case APEX_SVC_PERIODIC_WAIT:
        sched_svc_periodic_wait(pid);
        return;
    case APEX_SVC_GET_TIME:
    {
        uint64_t t = time_us_64();
        f[0] = (uint32_t)t;
        f[1] = (uint32_t)(t >> 32);
        return;
    }
    case APEX_SVC_INIT_DONE:
        sched_svc_init_done(pid);
        mpu_end_init_phase(pid); /* SVC donusunde thread modu yetkisiz */
        return;
    case APEX_SVC_PARTITION_ID:
        f[0] = pid;
        return;
    case APEX_SVC_GET_PORT:
    {
        const char *name = (const char *)f[0];
        apex_port_t *out = (apex_port_t *)f[1];
        if (!user_ptr_ok(pid, name, APEX_NAME_LEN, false) && !user_ptr_ok(pid, name, 1, false))
            r = bad_ptr(pid, name);
        else if (!user_ptr_ok(pid, out, sizeof *out, true))
            r = bad_ptr(pid, out);
        else
        {
            char tmp[APEX_NAME_LEN + 1];
            strncpy(tmp, name, APEX_NAME_LEN); /* bolge sonunu asmamak icin kopya */
            tmp[APEX_NAME_LEN] = '\0';
            r = ports_lookup(tmp, out);
        }
        break;
    }
    case APEX_SVC_WRITE_SAMPLING:
    case APEX_SVC_SEND_QUEUING:
    {
        const void *msg = (const void *)f[1];
        uint16_t len = (uint16_t)f[2];
        if (!user_ptr_ok(pid, msg, len, false))
            r = bad_ptr(pid, msg);
        else if (num == APEX_SVC_WRITE_SAMPLING)
            r = ports_write_sampling(pid, (apex_port_t)f[0], msg, len);
        else
            r = ports_send(pid, (apex_port_t)f[0], msg, len);
        break;
    }
    case APEX_SVC_READ_SAMPLING:
    case APEX_SVC_RECEIVE_QUEUING:
    {
        void *buf = (void *)f[1];
        uint16_t cap = (uint16_t)f[2];
        uint16_t *len = (uint16_t *)f[3];
        if (!user_ptr_ok(pid, buf, cap, true))
            r = bad_ptr(pid, buf);
        else if (!user_ptr_ok(pid, len, sizeof *len, true))
            r = bad_ptr(pid, len);
        else
        {
            if (num == APEX_SVC_READ_SAMPLING)
                r = ports_read_sampling(pid, (apex_port_t)f[0], buf, cap, &n);
            else
                r = ports_receive(pid, (apex_port_t)f[0], buf, cap, &n);
            *len = n;
        }
        break;
    }
#ifdef APEX_TEST_BUILD
    case APEX_SVC_INJECT_POLL:
    {
        uint8_t t = inject_fetch(pid);
        uint32_t arg = 0;
        if (t == INJ_MEM_WRITE_KERNEL)
            arg = (uint32_t)(uintptr_t)&g_config; /* cekirdek RAM'i */
        else if (t == INJ_MEM_READ_OTHER)
        {
            const apex_cfg_partition_t *o = config_partition((uint8_t)(pid % g_config.n_partitions + 1));
            arg = o ? o->mem_base : 0;
        }
        else if (t == INJ_TIME_OVERRUN)
        {
            const apex_cfg_partition_t *me = config_partition(pid);
            arg = me ? 3u * me->period_ms * 1000u : 30000u; /* 3 periyot yogun calisma */
        }
        else if (t == INJ_PORT_UNAUTH)
        {
            apex_port_t id = 0;
            ports_lookup("HM_LOG", &id); /* kaynagi cekirdek: hicbir partition yazamaz */
            arg = id;
        }
        f[0] = t;
        f[1] = arg;
        return;
    }
#endif
    case APEX_SVC_REPORT_ERROR:
        hm_report((hm_event_t)(f[0] < APEX_HM_EVENT_COUNT ? f[0] : HM_EV_TIME_OVERRUN), pid, f[1]);
        break;
    default:
        r = APEX_ERR_PARAM;
        break;
    }
    f[0] = (uint32_t)r;
}

void svc_install(void)
{
    /* FreeRTOS isleyicisini kurduktan sonra RAM vektor tablosundaki SVCall
     * girdisini trampolinle degistir (exception_set_exclusive_handler zaten
     * kurulu isleyici varken panikler). */
    exception_handler_t *vt = (exception_handler_t *)scb_hw->vtor;
    vt[SVCALL_EXCEPTION] = svc_trampoline;
    exception_set_priority(SVCALL_EXCEPTION, APEX_SVC_PRIORITY);
    __dsb();
    __isb();
}
