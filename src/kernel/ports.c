#include "kernel/klog.h"
#include "kernel/ports.h"
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "kernel/config.h"
#include "kernel/hm.h"
#include "kernel/safe_state.h"

typedef struct
{
    const apex_cfg_port_t *cfg;
    uint8_t *buf;   /* sampling: max_msg; queuing: depth * max_msg */
    uint16_t *lens; /* her yuva icin mesaj boyu */
    uint16_t head;  /* queuing: siradaki okunacak yuva */
    uint16_t count; /* queuing: dolu yuva; sampling: 0/1 */
    uint64_t ts_us; /* sampling: son yazma zamani */
    uint32_t ok_ops, full, unauth;
} port_rt_t;

static uint8_t s_pool[PORT_POOL_BYTES] __attribute__((aligned(4)));
static port_rt_t s_ports[APEX_MAX_PORTS];
static uint32_t s_max_op_us_64;

static uint32_t align4(uint32_t x) { return (x + 3u) & ~3u; }

void ports_init(void)
{
    uint32_t used = 0;
    for (uint8_t i = 0; i < g_config.n_ports; i++)
    {
        const apex_cfg_port_t *c = &g_config.ports[i];
        uint32_t slots = c->type == APEX_PORT_QUEUING ? c->depth : 1u;
        uint32_t need = align4(slots * c->max_msg) + align4(slots * sizeof(uint16_t));
        if (used + need > PORT_POOL_BYTES)
            safe_state_enter(SAFE_ERR_CONFIG_LIMITS, "port tamponlari havuza sigmiyor");
        s_ports[i] = (port_rt_t){.cfg = c, .buf = &s_pool[used]};
        s_ports[i].lens = (uint16_t *)&s_pool[used + align4(slots * c->max_msg)];
        used += need;
    }
}

static port_rt_t *get(apex_port_t id) { return id < g_config.n_ports ? &s_ports[id] : NULL; }

uint16_t ports_max_msg(apex_port_t id)
{
    port_rt_t *p = get(id);
    return p ? p->cfg->max_msg : 0;
}

static bool may_write(const port_rt_t *p, uint8_t caller) { return p->cfg->src == caller; }

static bool may_read(const port_rt_t *p, uint8_t caller)
{
    return caller >= 1 && caller <= APEX_MAX_PARTITIONS && (p->cfg->dst_mask & (1u << (caller - 1)));
}

static apex_ret_t unauthorized(port_rt_t *p, uint8_t caller, apex_port_t id)
{
    p->unauth++;
    hm_report(HM_EV_PORT_UNAUTH, caller, id); /* FR-4.4.x: yetkisiz erisim HM'ye */
    return APEX_ERR_UNAUTH;
}

static void note_time(uint16_t len, uint32_t t0)
{
    uint32_t dt = time_us_32() - t0;
    if (len >= 64 && dt > s_max_op_us_64)
        s_max_op_us_64 = dt;
}

apex_ret_t ports_lookup(const char *name, apex_port_t *id)
{
    for (uint8_t i = 0; i < g_config.n_ports; i++)
        if (strncmp(g_config.ports[i].name, name, APEX_NAME_LEN) == 0)
        {
            *id = i;
            return APEX_OK;
        }
    return APEX_ERR_NO_PORT;
}

apex_ret_t ports_write_sampling(uint8_t caller, apex_port_t id, const void *msg, uint16_t len)
{
    uint32_t t0 = time_us_32();
    port_rt_t *p = get(id);
    if (!p || p->cfg->type != APEX_PORT_SAMPLING)
        return APEX_ERR_PARAM;
    if (!may_write(p, caller))
        return unauthorized(p, caller, id);
    if (len == 0 || len > p->cfg->max_msg)
        return APEX_ERR_LEN;
    uint32_t irq = save_and_disable_interrupts();
    memcpy(p->buf, msg, len); /* son deger kalir (sampling) */
    p->lens[0] = len;
    p->count = 1;
    p->ts_us = time_us_64();
    p->ok_ops++;
    restore_interrupts(irq);
    note_time(len, t0);
    return APEX_OK;
}

apex_ret_t ports_read_sampling(uint8_t caller, apex_port_t id, void *buf, uint16_t cap, uint16_t *len)
{
    uint32_t t0 = time_us_32();
    port_rt_t *p = get(id);
    if (!p || p->cfg->type != APEX_PORT_SAMPLING)
        return APEX_ERR_PARAM;
    if (!may_read(p, caller))
        return unauthorized(p, caller, id);
    apex_ret_t r;
    uint16_t n = 0;
    uint32_t irq = save_and_disable_interrupts();
    if (!p->count)
        r = APEX_ERR_EMPTY;
    else if (p->lens[0] > cap)
        r = APEX_ERR_LEN;
    else
    {
        n = p->lens[0];
        memcpy(buf, p->buf, n);
        bool fresh = time_us_64() - p->ts_us <= (uint64_t)p->cfg->refresh_ms * 1000u;
        r = fresh ? APEX_OK : APEX_ERR_STALE;
        p->ok_ops++;
    }
    restore_interrupts(irq);
    *len = n;
    note_time(n, t0);
    return r;
}

apex_ret_t ports_send(uint8_t caller, apex_port_t id, const void *msg, uint16_t len)
{
    uint32_t t0 = time_us_32();
    port_rt_t *p = get(id);
    if (!p || p->cfg->type != APEX_PORT_QUEUING)
        return APEX_ERR_PARAM;
    if (!may_write(p, caller))
        return unauthorized(p, caller, id);
    if (len == 0 || len > p->cfg->max_msg)
        return APEX_ERR_LEN;
    apex_ret_t r = APEX_OK;
    uint32_t irq = save_and_disable_interrupts();
    if (p->count >= p->cfg->depth)
    {
        p->full++; /* mesaj yazilmaz, gonderen bilgilendirilir */
        r = APEX_ERR_FULL;
    }
    else
    {
        uint16_t slot = (uint16_t)((p->head + p->count) % p->cfg->depth);
        memcpy(p->buf + (uint32_t)slot * p->cfg->max_msg, msg, len);
        p->lens[slot] = len;
        p->count++;
        p->ok_ops++;
    }
    restore_interrupts(irq);
    note_time(len, t0);
    return r;
}

apex_ret_t ports_receive(uint8_t caller, apex_port_t id, void *buf, uint16_t cap, uint16_t *len)
{
    uint32_t t0 = time_us_32();
    port_rt_t *p = get(id);
    if (!p || p->cfg->type != APEX_PORT_QUEUING)
        return APEX_ERR_PARAM;
    if (!may_read(p, caller))
        return unauthorized(p, caller, id);
    apex_ret_t r = APEX_OK;
    uint16_t n = 0;
    uint32_t irq = save_and_disable_interrupts();
    if (!p->count)
        r = APEX_ERR_EMPTY;
    else if (p->lens[p->head] > cap)
        r = APEX_ERR_LEN; /* mesaj kuyrukta kalir */
    else
    {
        n = p->lens[p->head];
        memcpy(buf, p->buf + (uint32_t)p->head * p->cfg->max_msg, n);
        p->head = (uint16_t)((p->head + 1) % p->cfg->depth);
        p->count--;
        p->ok_ops++;
    }
    restore_interrupts(irq);
    *len = n;
    note_time(n, t0);
    return r;
}

uint32_t ports_max_op_us_64(void) { return s_max_op_us_64; }

void ports_print_report(void)
{
    kprintf("---- ports: >=64 B islem max=%lu us ----", (unsigned long)s_max_op_us_64);
    kprintf("port             tur  kaynak  dolu/derinlik  islem  dolu_hata  yetkisiz");
    for (uint8_t i = 0; i < g_config.n_ports; i++)
    {
        const port_rt_t *p = &s_ports[i];
        kprintf("%-16s %s  %6u  %5u/%-7u  %5lu  %9lu  %8lu", p->cfg->name,
               p->cfg->type == APEX_PORT_QUEUING ? "Q" : "S", p->cfg->src, p->count,
               p->cfg->type == APEX_PORT_QUEUING ? p->cfg->depth : 1u, (unsigned long)p->ok_ops,
               (unsigned long)p->full, (unsigned long)p->unauth);
    }
}
