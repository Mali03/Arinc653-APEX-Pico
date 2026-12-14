/* Partition kimligi -> uygulama (indeks = id-1). Uygulamalar init/main
 * fonksiyon ciftidir; init ayricalikli (acilis/yeniden baslatma), main APEX ile. */
#include "partitions/common.h"

void p1_init(void), p1_main(void), p2_main(void), p3_main(void), p4_init(void), p4_main(void);

const partition_app_t g_partition_apps[APEX_MAX_PARTITIONS] = {
    {p1_init, p1_main}, /* P1_SENSOR */
    {NULL, p2_main},    /* P2_PROC */
    {NULL, p3_main},    /* P3_COMM */
    {p4_init, p4_main}, /* P4_LOGGER */
};
