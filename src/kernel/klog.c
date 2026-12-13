#include "kernel/klog.h"
#include <stdarg.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "kernel/ports.h"

#define KLOG_LINE 96 /* CONSOLE port max_msg */

static apex_port_t s_console;
static bool s_have_port, s_running;
static volatile uint32_t s_dropped;

void klog_init(void) { s_have_port = (ports_lookup("CONSOLE", &s_console) == APEX_OK); }
void klog_set_running(void) { s_running = true; }
uint32_t klog_dropped(void) { return s_dropped; }

static void emit(bool stamp, const char *fmt, va_list ap)
{
    char line[KLOG_LINE];
    int n = 0;
    if (stamp)
        n = snprintf(line, sizeof line, "[%8lu] ", (unsigned long)(time_us_64() / 1000));
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    if (m < 0)
        m = 0;
    n += m;
    if (n > KLOG_LINE - 3)
        n = KLOG_LINE - 3; /* kesildi */
    line[n++] = '\r';
    line[n++] = '\n';
    line[n] = '\0';

    if (!s_running || !s_have_port)
        fputs(line, stdout); /* acilis: P3 henuz calismiyor */
    else if (ports_send(0, s_console, line, (uint16_t)n) != APEX_OK)
        s_dropped++;
}

void klog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    emit(true, fmt, ap);
    va_end(ap);
}

void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    emit(false, fmt, ap);
    va_end(ap);
}
