#ifndef APEX_KSVC_H
#define APEX_KSVC_H

/* SVC trampolini: FreeRTOS SVC'leri (< 0x80) portun isleyicisine, APEX
 * SVC'leri (>= 0x80) svc_dispatch'e gider. Zamanlayici calistiktan sonra
 * (FreeRTOS kendi isleyicisini kurduktan sonra) cagrilir. */
void svc_install(void);

#endif
