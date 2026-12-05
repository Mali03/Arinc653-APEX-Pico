#include "kernel/klog.h"
#include "kernel/console.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "pico/stdlib.h"
#include "drivers/uart_drv.h"
#include "kernel/hm.h"
#include "kernel/sched.h"
#include "kernel/ports.h"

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
    kprintf("uart_atilan=%lu, klog_atilan=%lu", (unsigned long)uart_drv_dropped(),
            (unsigned long)klog_dropped());
    for (uint8_t n = 0; n < g_config.n_partitions; n++)
    {
        const apex_cfg_partition_t *p = &g_config.partitions[n];
        kprintf("P%u %-16s %s", p->id, p->name, state_name(sched_partition_state(p->id)));
    }
}

static void handle_line(const char *line)
{
    if (line[0] == '\0')
        return;
    if (strcmp(line, "timing") == 0)
        sched_print_timing_report();
    else if (strcmp(line, "ports") == 0)
        ports_print_report();
    else if (strcmp(line, "health") == 0)
        print_health();
    else
        kprintf("gecersiz komut: '%s' (timing | health | ports)", line);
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
        klog("[HM] P%u %s -> %s (detay=%lu)", r.partition, hm_event_name(r.event),
             hm_action_name(r.action), (unsigned long)r.detail);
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
