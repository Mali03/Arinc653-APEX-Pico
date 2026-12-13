#include "kernel/klog.h"
#include "kernel/sched.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "hardware/timer.h"
#include "hardware/watchdog.h"
#include "kernel/mpu.h"
#include "apex/apex_svc.h"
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
/* Stack'in altinda koruma bandi: PSPLIM bandin ustundedir. FreeRTOS gorev
 * degisiminde r4-r11/s16-s31/LR/PSPLIM'i yazilimla (PSPLIM denetimi olmadan)
 * kaydeder (<= 104 B); stack sinira dayaliyken bu kayit bantta kalir, bolge
 * disina (komsu partition'a) tasamaz. */
#define STACK_GUARD_BYTES 128
#define WATCHDOG_MS 200          /* NFR-E-03: her major frame'de beslenir */
#define RESTART_LIMIT 3          /* FR-4.6.7: bu kadar yeniden baslatma ... */
#define RESTART_WINDOW_FRAMES 10 /* ... bu kadar major frame icinde -> devre disi */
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
/* Yeniden baslatma (FR-4.6.4 - 4.6.7) */
static volatile bool s_in_init[APEX_MAX_PARTITIONS];  /* init calisiyor: sure asimi sayilmaz */
static volatile bool s_restart_pending[APEX_MAX_PARTITIONS]; /* sonraki penceresinin basinda */
static uint64_t s_restart_event_t[APEX_MAX_PARTITIONS];
static uint32_t s_restarts[APEX_MAX_PARTITIONS];
static uint32_t s_restart_frame[APEX_MAX_PARTITIONS][RESTART_LIMIT];
static uint32_t s_restart_lat_max_us; /* olay -> partition yeniden kuruldu */
static uint32_t s_restart_cost_us, s_restart_cost_max_us; /* yeniden kurma isinin suresi */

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

/* Yeniden baslatilan partition'in girisi: init kendi penceresinde ve
 * AYRICALIKLI calisir (mpu init fazi), sonra SVC ile yetkisiz moda gecer. */
static void partition_restart_entry(void *arg)
{
    uint8_t idx = (uint8_t)(uintptr_t)arg;
    if (g_partition_apps[idx].init)
        g_partition_apps[idx].init();
    __asm volatile("svc %0" : : "i"(APEX_SVC_INIT_DONE) : "memory");
    partition_entry(arg);
}

void sched_svc_init_done(uint8_t id) { s_in_init[id - 1] = false; }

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
        if (next_same_abs >= s_deadline[i] && !s_in_init[i])
            report_overrun(i, now);
    }
    vTaskSuspend(s_part_task[i]);
}

static void partition_restart(uint8_t i, uint64_t t_event);

static void start_window(uint8_t id, uint64_t abs_start)
{
    uint8_t i = id - 1;
    if (s_restart_pending[i])
    {
        /* Yeniden kurma suresi bu partition'in penceresinden harcanir; pencere
         * baslangic sapmasindan ayri tutulur (s_restart_cost_us). */
        uint64_t t0 = now_us();
        s_restart_pending[i] = false;
        partition_restart(i, s_restart_event_t[i]);
        s_restart_cost_us = (uint32_t)(now_us() - t0);
        if (s_restart_cost_us > s_restart_cost_max_us)
            s_restart_cost_max_us = s_restart_cost_us;
    }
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
        if (job != s_job[i] && !s_in_init[i])
            report_overrun(i, abs_start); /* yeni periyot geldi, eski is surmekte */
        if (s_in_init[i])
            new_job(i, job); /* init suresince is takibi yeni periyoda kayar */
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

static void create_task(uint8_t i, bool restart);

/* FR-4.6.4 - 4.6.7: partition bastan kurulur. Zamanlayici gorevinde, pencere
 * sinirinda calisir; partition o an calismiyordur. */
static void partition_restart(uint8_t i, uint64_t t_event)
{
    const apex_cfg_partition_t *p = config_partition(i + 1);
    if (!p || s_state[i] == PS_DISABLED)
        return;

    /* son RESTART_LIMIT yeniden baslatma RESTART_WINDOW_FRAMES icindeyse devre disi */
    uint32_t n = s_restarts[i]++;
    s_restart_frame[i][n % RESTART_LIMIT] = s_major_frames;
    if (n + 1 >= RESTART_LIMIT &&
        s_major_frames - s_restart_frame[i][(n + 1) % RESTART_LIMIT] < RESTART_WINDOW_FRAMES)
    {
        s_state[i] = PS_DISABLED;
        vTaskSuspend(s_part_task[i]);
        klog("[HM] P%u %u major frame icinde %u. yeniden baslatma istegi: DEVRE DISI (FR-4.6.7)",
             i + 1, RESTART_WINDOW_FRAMES, RESTART_LIMIT);
        return;
    }

    vTaskDelete(s_part_task[i]); /* statik: TCB/stack serbest birakilmaz, hemen yeniden kullanilir */
    partition_mem_reset(i);      /* .data FLASH'tan, .bss sifir (FR-4.6.5) */
    s_in_init[i] = true;
    mpu_begin_init_phase(i + 1);
    create_task(i, true);
    s_state[i] = PS_DORMANT;
    s_overrun_reported[i] = false;

    uint64_t now = time_us_64();
    uint32_t lat = now > t_event ? (uint32_t)(now - t_event) : 0;
    if (lat > s_restart_lat_max_us)
        s_restart_lat_max_us = lat;
    klog("[HM] P%u yeniden baslatildi (#%lu, olaydan %lu us sonra)", i + 1,
         (unsigned long)s_restarts[i], (unsigned long)lat);
}

static void apply_hm_actions(void)
{
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        uint8_t i = g_config.partitions[n].id - 1;
        uint64_t t = 0;
        hm_action_t a = hm_take_action(i + 1, &t);
        if (a == HM_ACT_RESTART && !s_restart_pending[i])
        {
            /* Is, partition'in KENDI penceresinin basinda yapilir: maliyet ona
             * yazilir, diger partition'larin pencere baslangici gecikmez. */
            s_restart_pending[i] = true;
            s_restart_event_t[i] = t;
            if (s_state[i] != PS_DISABLED)
            {
                s_state[i] = PS_STOPPED; /* yeniden kurulana kadar calismaz */
                vTaskSuspend(s_part_task[i]);
            }
        }
        else if (a == HM_ACT_STOP && s_state[i] != PS_DISABLED)
        {
            s_state[i] = PS_STOPPED;
            vTaskSuspend(s_part_task[i]);
            klog("[HM] P%u durduruldu", i + 1);
        }
    }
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
    watchdog_enable(WATCHDOG_MS, true); /* hata ayiklayicida durunca sayma */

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
        apply_hm_actions(); /* olaydan en gec bir pencere sonra (FR-4.6.4) */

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

        uint64_t now = now_us() - s_restart_cost_us;
        s_restart_cost_us = 0;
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
            watchdog_update(); /* NFR-E-03 */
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

static void create_task(uint8_t i, bool restart)
{
    const apex_cfg_partition_t *p = config_partition(i + 1);
    s_part_task[i] = xTaskCreateStatic(restart ? partition_restart_entry : partition_entry, p->name,
                                       (p->stack_bytes - STACK_GUARD_BYTES) / sizeof(StackType_t),
                                       (void *)(uintptr_t)i, PART_PRIO,
                                       (StackType_t *)(k_stack[i] + STACK_GUARD_BYTES), &s_part_tcb[i]);
    vTaskSuspend(s_part_task[i]); /* ilk penceresine kadar */
}

uint32_t sched_restart_count(uint8_t id) { return (id >= 1 && id <= APEX_MAX_PARTITIONS) ? s_restarts[id - 1] : 0; }
uint32_t sched_restart_latency_max_us(void) { return s_restart_lat_max_us; }
uint32_t sched_restart_cost_max_us(void) { return s_restart_cost_max_us; }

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
        create_task(i, false);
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

uint32_t sched_partition_stack_limit(uint8_t id)
{
    return (id >= 1 && id <= APEX_MAX_PARTITIONS) ? (uint32_t)(uintptr_t)k_stack[id - 1] + STACK_GUARD_BYTES : 0;
}

uint8_t sched_partition_of_task(TaskHandle_t t)
{
    for (uint8_t i = 0; i < APEX_MAX_PARTITIONS; i++)
        if (s_part_task[i] && s_part_task[i] == t)
            return i + 1;
    return 0;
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
