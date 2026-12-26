#ifndef APEX_KERNEL_CONFIG_H
#define APEX_KERNEL_CONFIG_H

/* Statik yapilandirmanin calisma zamani gorunumu (FR-4.1).
 * Kaynak: config/system.json -> tools/validate_config.py -> config_gen.c (blob + CRC-32).
 * Blob bicimi validate_config.py basindaki aciklamayla birebir aynidir. */

#include <stdbool.h>
#include <stdint.h>

#define APEX_MAX_PARTITIONS 4
#define APEX_MAX_WINDOWS 64
#define APEX_MAX_PORTS 16
#define APEX_NAME_LEN 16
#define APEX_HM_EVENT_COUNT 7

/* Cevre birimi bitleri (validate_config.py PERIPHERALS ile ayni) */
enum
{
    APEX_PERIPH_I2C0 = 1u << 0,
    APEX_PERIPH_I2C1 = 1u << 1,
    APEX_PERIPH_SPI0 = 1u << 2,
    APEX_PERIPH_SPI1 = 1u << 3,
    APEX_PERIPH_UART0 = 1u << 4,
    APEX_PERIPH_UART1 = 1u << 5,
    APEX_PERIPH_SIO = 1u << 6,
    APEX_PERIPH_TIMER0 = 1u << 7,
};

typedef enum
{
    APEX_PORT_SAMPLING = 0,
    APEX_PORT_QUEUING = 1,
} apex_port_type_t;

typedef enum
{
    HM_EV_TIME_OVERRUN = 0,
    HM_EV_MEM_VIOLATION,
    HM_EV_PORT_UNAUTH,
    HM_EV_I2C_ERROR,
    HM_EV_SD_MISSING,
    HM_EV_SENSOR_MISSING,
    HM_EV_SD_ERROR,
} hm_event_t;

typedef enum
{
    HM_ACT_LOG = 0,
    HM_ACT_RESTART,
    HM_ACT_STOP,
} hm_action_t;

typedef struct
{
    uint8_t id; /* 1..4 */
    uint16_t periph_mask;
    char name[APEX_NAME_LEN + 1];
    uint32_t stack_bytes;
    uint32_t mem_base;
    uint32_t mem_size;
    uint16_t period_ms; /* is bu sure icinde bitmeli; aksi halde TIME_OVERRUN */
    bool privileged;    /* MPU ile kisitlanmaz (K-04, gerekceli) */
} apex_cfg_partition_t;

typedef struct
{
    uint8_t partition; /* 1..4 */
    uint16_t offset_ms;
    uint16_t duration_ms;
} apex_cfg_window_t;

typedef struct
{
    char name[APEX_NAME_LEN + 1];
    apex_port_type_t type;
    uint8_t src;      /* 0 = cekirdek, 1..4 = partition */
    uint8_t dst_mask; /* bit (id-1) */
    uint16_t max_msg;
    uint16_t depth;
    uint16_t refresh_ms;
} apex_cfg_port_t;

typedef struct
{
    uint16_t major_ms;
    uint16_t minor_ms;
    uint8_t n_partitions;
    uint8_t n_windows; /* zaman sirasina gore */
    uint8_t n_ports;
    apex_cfg_partition_t partitions[APEX_MAX_PARTITIONS];
    apex_cfg_window_t windows[APEX_MAX_WINDOWS];
    apex_cfg_port_t ports[APEX_MAX_PORTS];
    hm_action_t hm_action[APEX_HM_EVENT_COUNT];
    uint32_t crc;
} apex_config_t;

typedef enum
{
    APEX_CFG_OK = 0,
    APEX_CFG_ERR_CRC,     /* FR-4.1.11 */
    APEX_CFG_ERR_FORMAT,  /* blob basligi / boyut tutarsiz */
    APEX_CFG_ERR_LIMITS,  /* derleme zamani sinirlarini asiyor */
} apex_cfg_status_t;

/* Blob'u dogrular (CRC-32) ve g_config'e acar. */
apex_cfg_status_t config_load(void);

/* config_load() basariliysa gecerli. */
extern apex_config_t g_config;

/* Kimligi verilen partition'in yapilandirmasi (yoksa NULL). */
const apex_cfg_partition_t *config_partition(uint8_t id);

/* IEEE 802.3 CRC-32 (zlib ile ayni). */
uint32_t config_crc32(const uint8_t *data, uint32_t len);

#endif
