#ifndef APEX_KLOG_H
#define APEX_KLOG_H

/* Cekirdek mesajlari. Zaman tablosu baslamadan once dogrudan UART'a yazilir;
 * basladiktan sonra UART'in sahibi P3 oldugu icin CONSOLE portuna gonderilir
 * ve P3 tarafindan basilir. Port doluysa mesaj atilir ve sayilir. */

#include <stdint.h>

void klog_init(void);
void klog_set_running(void); /* zaman tablosu basladi */

/* "[zaman_ms] mesaj\r\n" */
void klog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Zaman damgasiz satir (raporlar); "\r\n" eklenir. */
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

uint32_t klog_dropped(void);

#endif
