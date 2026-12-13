#include "drivers/uart_drv.h"
#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "hardware/uart.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "kernel/partition.h"

#define UART_ID uart0
#define UART_IRQ UART0_IRQ
#define PIN_TX 0
#define PIN_RX 1
#define BAUD 115200

/* TX durumu P3'un bolgesinde (yetkisiz P3 yazabilsin) */
static char s_tx[UART_DRV_TX_BUF] PARTITION_BSS(3);
static volatile uint32_t s_tx_head PARTITION_BSS(3); /* yazan: P3 (veya acilista cekirdek) */
static volatile uint32_t s_tx_tail PARTITION_BSS(3); /* yazan: TX kesmesi (TXIM kapaliyken P3) */
static volatile uint32_t s_dropped PARTITION_BSS(3);

static char s_rx[UART_DRV_RX_BUF];
static volatile uint32_t s_rx_head, s_rx_tail;

static inline void txim_on(void) { hw_set_bits(&uart_get_hw(UART_ID)->imsc, UART_UARTIMSC_TXIM_BITS); }
static inline void txim_off(void) { hw_clear_bits(&uart_get_hw(UART_ID)->imsc, UART_UARTIMSC_TXIM_BITS); }
static inline bool txim_is_on(void) { return uart_get_hw(UART_ID)->imsc & UART_UARTIMSC_TXIM_BITS; }

/* FIFO'yu doldurur. Cagiran: ya TX kesmesi ya da TXIM'i kapatmis uretici. */
static void tx_fill(void)
{
    while (s_tx_tail != s_tx_head && uart_is_writable(UART_ID))
    {
        uart_get_hw(UART_ID)->dr = (uint8_t)s_tx[s_tx_tail % UART_DRV_TX_BUF];
        s_tx_tail++;
    }
}

static void uart_irq_handler(void)
{
    while (uart_is_readable(UART_ID))
    {
        char c = (char)uart_get_hw(UART_ID)->dr;
        if (s_rx_head - s_rx_tail < UART_DRV_RX_BUF)
            s_rx[s_rx_head++ % UART_DRV_RX_BUF] = c;
    }
    if (txim_is_on())
    {
        tx_fill();
        if (s_tx_tail == s_tx_head)
            txim_off();
    }
}

uint32_t uart_drv_write(const char *buf, uint32_t len)
{
    uint32_t n = 0;
    txim_off(); /* kesme artik tampona dokunmaz */
    while (n < len && s_tx_head - s_tx_tail < UART_DRV_TX_BUF)
    {
        s_tx[s_tx_head % UART_DRV_TX_BUF] = buf[n++];
        s_tx_head++;
    }
    s_dropped += len - n;
    tx_fill(); /* PL011 TX kesmesi esik gecisinde gelir: FIFO'yu biz baslatiriz */
    if (s_tx_tail != s_tx_head)
        txim_on();
    return n;
}

static void drv_out_chars(const char *buf, int len) { (void)uart_drv_write(buf, (uint32_t)len); }

static stdio_driver_t s_driver = {
    .out_chars = drv_out_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = false, /* satirlar zaten \r\n ile bitiyor */
#endif
};

void uart_drv_init(void)
{
    /* .p3.bss crt0 tarafindan sifirlanmaz (partition_mem_reset daha sonra calisir) */
    s_tx_head = s_tx_tail = s_dropped = 0;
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
    txim_off();
    while (s_tx_tail != s_tx_head)
    {
        uart_putc_raw(UART_ID, s_tx[s_tx_tail % UART_DRV_TX_BUF]);
        s_tx_tail++;
    }
    uart_puts(UART_ID, s);
}

void uart_drv_flush_blocking(void)
{
    while (uart_drv_pending())
        tight_loop_contents();
    uart_tx_wait_blocking(UART_ID);
}
