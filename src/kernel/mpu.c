#include "kernel/mpu.h"
#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "hardware/exception.h"
#include "hardware/structs/mpu.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/m33.h"
#include "hardware/regs/addressmap.h"
#include "drivers/uart_drv.h"
#include "kernel/config.h"
#include "kernel/hm.h"
#include "kernel/klog.h"
#include "kernel/safe_state.h"
#include "kernel/sched.h"
#include "apex/apex.h"

#define MPU_REGIONS 8
#define FAULT_PRIORITY 0x80 /* FromISR API'leri cagrilabilsin */

/* RBAR: BASE | SH | AP | XN ; RLAR: LIMIT | ATTRINDX | EN */
#define AP_RW_ANY (1u << 1)
#define AP_RO_ANY (3u << 1)
#define XN 1u
#define ATTR_NORMAL 0u /* MAIR Attr0 */
#define ATTR_DEVICE 1u /* MAIR Attr1 */
#define RBAR(base, ap, xn) (((base) & ~0x1Fu) | (ap) | (xn))
#define RLAR(limit, attr) (((limit) & ~0x1Fu) | ((attr) << 1) | 1u)

/* Cevre birimi bitleri -> adres (atomik takma adlar dahil 16 KB) */
static const uint32_t k_periph_base[8] = {
    I2C0_BASE, I2C1_BASE, SPI0_BASE, SPI1_BASE, UART0_BASE, UART1_BASE, SIO_BASE, TIMER0_BASE,
};

extern uint8_t __apex_ramcode_start[], __apex_ramcode_end[]; /* config/ld/section_default_data.incl */

typedef struct
{
    uint8_t n;
    uint32_t rbar[MPU_REGIONS];
    uint32_t rlar[MPU_REGIONS];
} mpu_set_t;

static mpu_set_t s_sets[APEX_MAX_PARTITIONS];
static bool s_unpriv[APEX_MAX_PARTITIONS];
static volatile bool s_init_phase[APEX_MAX_PARTITIONS];
static mpu_fault_info_t s_fault[APEX_MAX_PARTITIONS];
static uint8_t s_loaded; /* su an yuklu set (0 = yok) */

static void add(mpu_set_t *s, uint32_t base, uint32_t limit_incl, uint32_t ap, uint32_t xn, uint32_t attr)
{
    if (s->n < MPU_REGIONS)
    {
        s->rbar[s->n] = RBAR(base, ap, xn);
        s->rlar[s->n] = RLAR(limit_incl, attr);
        s->n++;
    }
}

static void build_set(const apex_cfg_partition_t *p)
{
    mpu_set_t *s = &s_sets[p->id - 1];
    s->n = 0;
    add(s, XIP_BASE, XIP_BASE + PICO_FLASH_SIZE_BYTES - 1, AP_RO_ANY, 0, ATTR_NORMAL);
    add(s, p->mem_base, p->mem_base + p->mem_size - 1, AP_RW_ANY, XN, ATTR_NORMAL);
    /* SDK'nin RAM'e koydugu kod (libgcc/libm, ör. 64 bit bolme): RO + calistirilabilir */
    if ((uintptr_t)__apex_ramcode_end > (uintptr_t)__apex_ramcode_start)
        add(s, (uint32_t)(uintptr_t)__apex_ramcode_start, (uint32_t)(uintptr_t)__apex_ramcode_end - 1,
            AP_RO_ANY, 0, ATTR_NORMAL);
    /* TIMER0: yalniz TIMERAWH/TIMERAWL'i iceren 32 baytlik pencere (time_us_64) */
    add(s, TIMER0_BASE + 0x20, TIMER0_BASE + 0x3F, AP_RO_ANY, XN, ATTR_DEVICE);
    for (uint8_t b = 0; b < 7; b++) /* TIMER0 (bit 7) yukarida */
        if (p->periph_mask & (1u << b))
        {
            uint32_t size = (k_periph_base[b] == SIO_BASE) ? 0x1000u : 0x4000u;
            add(s, k_periph_base[b], k_periph_base[b] + size - 1, AP_RW_ANY, XN, ATTR_DEVICE);
        }
}

static void load_set(uint8_t id)
{
    if (s_loaded == id)
        return;
    mpu_hw->ctrl = 0;
    __dsb();
    const mpu_set_t *s = id ? &s_sets[id - 1] : NULL;
    for (uint8_t r = 0; r < MPU_REGIONS; r++)
    {
        mpu_hw->rnr = r;
        if (s && r < s->n)
        {
            mpu_hw->rbar = s->rbar[r];
            mpu_hw->rlar = s->rlar[r];
        }
        else
            mpu_hw->rlar = 0;
    }
    mpu_hw->ctrl = M33_MPU_CTRL_PRIVDEFENA_BITS | M33_MPU_CTRL_ENABLE_BITS;
    __dsb();
    __isb();
    s_loaded = id;
}

void apex_on_task_switched_in(void)
{
    uint8_t id = sched_task_partition();
    bool unpriv = id && s_unpriv[id - 1] && !s_init_phase[id - 1];
    load_set(unpriv ? id : 0);
    uint32_t c;
    __asm volatile("mrs %0, control" : "=r"(c));
    c = unpriv ? (c | 1u) : (c & ~1u); /* CONTROL.nPRIV: thread modu yetkisi */
    __asm volatile("msr control, %0\n isb" : : "r"(c) : "memory");
}

void mpu_begin_init_phase(uint8_t id) { s_init_phase[id - 1] = true; }

void mpu_end_init_phase(uint8_t id)
{
    s_init_phase[id - 1] = false;
    if (s_unpriv[id - 1])
    {
        load_set(id);
        uint32_t c;
        __asm volatile("mrs %0, control" : "=r"(c));
        __asm volatile("msr control, %0\n isb" : : "r"(c | 1u) : "memory");
    }
}

/* ---------------- hata isleme (FR-4.3.6 - 4.3.9, 4.3.12) ---------------- */

const char *mpu_fault_kind(uint32_t cfsr)
{
    if (cfsr & (1u << 20))
        return "STACK_OVERFLOW"; /* UFSR.STKOF: PSPLIM asildi */
    if (cfsr & (1u << 4))
        return "MSTKERR";
    if (cfsr & (1u << 0))
        return "IACCVIOL"; /* yasak/XN bolgeden komut */
    if (cfsr & (1u << 1))
        return "DACCVIOL"; /* yasak veri erisimi */
    if (cfsr & 0xFF00u)
        return "BUSFAULT";
    if (cfsr & 0xFFFF0000u)
        return "USAGEFAULT";
    return "FAULT";
}

const mpu_fault_info_t *mpu_fault_info(uint8_t id)
{
    return (id >= 1 && id <= APEX_MAX_PARTITIONS) ? &s_fault[id - 1] : NULL;
}

/* Durdurulan partition burada bekler; HM eylemi (yeniden baslatma) gorevi
 * bastan kurar. Yetkisiz modda calisir. */
static void partition_fault_trap(void)
{
    for (;;)
        apex_periodic_wait();
}

static void __attribute__((noreturn)) kernel_fault(uint32_t exc, uint32_t cfsr, uint32_t *frame)
{
    char line[120];
    bool frame_ok = !(cfsr & ((1u << 4) | (1u << 12) | (1u << 20)));
    snprintf(line, sizeof line, "\r\n[FATAL] cekirdek hatasi: %s cfsr=0x%08lX hfsr=0x%08lX mmfar=0x%08lX pc=0x%08lX exc=0x%08lX\r\n",
             mpu_fault_kind(cfsr), (unsigned long)cfsr, (unsigned long)scb_hw->hfsr,
             (unsigned long)scb_hw->mmfar, (unsigned long)(frame_ok && frame ? frame[6] : 0),
             (unsigned long)exc);
    uart_drv_panic_puts(line);
    safe_state_enter(SAFE_ERR_FAULT, "partition'a atfedilemeyen donanim hatasi");
}

uint32_t apex_fault_c(uint32_t exc, uint32_t *psp, uint32_t *msp)
{
    uint32_t cfsr = scb_hw->cfsr;
    uint32_t mmfar = scb_hw->mmfar, bfar = scb_hw->bfar;
    scb_hw->cfsr = cfsr; /* yaz-1-temizle */

    bool from_thread_psp = (exc & 0xCu) == 0xCu;
    uint8_t id = from_thread_psp ? sched_task_partition() : 0;
    if (!id)
        kernel_fault(exc, cfsr, from_thread_psp ? psp : msp);

    /* Yigin cercevesi gecersiz olabilir (stack tasmasi / yigina yazma hatasi) */
    bool frame_ok = !(cfsr & ((1u << 4) | (1u << 12) | (1u << 20)));
    uint32_t pc = frame_ok ? psp[6] : 0;
    uint32_t addr = (cfsr & (1u << 7)) ? mmfar : (cfsr & (1u << 15)) ? bfar : pc;
    if (cfsr & (1u << 20)) /* STKOF: asilan sinir = PSPLIM */
    {
        addr = sched_partition_stack_limit(id);
        /* Ozyineleme FreeRTOS'un taşma desenini (stack'in alt 16 kelimesi) ezdi;
         * olay burada zaten bildirildi, desen yenilenir ki gorev degisimindeki
         * kontrol ayni tasmayi ikinci kez yakalamasin. */
        uint32_t *w = (uint32_t *)(uintptr_t)addr;
        for (int k = 0; k < 16; k++)
            w[k] = 0xA5A5A5A5u;
    }

    mpu_fault_info_t *fi = &s_fault[id - 1];
    fi->count++;
    fi->addr = addr;
    fi->pc = pc;
    fi->cfsr = cfsr;

    klog("[MPU] P%u ihlal: %s adres=0x%08lX pc=0x%08lX", id, mpu_fault_kind(cfsr),
         (unsigned long)addr, (unsigned long)pc); /* FR-4.3.7 */
    hm_report(HM_EV_MEM_VIOLATION, id, addr);
    sched_partition_fault_stop(id);

    /* Hatali baglama donulmez: stack'in tepesine tuzak fonksiyonuna donen
     * temiz bir cerceve kurulur (stack tasmasinda da gecerli). */
    uint32_t top = sched_partition_stack_top(id) & ~7u;
    uint32_t *f = (uint32_t *)(top - 8 * 4);
    for (int i = 0; i < 5; i++)
        f[i] = 0;
    f[5] = 0;                                              /* LR */
    f[6] = (uint32_t)(uintptr_t)partition_fault_trap & ~1u; /* PC */
    f[7] = 0x01000000u;                                    /* xPSR: Thumb */
    __asm volatile("msr psp, %0" : : "r"(f));
    m33_hw->fpccr &= ~M33_FPCCR_LSPACT_BITS; /* bekleyen tembel FP yiginlamasini iptal et */
    return exc | 0x10u;                       /* standart (FP'siz) cerceveyle don */
}

__attribute__((naked)) static void fault_entry(void)
{
    __asm volatile(
        "   mov r0, lr          \n"
        "   mrs r1, psp         \n"
        "   mrs r2, msp         \n"
        "   bl apex_fault_c     \n"
        "   bx r0               \n");
}

static void hardfault_handler(void)
{
    kernel_fault(0, scb_hw->cfsr, NULL);
}

void mpu_init(void)
{
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        const apex_cfg_partition_t *p = &g_config.partitions[n];
        s_unpriv[p->id - 1] = !p->privileged;
        build_set(p);
    }
    mpu_hw->mair[0] = 0xFFu | (0x04u << 8); /* Attr0: normal WB; Attr1: Device-nGnRE */

    exception_set_exclusive_handler(MEMMANAGE_EXCEPTION, fault_entry);
    exception_set_exclusive_handler(BUSFAULT_EXCEPTION, fault_entry);
    exception_set_exclusive_handler(USAGEFAULT_EXCEPTION, fault_entry);
    exception_set_exclusive_handler(HARDFAULT_EXCEPTION, hardfault_handler);
    exception_set_priority(MEMMANAGE_EXCEPTION, FAULT_PRIORITY);
    exception_set_priority(BUSFAULT_EXCEPTION, FAULT_PRIORITY);
    exception_set_priority(USAGEFAULT_EXCEPTION, FAULT_PRIORITY);
    scb_hw->shcsr |= M33_SHCSR_MEMFAULTENA_BITS | M33_SHCSR_BUSFAULTENA_BITS | M33_SHCSR_USGFAULTENA_BITS;

    load_set(0);
    s_loaded = 0xFF; /* ilk gecis yuklesin */
}
