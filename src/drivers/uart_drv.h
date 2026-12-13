#ifndef UART_DRV_H
#define UART_DRV_H

/* Bloklamayan UART0 surucusu (FR-4.5.8). UART0'in sahibi P3'tur.
 *
 * TX: halka tampon P3'un bellek bolgesindedir; UART kesmesi tamponu bosaltir.
 * Yazan taraf kesmeleri kapatmaz (yetkisiz modda CPSID etkisizdir): bunun
 * yerine UART'in TX kesme maskesini (IMSC.TXIM) atomik takma adla kapatip
 * acar, boylece tek ureticili tampon kesmeyle yarismaz.
 * RX: cekirdek kesmesi cekirdek tamponuna yazar, konsol gorevi okur.
 *
 * Acilista (zaman tablosu baslamadan) printf de bu surucuden gecer. */

#include <stdbool.h>
#include <stdint.h>

#define UART_DRV_TX_BUF 4096
#define UART_DRV_RX_BUF 128

void uart_drv_init(void);

/* Bloklamaz; sigan bayt sayisini dondurur, sigmayanlar atilir ve sayilir. */
uint32_t uart_drv_write(const char *buf, uint32_t len);

uint32_t uart_drv_dropped(void);
uint32_t uart_drv_pending(void);

/* RX tamponundan bir karakter; yoksa -1 (cekirdek konsolu). */
int uart_drv_getc(void);

/* Kesmeler kapaliyken (guvenli durum, hata isleyici) dogrudan yazar. */
void uart_drv_panic_puts(const char *s);

/* Tampon bosalana kadar bekler (acilis; P3 bolgesi sifirlanmadan once). */
void uart_drv_flush_blocking(void);

#endif
