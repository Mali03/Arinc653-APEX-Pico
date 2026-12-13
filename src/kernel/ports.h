#ifndef APEX_PORTS_H
#define APEX_PORTS_H

/* Partition'lar arasi iletisim portlari (FR-4.4). Tamponlar cekirdek
 * bellegindedir; kopyalamayi cekirdek yapar. caller: 0 = cekirdek, 1..4 partition. */

#include <stdbool.h>
#include <stdint.h>
#include "apex/apex.h"

#define PORT_POOL_BYTES 8192 /* tools/validate_config.py PORT_POOL_BYTES ile ayni */

void ports_init(void);

apex_ret_t ports_lookup(const char *name, apex_port_t *id);
apex_ret_t ports_write_sampling(uint8_t caller, apex_port_t id, const void *msg, uint16_t len);
apex_ret_t ports_read_sampling(uint8_t caller, apex_port_t id, void *buf, uint16_t cap, uint16_t *len);
apex_ret_t ports_send(uint8_t caller, apex_port_t id, const void *msg, uint16_t len);
apex_ret_t ports_receive(uint8_t caller, apex_port_t id, void *buf, uint16_t cap, uint16_t *len);

/* Portun en buyuk mesaj boyu (0 = gecersiz port). */
uint16_t ports_max_msg(apex_port_t id);

/* FR-4.4.13: >= 64 baytlik mesajda en uzun port islemi (us). */
uint32_t ports_max_op_us_64(void);

/* Konsol 'ports' raporu. */
void ports_print_report(void);

#endif
