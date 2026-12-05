#ifndef UART_DRV_H
#define UART_DRV_H

/* Bloklamayan UART0 surucusu (FR-4.5.8).
 * stdio surucusu olarak kaydolur: printf karakterleri TX halka tamponuna
 * yazar ve hemen doner, UART kesmesi tamponu bosaltir. Tampon doluysa
 * karakter atilir ve "tampon dolu" sayaci artar. RX de kesmeyle tamponlanir. */

#include <stdbool.h>
#include <stdint.h>

#define UART_DRV_TX_BUF 4096
#define UART_DRV_RX_BUF 128

void uart_drv_init(void);

/* Tampon doldugu icin atilan karakter sayisi. */
uint32_t uart_drv_dropped(void);

/* TX tamponunda bekleyen bayt sayisi. */
uint32_t uart_drv_pending(void);

/* RX tamponundan bir karakter; yoksa -1. */
int uart_drv_getc(void);

/* Kesmeler kapaliyken (guvenli durum, hata isleyici) dogrudan yazar. */
void uart_drv_panic_puts(const char *s);

#endif
