#include "kernel/klog.h"
#include "kernel/console.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "drivers/uart_drv.h"
#include "drivers/sd_log.h"
#include "kernel/hm.h"
#include "kernel/sched.h"
#include "kernel/ports.h"
#include "kernel/mpu.h"
#include "kernel/inject.h"
#include <stdlib.h>
#include "hardware/sync.h"

#define CONSOLE_PRIO (tskIDLE_PRIORITY + 1) /* partition'larin altinda */
#define CONSOLE_STACK_WORDS 768
#define CONSOLE_PERIOD_MS 20
#define STATUS_EVERY_MS 10000
#define LINE_MAX 32

static StaticTask_t s_tcb;
static StackType_t s_stack[CONSOLE_STACK_WORDS];
static uint32_t s_hm_log_dropped;

static const char *state_name(partition_state_t s)
{
    static const char *const n[] = {"DORMANT", "RUNNING", "WAITING", "PREEMPTED", "STOPPED", "DISABLED"};
    return (unsigned)s <= PS_DISABLED ? n[s] : "?";
}

static void print_health(void)
{
    kprintf("---- health: olay=%lu, kayip=%lu, hm_log_atilan=%lu ----", (unsigned long)hm_total_events(),
            (unsigned long)hm_lost_events(), (unsigned long)s_hm_log_dropped);
    kprintf("uart_atilan=%lu, klog_atilan=%lu, sd_hm_kaydi=%lu", (unsigned long)uart_drv_dropped(),
            (unsigned long)klog_dropped(), (unsigned long)sd_log_error_records());
    kprintf("yeniden baslatma: olay->kurulum max=%lu us, kurma isi max=%lu us",
            (unsigned long)sched_restart_latency_max_us(), (unsigned long)sched_restart_cost_max_us());
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        const apex_cfg_partition_t *p = &g_config.partitions[n];
        const mpu_fault_info_t *fi = mpu_fault_info(p->id);
        kprintf("P%u %-10s %-9s %-11s ihlal=%lu son=0x%08lX yb=%lu", p->id, p->name,
                state_name(sched_partition_state(p->id)), p->privileged ? "ayricalikli" : "yetkisiz",
                (unsigned long)fi->count, (unsigned long)fi->addr, (unsigned long)sched_restart_count(p->id));
    }
}

/* "inj <tur> <P1-P4>" (FR-4.7) */
static void handle_inject(const char *args)
{
    char *end;
    long type = strtol(args, &end, 10);
    while (*end == ' ')
        end++;
    if (*end == 'P' || *end == 'p')
        end++;
    long part = strtol(end, &end, 10);
    uint32_t seq = 0;
    const char *err = (end == args) ? "kullanim: inj <1-6> <P1-P4>"
                                    : inject_request((uint8_t)type, (uint8_t)part, &seq);
    if (err)
        kprintf("gecersiz komut: %s", err);
    else
        klog("[INJ] #%lu %s -> P%ld", (unsigned long)seq, inject_type_name((uint8_t)type), part);
}

static void handle_line(const char *line)
{
    if (line[0] == '\0')
        return;
    if (strcmp(line, "timing") == 0)
        sched_print_timing_report();
    else if (strcmp(line, "ports") == 0)
        ports_print_report();
    else if (strncmp(line, "inj ", 4) == 0)
        handle_inject(line + 4);
    else if (strcmp(line, "health") == 0)
        print_health();
#if APEX_TEST_BUILD
    else if (strcmp(line, "hang") == 0)
    {
        /* NFR-E-03 testi: cekirdek kilitlenir, watchdog 200 ms sonra resetler */
        klog("[TEST] cekirdek kilitleniyor (kesmeler kapali)");
        vTaskDelay(pdMS_TO_TICKS(50)); /* mesaj UART'a ulassin */
        (void)save_and_disable_interrupts();
        for (;;)
            __asm volatile("nop");
    }
#endif
    else
#if APEX_TEST_BUILD
        kprintf("gecersiz komut: '%s' (timing | health | ports | inj <1-6> <P1-P4> | hang)", line);
#else
        kprintf("gecersiz komut: '%s' (timing | health | ports)", line);
#endif
}

/* HM olaylari: konsola (CONSOLE -> P3) ve SD kaydi icin HM_LOG -> P4 (FR-4.6.12) */
static void print_hm_events(void)
{
    static apex_port_t hm_port;
    static bool have_port, looked_up;
    if (!looked_up)
    {
        looked_up = true;
        have_port = (ports_lookup("HM_LOG", &hm_port) == APEX_OK);
    }
    hm_record_t r;
    while (hm_pop(&r))
    {
        klog("[HM] P%u %s -> %s (detay=0x%08lX, inj=#%lu)", r.partition, hm_event_name(r.event),
             hm_action_name(r.action), (unsigned long)r.detail, (unsigned long)r.seq);
        if (have_port && ports_send(0, hm_port, &r, sizeof r) != APEX_OK)
            s_hm_log_dropped++;
    }
}

static void console_task(void *arg)
{
    (void)arg;
    char line[LINE_MAX];
    size_t len = 0;
    bool overflow = false;
    TickType_t last_status = xTaskGetTickCount();

    for (;;)
    {
        int c;
        while ((c = uart_drv_getc()) >= 0)
        {
            if (c == '\r' || c == '\n')
            {
                line[len] = '\0';
                if (overflow)
                    kprintf("gecersiz komut: satir cok uzun");
                else
                    handle_line(line);
                len = 0;
                overflow = false;
            }
            else if (c < 0x20 || c > 0x7E)
                continue; /* baglanti acilirken gelen gurultu vb. */
            else if (len < LINE_MAX - 1)
                line[len++] = (char)c;
            else
                overflow = true;
        }

        print_hm_events();

        if (xTaskGetTickCount() - last_status >= pdMS_TO_TICKS(STATUS_EVERY_MS))
        {
            last_status = xTaskGetTickCount();
            klog("durum: major=%lu, hm_olay=%lu, uart_atilan=%lu, klog_atilan=%lu", (unsigned long)sched_major_frames(),
                   (unsigned long)hm_total_events(), (unsigned long)uart_drv_dropped(), (unsigned long)klog_dropped());
        }
        vTaskDelay(pdMS_TO_TICKS(CONSOLE_PERIOD_MS));
    }
}

void console_start(void)
{
    xTaskCreateStatic(console_task, "console", CONSOLE_STACK_WORDS, NULL, CONSOLE_PRIO, s_stack, &s_tcb);
}
