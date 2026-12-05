#include "kernel/klog.h"
#include "kernel/sched.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "hardware/timer.h"
#include "kernel/config.h"
#include "kernel/hm.h"
#include "kernel/safe_state.h"
#include "kernel/svc.h"
#include "drivers/uart_drv.h"
#include "apex/apex.h"

/* Oncelikler: zamanlayici > partition'lar > konsol > idle */
#define SCHED_PRIO (configMAX_PRIORITIES - 1)
#define PART_PRIO (tskIDLE_PRIORITY + 3)
#define SCHED_STACK_WORDS 2048 /* partition init'leri (FatFs) bu stack'te calisir */
#define MAX_EVENTS (2 * APEX_MAX_WINDOWS)
/* Zamanlayici alarmi TIMER1'de: TIMER0 sayac yazmaclari partition'lara MPU ile
 * salt-okunur acik ve ARMv8-M MPU'da "ayricalikliya yaz, yetkisize oku" izni
 * yok; TIMER0 kesmesi INTR'yi yazamazdi. Zaman tablosu TIMER1 saatiyle isler. */
#define SCHED_TIMER timer1_hw
static inline uint64_t now_us(void) { return timer_time_us_64(SCHED_TIMER); }
#define START_DELAY_US 5000 /* ilk major frame baslangicina kadar */
#define NOTIFY_ALARM (1u << 0)   /* pencere siniri */
#define NOTIFY_WAIT_REQ (1u << 1) /* partition periodic_wait cagirdi: askiya al */

/* Zaman tablosu olaylari: pencere baslangici (partition 1..4) veya bosluk (0) */
typedef struct
{
    uint32_t offset_us;
    uint32_t next_same_us; /* ayni partition'in sonraki penceresi (major'u asabilir) */
    uint8_t partition;
} sched_event_t;

typedef struct
{
    uint32_t windows;      /* acilan pencere sayisi */
    uint32_t jitter_max;   /* us, planlanan baslangica gore */
    uint64_t jitter_sum;   /* ortalama icin */
    uint32_t over_limit;   /* sapmasi SCHED_JITTER_LIMIT_US'yi asan pencere (FR-4.2.9) */
    uint32_t overruns;     /* pencere bittiginde isini bitirmemis (FR-4.2.11) */
} part_stats_t;

/* Linker betiginden (tools/validate_config.py -> partitions_sections.ld) */
extern uint8_t __p1_stack_start[], __p2_stack_start[], __p3_stack_start[], __p4_stack_start[];
extern uint8_t __p1_data_start[], __p2_data_start[], __p3_data_start[], __p4_data_start[];
extern uint8_t __p1_data_end[], __p2_data_end[], __p3_data_end[], __p4_data_end[];
extern uint8_t __p1_data_load[], __p2_data_load[], __p3_data_load[], __p4_data_load[];
extern uint8_t __p1_bss_start[], __p2_bss_start[], __p3_bss_start[], __p4_bss_start[];
extern uint8_t __p1_bss_end[], __p2_bss_end[], __p3_bss_end[], __p4_bss_end[];

static uint8_t *const k_stack[APEX_MAX_PARTITIONS] = {__p1_stack_start, __p2_stack_start, __p3_stack_start, __p4_stack_start};
static uint8_t *const k_data[APEX_MAX_PARTITIONS] = {__p1_data_start, __p2_data_start, __p3_data_start, __p4_data_start};
static uint8_t *const k_data_end[APEX_MAX_PARTITIONS] = {__p1_data_end, __p2_data_end, __p3_data_end, __p4_data_end};
static uint8_t *const k_data_load[APEX_MAX_PARTITIONS] = {__p1_data_load, __p2_data_load, __p3_data_load, __p4_data_load};
static uint8_t *const k_bss[APEX_MAX_PARTITIONS] = {__p1_bss_start, __p2_bss_start, __p3_bss_start, __p4_bss_start};
static uint8_t *const k_bss_end[APEX_MAX_PARTITIONS] = {__p1_bss_end, __p2_bss_end, __p3_bss_end, __p4_bss_end};

static StaticTask_t s_part_tcb[APEX_MAX_PARTITIONS];
static TaskHandle_t s_part_task[APEX_MAX_PARTITIONS];
static volatile partition_state_t s_state[APEX_MAX_PARTITIONS];
static part_stats_t s_stats[APEX_MAX_PARTITIONS];
/* ARINC 653 periyot/is takibi: is, periyot basinda serbest birakilir ve
 * periyot bitmeden apex_periodic_wait() cagirmalidir (FR-4.2.11). */
static uint32_t s_period_us[APEX_MAX_PARTITIONS];
static uint32_t s_job[APEX_MAX_PARTITIONS];
static uint64_t s_deadline[APEX_MAX_PARTITIONS];
static bool s_overrun_reported[APEX_MAX_PARTITIONS];
static uint64_t s_epoch;

static StaticTask_t s_sched_tcb;
static StackType_t s_sched_stack[SCHED_STACK_WORDS];
static TaskHandle_t s_sched_task;

static sched_event_t s_events[MAX_EVENTS];
static uint32_t s_n_events;
static uint32_t s_major_us;

static int s_alarm = -1;
static volatile uint64_t s_irq_time;
static volatile uint8_t s_current;
static volatile uint32_t s_major_frames;
static uint32_t s_switch_max_us;   /* kesme -> partition devam ettirildi */
static uint32_t s_irq_lat_max_us;  /* planlanan an -> kesme */
static uint32_t s_missed_alarms;

/* ---------------- partition bellegi ---------------- */

static void partition_mem_reset(uint8_t idx)
{
    /* .data FLASH'taki kopyadan yuklenir, .bss sifirlanir (acilis ve FR-4.6.5) */
    if (k_data_end[idx] > k_data[idx])
        memcpy(k_data[idx], k_data_load[idx], (size_t)(k_data_end[idx] - k_data[idx]));
    if (k_bss_end[idx] > k_bss[idx])
        memset(k_bss[idx], 0, (size_t)(k_bss_end[idx] - k_bss[idx]));
}

static void partition_entry(void *arg)
{
    uint8_t idx = (uint8_t)(uintptr_t)arg;
    g_partition_apps[idx].main();
    for (;;) /* main donmemeli; donerse partition bekler */
        apex_periodic_wait();
}

/* ---------------- zaman tablosu ---------------- */

static void build_events(void)
{
    s_major_us = (uint32_t)g_config.major_ms * 1000u;
    s_n_events = 0;
    for (uint8_t i = 0; i < g_config.n_windows; i++)
    {
        const apex_cfg_window_t *w = &g_config.windows[i];
        uint32_t start = (uint32_t)w->offset_ms * 1000u;
        uint32_t end = start + (uint32_t)w->duration_ms * 1000u;
        s_events[s_n_events++] = (sched_event_t){start, 0, w->partition};
        /* Sonraki pencere hemen baslamiyorsa bosluk olayi */
        uint32_t next = (i + 1 < g_config.n_windows) ? (uint32_t)g_config.windows[i + 1].offset_ms * 1000u
                                                    : s_major_us + (uint32_t)g_config.windows[0].offset_ms * 1000u;
        if (next != end && end < s_major_us)
            s_events[s_n_events++] = (sched_event_t){end, 0, 0};
    }
    for (uint32_t k = 0; k < s_n_events; k++)
    {
        uint8_t p = s_events[k].partition;
        if (!p)
            continue;
        for (uint32_t step = 1; step <= s_n_events; step++)
        {
            uint32_t j = (k + step) % s_n_events;
            if (s_events[j].partition == p)
            {
                s_events[k].next_same_us = s_events[j].offset_us + (j <= k ? s_major_us : 0);
                break;
            }
        }
    }
}

static void alarm_cb(uint alarm_num)
{
    (void)alarm_num;
    s_irq_time = now_us();
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(s_sched_task, NOTIFY_ALARM, eSetBits, &woken);
    portYIELD_FROM_ISR(woken);
}

static void report_overrun(uint8_t i, uint64_t now)
{
    if (s_overrun_reported[i])
        return;
    s_overrun_reported[i] = true;
    s_stats[i].overruns++;
    hm_report(HM_EV_TIME_OVERRUN, i + 1, (uint32_t)(now - s_epoch) / 1000u); /* detay: ms */
}

static void new_job(uint8_t i, uint32_t job)
{
    s_job[i] = job;
    s_deadline[i] = s_epoch + (uint64_t)(job + 1) * s_period_us[i];
    s_overrun_reported[i] = false;
}

/* next_same_abs: bu partition'in bir sonraki penceresinin baslangici */
static void end_window(uint8_t id, uint64_t now, uint64_t next_same_abs)
{
    uint8_t i = id - 1;
    if (s_state[i] == PS_STOPPED || s_state[i] == PS_DISABLED)
        return;
    if (s_state[i] == PS_RUNNING)
    {
        s_state[i] = PS_PREEMPTED;
        /* Periyot bitmeden baska penceresi yoksa isi yetisemez: hemen bildir */
        if (next_same_abs >= s_deadline[i])
            report_overrun(i, now);
    }
    vTaskSuspend(s_part_task[i]);
}

static void start_window(uint8_t id, uint64_t abs_start)
{
    uint8_t i = id - 1;
    partition_state_t st = s_state[i];
    uint32_t job = (uint32_t)((abs_start - s_epoch) / s_period_us[i]);
    switch (st)
    {
    case PS_DORMANT:
        new_job(i, job);
        break;
    case PS_WAITING:
        if (job == s_job[i])
            return; /* bu periyodun isi bitti: pencere bos gecer */
        new_job(i, job);
        break;
    case PS_PREEMPTED:
        if (job != s_job[i])
            report_overrun(i, abs_start); /* yeni periyot geldi, eski is surmekte */
        break;
    default:
        return; /* STOPPED / DISABLED */
    }
    s_state[i] = PS_RUNNING;
    vTaskResume(s_part_task[i]); /* periodic_wait SVC'sinden sonrasi devam eder */
}

/* periodic_wait cagiran (WAITING) partition'lari askiya al */
static void suspend_waiting(void)
{
    for (uint8_t i = 0; i < APEX_MAX_PARTITIONS; i++)
        if (s_part_task[i] && (s_state[i] == PS_WAITING || s_state[i] == PS_STOPPED || s_state[i] == PS_DISABLED))
            vTaskSuspend(s_part_task[i]);
}

static void sched_task(void *arg)
{
    (void)arg;
    svc_install(); /* FreeRTOS SVC isleyicisini kurdu; APEX trampolini artik takilabilir */
    /* Partition init'leri: ayricalikli, zaman tablosu baslamadan once. FreeRTOS
     * calisirken yapilir, cunku SDK sem/alarm birlikte calisma katmani (SD surucusu)
     * zamanlayici baslamadan kilitleniyor. */
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        uint8_t i = g_config.partitions[n].id - 1;
        if (g_partition_apps[i].init)
            g_partition_apps[i].init();
    }
    klog("Zaman tablosu basliyor: %lu olay / %u ms major frame", (unsigned long)s_n_events, g_config.major_ms);
    klog_set_running(); /* bundan sonra cekirdek mesajlari CONSOLE portu -> P3 */

    uint64_t frame_base = now_us() + START_DELAY_US;
    uint32_t idx = 0;
    uint64_t target = frame_base + s_events[0].offset_us;
    uint64_t cur_next_same = 0;
    s_epoch = frame_base;

    if (timer_hardware_alarm_set_target(SCHED_TIMER, (uint)s_alarm, from_us_since_boot(target)))
        xTaskNotify(xTaskGetCurrentTaskHandle(), NOTIFY_ALARM, eSetBits);

    for (;;)
    {
        uint32_t bits = 0;
        xTaskNotifyWait(0, 0xFFFFFFFFu, &bits, portMAX_DELAY);
        if (bits & NOTIFY_WAIT_REQ)
            suspend_waiting();
        if (!(bits & NOTIFY_ALARM))
            continue;
        uint64_t irq_t = s_irq_time;

        /* Onceki pencereyi kapat, yenisini ac */
        uint8_t next = s_events[idx].partition;
        if (s_current)
            end_window(s_current, irq_t, cur_next_same);
        s_current = next;
        if (next)
        {
            start_window(next, target);
            cur_next_same = frame_base + s_events[idx].next_same_us;
        }

        uint64_t now = now_us();
        uint32_t jitter = now > target ? (uint32_t)(now - target) : 0;
        uint32_t irq_lat = irq_t > target ? (uint32_t)(irq_t - target) : 0;
        uint32_t sw = now > irq_t ? (uint32_t)(now - irq_t) : 0;
        if (irq_lat < 1000000u) /* gecerli olcum (ilk tur icin koruma) */
        {
            if (irq_lat > s_irq_lat_max_us)
                s_irq_lat_max_us = irq_lat;
            if (sw > s_switch_max_us)
                s_switch_max_us = sw;
        }
        if (next)
        {
            part_stats_t *ps = &s_stats[next - 1];
            ps->windows++;
            ps->jitter_sum += jitter;
            if (jitter > ps->jitter_max)
                ps->jitter_max = jitter;
            if (jitter > SCHED_JITTER_LIMIT_US)
                ps->over_limit++;
        }

        /* Sonraki olay: mutlak zamanla planlanir, kayma birikmez */
        if (++idx >= s_n_events)
        {
            idx = 0;
            frame_base += s_major_us;
            s_major_frames++;
        }
        target = frame_base + s_events[idx].offset_us;
        if (timer_hardware_alarm_set_target(SCHED_TIMER, (uint)s_alarm, from_us_since_boot(target)))
        {
            /* Hedef gecmis: hemen isle, kacirilan sinir olarak say */
            s_missed_alarms++;
            s_irq_time = now_us();
            xTaskNotify(xTaskGetCurrentTaskHandle(), NOTIFY_ALARM, eSetBits);
        }
    }
}

/* ---------------- genel API ---------------- */

void sched_init(void)
{
    build_events();
    uart_drv_flush_blocking(); /* UART TX tamponu P3 bolgesinde: sifirlanmadan bosalt */
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        const apex_cfg_partition_t *p = &g_config.partitions[n];
        uint8_t i = p->id - 1;
        partition_mem_reset(i);
        s_period_us[i] = (uint32_t)p->period_ms * 1000u;
        s_part_task[i] = xTaskCreateStatic(partition_entry, p->name, p->stack_bytes / sizeof(StackType_t),
                                           (void *)(uintptr_t)i, PART_PRIO, (StackType_t *)k_stack[i],
                                           &s_part_tcb[i]);
        vTaskSuspend(s_part_task[i]); /* ilk penceresine kadar */
        s_state[i] = PS_DORMANT;
    }
}

void sched_start(void)
{
    s_alarm = timer_hardware_alarm_claim_unused(SCHED_TIMER, true);
    timer_hardware_alarm_set_callback(SCHED_TIMER, (uint)s_alarm, alarm_cb);
    s_sched_task = xTaskCreateStatic(sched_task, "sched", SCHED_STACK_WORDS, NULL, SCHED_PRIO,
                                     s_sched_stack, &s_sched_tcb);
    if (!s_sched_task)
        safe_state_enter(SAFE_ERR_SCHEDULER, "zamanlayici gorevi olusturulamadi");
}

void sched_svc_periodic_wait(uint8_t id)
{
    /* SVC isleyicisinden (oncelik 0x80): partition bloke olmaz, zamanlayici
     * gorevi SVC donusunde hemen calisip onu askiya alir. */
    BaseType_t woken = pdFALSE;
    if (s_state[id - 1] == PS_RUNNING)
        s_state[id - 1] = PS_WAITING; /* STOPPED/DISABLED korunur */
    xTaskNotifyFromISR(s_sched_task, NOTIFY_WAIT_REQ, eSetBits, &woken);
    portYIELD_FROM_ISR(woken);
}

void sched_partition_fault_stop(uint8_t id)
{
    /* Hata isleyicisinden (oncelik 0x80): partition durdurulur, zamanlayici
     * gorevi onu askiya alir; diger partition'lar etkilenmez (FR-4.3.9). */
    BaseType_t woken = pdFALSE;
    s_state[id - 1] = PS_STOPPED;
    xTaskNotifyFromISR(s_sched_task, NOTIFY_WAIT_REQ, eSetBits, &woken);
    portYIELD_FROM_ISR(woken);
}

uint32_t sched_partition_stack_top(uint8_t id)
{
    const apex_cfg_partition_t *p = config_partition(id);
    return p ? (uint32_t)(uintptr_t)k_stack[id - 1] + p->stack_bytes : 0;
}

uint8_t sched_current_partition(void) { return s_current; }

uint8_t sched_task_partition(void)
{
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    for (uint8_t i = 0; i < APEX_MAX_PARTITIONS; i++)
        if (s_part_task[i] && s_part_task[i] == self)
            return i + 1;
    return 0;
}

partition_state_t sched_partition_state(uint8_t id)
{
    return (id >= 1 && id <= APEX_MAX_PARTITIONS) ? s_state[id - 1] : PS_DISABLED;
}

uint32_t sched_major_frames(void) { return s_major_frames; }

void sched_print_timing_report(void)
{
    /* FR-4.2.7 - 4.2.9 */
    kprintf("---- timing: major=%lu, minor %u ms / major %u ms ----",
           (unsigned long)s_major_frames, g_config.minor_ms, g_config.major_ms);
    kprintf("part  periyot  pencere   ort_us  max_us  >%dus  asim", SCHED_JITTER_LIMIT_US);
    uint32_t total_over = 0;
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        uint8_t i = g_config.partitions[n].id - 1;
        const part_stats_t *s = &s_stats[i];
        uint32_t avg = s->windows ? (uint32_t)(s->jitter_sum / s->windows) : 0;
        kprintf("P%u  %4u ms  %9lu  %7lu  %6lu  %5lu  %4lu", i + 1,
               (unsigned)(s_period_us[i] / 1000u), (unsigned long)s->windows,
               (unsigned long)avg, (unsigned long)s->jitter_max, (unsigned long)s->over_limit,
               (unsigned long)s->overruns);
        total_over += s->over_limit;
    }
    kprintf("gecis_max=%lu us, kesme_gecikme_max=%lu us, kacirilan_alarm=%lu, sapma>%dus toplam=%lu",
           (unsigned long)s_switch_max_us, (unsigned long)s_irq_lat_max_us,
           (unsigned long)s_missed_alarms, SCHED_JITTER_LIMIT_US, (unsigned long)total_over);
}
