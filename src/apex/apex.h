#ifndef APEX_H
#define APEX_H

/* Mini APEX arayuzu: partition uygulamalarinin cekirdekle konustugu TEK yol.
 *
 * Her cagri bir SVC (numara >= 0x80) ile ayricalikli cekirdege gecer; cekirdek
 * cagiranin partition kimligini kendisi belirler, port yetkisini ve tampon
 * adreslerini (yalniz cagiranin bellek bolgesi / FLASH) denetler.
 * Cagrilar bloklamaz; periodic_wait disinda hepsi hemen doner. */

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
    APEX_OK = 0,
    APEX_ERR_FULL = 1,    /* queuing: kuyruk dolu, mesaj yazilmadi */
    APEX_ERR_EMPTY = 2,   /* mesaj yok */
    APEX_ERR_LEN = 3,     /* uzunluk 0, max_msg'den buyuk ya da alici tampon kucuk */
    APEX_ERR_UNAUTH = 4,  /* bu partition bu porta yetkili degil (HM'ye bildirilir) */
    APEX_ERR_STALE = 5,   /* sampling: veri kopyalandi ama yenileme suresi gecmis */
    APEX_ERR_PARAM = 6,   /* gecersiz port/tur/adres */
    APEX_ERR_NO_PORT = 7, /* ada gore port bulunamadi */
} apex_ret_t;

typedef uint8_t apex_port_t;

/* HM olay kodlari (kernel/config.h hm_event_t ile ayni) */
enum
{
    APEX_EV_TIME_OVERRUN = 0,
    APEX_EV_MEM_VIOLATION,
    APEX_EV_PORT_UNAUTH,
    APEX_EV_I2C_ERROR,
    APEX_EV_SD_MISSING,
    APEX_EV_SENSOR_MISSING,
    APEX_EV_SD_ERROR,
};

/* Partition: bu periyodun isi bitti, sonraki periyot basina kadar bekle. */
void apex_periodic_wait(void);

/* Acilistan beri mikrosaniye. */
uint64_t apex_get_time(void);

/* Cagiranin partition kimligi (1..4). */
uint8_t apex_partition_id(void);

/* Port adini (system.json) kimlige cevirir. */
apex_ret_t apex_get_port(const char *name, apex_port_t *port);

apex_ret_t apex_write_sampling(apex_port_t port, const void *msg, uint16_t len);
/* len: okunan uzunluk. Donus APEX_OK (taze) veya APEX_ERR_STALE (eski). */
apex_ret_t apex_read_sampling(apex_port_t port, void *buf, uint16_t cap, uint16_t *len);

apex_ret_t apex_send_queuing(apex_port_t port, const void *msg, uint16_t len);
apex_ret_t apex_receive_queuing(apex_port_t port, void *buf, uint16_t cap, uint16_t *len);

/* Uygulama hatasini Health Monitor'e bildirir (FR-4.6.1). */
void apex_report_error(uint8_t event, uint32_t detail);

#endif
