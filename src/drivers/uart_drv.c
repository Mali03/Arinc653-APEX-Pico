#include "drivers/uart_drv.h"
#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "hardware/uart.h"
#include "hardware/irq.h"
#include "hardware/sync.h"

#define UART_ID uart0
#define UART_IRQ UART0_IRQ
#define PIN_TX 0
#define PIN_RX 1
#define BAUD 115200

static char s_tx[UART_DRV_TX_BUF];
static volatile uint32_t s_tx_head, s_tx_tail; /* head: yazma (gorev), tail: okuma (IRQ) */
static char s_rx[UART_DRV_RX_BUF];
static volatile uint32_t s_rx_head, s_rx_tail;
static volatile uint32_t s_dropped;

/* Cagiran kesmeleri kapatmis olmali */
static void tx_pump(void)
{
    while (s_tx_tail != s_tx_head && uart_is_writable(UART_ID))
    {
        uart_get_hw(UART_ID)->dr = (uint8_t)s_tx[s_tx_tail % UART_DRV_TX_BUF];
        s_tx_tail++;
    }
    uart_set_irq_enables(UART_ID, true, s_tx_tail != s_tx_head);
}

static void uart_irq_handler(void)
{
    while (uart_is_readable(UART_ID))
    {
        char c = (char)uart_get_hw(UART_ID)->dr;
        if (s_rx_head - s_rx_tail < UART_DRV_RX_BUF)
            s_rx[s_rx_head++ % UART_DRV_RX_BUF] = c;
    }
    tx_pump();
}

static void drv_out_chars(const char *buf, int len)
{
    uint32_t irq = save_and_disable_interrupts();
    for (int i = 0; i < len; i++)
    {
        if (s_tx_head - s_tx_tail >= UART_DRV_TX_BUF)
            s_dropped++;
        else
            s_tx[s_tx_head++ % UART_DRV_TX_BUF] = buf[i];
    }
    tx_pump();
    restore_interrupts(irq);
}

static int drv_in_chars(char *buf, int len)
{
    int n = 0;
    while (n < len)
    {
        int c = uart_drv_getc();
        if (c < 0)
            break;
        buf[n++] = (char)c;
    }
    return n ? n : PICO_ERROR_NO_DATA;
}

static stdio_driver_t s_driver = {
    .out_chars = drv_out_chars,
    .in_chars = drv_in_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = false, /* satirlar zaten \r\n ile bitiyor */
#endif
};

void uart_drv_init(void)
{
    uart_init(UART_ID, BAUD);
    gpio_set_function(PIN_TX, GPIO_FUNC_UART);
    gpio_set_function(PIN_RX, GPIO_FUNC_UART);
    uart_set_fifo_enabled(UART_ID, true);
    irq_set_exclusive_handler(UART_IRQ, uart_irq_handler);
    irq_set_enabled(UART_IRQ, true);
    uart_set_irq_enables(UART_ID, true, false);
    stdio_set_driver_enabled(&s_driver, true);
}

uint32_t uart_drv_dropped(void) { return s_dropped; }
uint32_t uart_drv_pending(void) { return s_tx_head - s_tx_tail; }

int uart_drv_getc(void)
{
    uint32_t irq = save_and_disable_interrupts();
    int c = -1;
    if (s_rx_tail != s_rx_head)
        c = (unsigned char)s_rx[s_rx_tail++ % UART_DRV_RX_BUF];
    restore_interrupts(irq);
    return c;
}

void uart_drv_panic_puts(const char *s)
{
    /* Once tamponda kalanlar, sonra mesaj: hepsi yoklamali */
    while (s_tx_tail != s_tx_head)
    {
        uart_putc_raw(UART_ID, s_tx[s_tx_tail % UART_DRV_TX_BUF]);
        s_tx_tail++;
    }
    uart_puts(UART_ID, s);
}
