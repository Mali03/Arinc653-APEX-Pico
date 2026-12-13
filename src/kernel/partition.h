#ifndef APEX_PARTITION_H
#define APEX_PARTITION_H

#include <stdint.h>
#include "kernel/config.h"

/* Partition uygulama tanimi: init ayricalikli calisir (acilis ve yeniden
 * baslatma), main sonsuz donguyle apex_periodic_wait() cagirir. */
typedef struct
{
    void (*init)(void);
    void (*main)(void);
} partition_app_t;

typedef enum
{
    PS_DORMANT = 0, /* henuz baslatilmadi */
    PS_RUNNING,     /* penceresinde calisiyor */
    PS_WAITING,     /* isini bitirdi, sonraki penceresini bekliyor */
    PS_PREEMPTED,   /* pencere bitti ama isini bitirmemisti (FR-4.2.3) */
    PS_STOPPED,     /* HM tarafindan durduruldu */
    PS_DISABLED,    /* FR-4.6.7: kalici olarak devre disi */
} partition_state_t;

/* Partition'a ait statik degiskenler kendi bellek bolgesine yerlesir
 * (partitions_sections.ld: .pN.bss sifirlanir, .pN.data FLASH'tan yuklenir;
 * acilista ve yeniden baslatmada). */
#define PARTITION_BSS(n) __attribute__((section(".p" #n ".bss")))
#define PARTITION_DATA(n) __attribute__((section(".p" #n ".data")))

/* partitions/apps.c: kimlik 1..4 icin uygulamalar (indeks = id-1) */
extern const partition_app_t g_partition_apps[APEX_MAX_PARTITIONS];

#endif
