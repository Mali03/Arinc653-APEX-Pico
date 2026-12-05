#ifndef APEX_SVC_H
#define APEX_SVC_H

/* APEX SVC numaralari. FreeRTOS portu 100-105 kullanir; >= 0x80 APEX'indir. */
#define APEX_SVC_BASE 0x80
#define APEX_SVC_PERIODIC_WAIT 0x80
#define APEX_SVC_GET_TIME 0x81
#define APEX_SVC_PARTITION_ID 0x82
#define APEX_SVC_GET_PORT 0x83
#define APEX_SVC_WRITE_SAMPLING 0x84
#define APEX_SVC_READ_SAMPLING 0x85
#define APEX_SVC_SEND_QUEUING 0x86
#define APEX_SVC_RECEIVE_QUEUING 0x87
#define APEX_SVC_REPORT_ERROR 0x88
#define APEX_SVC_INJECT_POLL 0x89 /* yalniz APEX_TEST_BUILD */
#define APEX_SVC_INIT_DONE 0x8A   /* yeniden baslatma: init bitti, yetkisiz moda gec */

#endif
