#ifndef APEX_INJECT_H
#define APEX_INJECT_H

/* Hata enjeksiyonu (FR-4.7). Yalniz APEX_TEST_BUILD derlemesinde etkin.
 * Konsol "inj <tur> <P1-P4>" bekleyen enjeksiyonu kaydeder; hedef partition
 * bir sonraki periodic_wait donusunde onu KENDI baglaminda (yetkisiz) uygular.
 * Her enjeksiyonun sira numarasi, olusan HM olayina eklenir (FR-4.7.9). */

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
    INJ_NONE = 0,
    INJ_MEM_WRITE_KERNEL = 1, /* cekirdek RAM'ine yazma -> MEM_VIOLATION */
    INJ_MEM_READ_OTHER = 2,   /* baska partition'in RAM'ini okuma -> MEM_VIOLATION */
    INJ_EXEC_XN = 3,          /* XN RAM'den kod calistirma -> MEM_VIOLATION */
    INJ_STACK_OVERFLOW = 4,   /* stack tasmasi -> MEM_VIOLATION (PSPLIM) */
    INJ_TIME_OVERRUN = 5,     /* periyodu asan yogun dongu -> TIME_OVERRUN */
    INJ_PORT_UNAUTH = 6,      /* yetkisiz porta yazma -> PORT_UNAUTH */
    INJ_COUNT
} inject_type_t;

/* Konsoldan: sonuc metnini dondurur (NULL = kabul edildi). */
const char *inject_request(uint8_t type, uint8_t partition, uint32_t *seq_out);

/* SVC: partition'in bekleyen enjeksiyonunu alir (yoksa INJ_NONE). */
uint8_t inject_fetch(uint8_t partition);

/* HM: partition'da etkin enjeksiyonun sira numarasi (0 = yok); okununca temizlenir. */
uint32_t inject_take_seq(uint8_t partition);

const char *inject_type_name(uint8_t type);

#endif
