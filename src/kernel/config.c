#include "kernel/config.h"
#include <string.h>

extern const uint32_t g_apex_config_len;
extern const uint32_t g_apex_config_crc;
extern const uint8_t g_apex_config_blob[];

apex_config_t g_config;

#define HDR_SIZE 16u
#define PART_SIZE 36u
#define WIN_SIZE 8u
#define PORT_SIZE 28u
#define HM_SIZE 4u

uint32_t config_crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void rdname(char *dst, const uint8_t *src)
{
    memcpy(dst, src, APEX_NAME_LEN);
    dst[APEX_NAME_LEN] = '\0';
}

apex_cfg_status_t config_load(void)
{
    const uint8_t *b = g_apex_config_blob;
    const uint32_t len = g_apex_config_len;

    /* FR-4.1.11: once butunluk, sonra icerik */
    if (config_crc32(b, len) != g_apex_config_crc)
        return APEX_CFG_ERR_CRC;

    if (len < HDR_SIZE || memcmp(b, "APX1", 4) != 0 || rd16(b + 4) != 3)
        return APEX_CFG_ERR_FORMAT;

    uint8_t np = b[6], nw = b[7], npo = b[8], nhm = b[9];
    if (np == 0 || np > APEX_MAX_PARTITIONS || nw > APEX_MAX_WINDOWS ||
        npo > APEX_MAX_PORTS || nhm > APEX_HM_EVENT_COUNT)
        return APEX_CFG_ERR_LIMITS;
    if (len != HDR_SIZE + np * PART_SIZE + nw * WIN_SIZE + npo * PORT_SIZE + nhm * HM_SIZE)
        return APEX_CFG_ERR_FORMAT;

    memset(&g_config, 0, sizeof g_config);
    g_config.major_ms = rd16(b + 12);
    g_config.minor_ms = rd16(b + 14);
    g_config.n_partitions = np;
    g_config.n_windows = nw;
    g_config.n_ports = npo;
    g_config.crc = g_apex_config_crc;

    const uint8_t *p = b + HDR_SIZE;
    for (uint8_t i = 0; i < np; i++, p += PART_SIZE)
    {
        apex_cfg_partition_t *c = &g_config.partitions[i];
        c->id = p[0];
        c->privileged = (p[1] & 1u) != 0;
        c->periph_mask = rd16(p + 2);
        rdname(c->name, p + 4);
        c->stack_bytes = rd32(p + 20);
        c->mem_base = rd32(p + 24);
        c->mem_size = rd32(p + 28);
        c->period_ms = rd16(p + 32);
    }
    for (uint8_t i = 0; i < nw; i++, p += WIN_SIZE)
    {
        g_config.windows[i].partition = p[0];
        g_config.windows[i].offset_ms = rd16(p + 2);
        g_config.windows[i].duration_ms = rd16(p + 4);
    }
    for (uint8_t i = 0; i < npo; i++, p += PORT_SIZE)
    {
        apex_cfg_port_t *c = &g_config.ports[i];
        rdname(c->name, p);
        c->type = (apex_port_type_t)p[16];
        c->src = p[17];
        c->dst_mask = p[18];
        c->max_msg = rd16(p + 20);
        c->depth = rd16(p + 22);
        c->refresh_ms = rd16(p + 24);
    }
    for (uint8_t i = 0; i < APEX_HM_EVENT_COUNT; i++)
        g_config.hm_action[i] = HM_ACT_LOG;
    for (uint8_t i = 0; i < nhm; i++, p += HM_SIZE)
        if (p[0] < APEX_HM_EVENT_COUNT)
            g_config.hm_action[p[0]] = (hm_action_t)p[1];

    return APEX_CFG_OK;
}

const apex_cfg_partition_t *config_partition(uint8_t id)
{
    for (uint8_t i = 0; i < g_config.n_partitions; i++)
        if (g_config.partitions[i].id == id)
            return &g_config.partitions[i];
    return 0;
}
