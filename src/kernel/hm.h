#ifndef APEX_HM_H
#define APEX_HM_H

/* Health Monitor (FR-4.6): hata olaylarini tek noktada toplar. */

#include <stdbool.h>
#include <stdint.h>
#include "kernel/config.h"

#define HM_QUEUE_LEN 16 /* FR-4.6.9 */

typedef struct
{
    uint64_t tick_us;  /* 1 us cozunurluk (FR-4.6.3) */
    uint8_t partition; /* 0 = cekirdek */
    uint8_t event;     /* hm_event_t */
    uint8_t action;    /* hm_action_t (uygulanan) */
    uint32_t detail;   /* olay ayrintisi (ör. hata adresi) */
    uint32_t seq;      /* enjeksiyon sira numarasi (0 = yok, FR-4.7.9) */
} hm_record_t;

/* Gorev veya kesme baglamindan cagrilabilir; kuyruk doluysa olay atilir
 * ve kayip olay sayaci artar (FR-4.6.9). */
void hm_report(hm_event_t ev, uint8_t partition, uint32_t detail);

/* Zamanlayici gorevi: partition icin bekleyen eylemi alir ve temizler
 * (HM_ACT_LOG = yok). *t_us: eylemi doguran olayin zamani. */
hm_action_t hm_take_action(uint8_t partition, uint64_t *t_us);

/* Kuyruktan bir kayit alir (konsol/kayit gorevi). */
bool hm_pop(hm_record_t *out);

uint32_t hm_total_events(void);
uint32_t hm_lost_events(void);

const char *hm_event_name(uint8_t ev);
const char *hm_action_name(uint8_t act);

#endif
