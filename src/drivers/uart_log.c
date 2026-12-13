#include "uart_log.h"
#include <stdarg.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "drivers/uart_drv.h"

void uart_log_init(void)
{
    uart_drv_init(); /* bloklamayan stdio surucusu (FR-4.5.8) */
}

/* printf uart_drv uzerinden gider: bloklamaz, tampon doluysa karakter atilir. */
void uart_log(const char *fmt, ...)
{
    printf("[%8lu] ", (unsigned long)(time_us_64() / 1000));
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\r\n");
}