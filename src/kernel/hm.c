#include "kernel/hm.h"
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "kernel/inject.h"

static hm_record_t s_queue[HM_QUEUE_LEN];
static volatile uint32_t s_head, s_tail; /* head: yazma, tail: okuma */
static volatile uint32_t s_total, s_lost;
static volatile uint8_t s_pending_act[APEX_MAX_PARTITIONS + 1]; /* en agir eylem */
static volatile uint64_t s_pending_t[APEX_MAX_PARTITIONS + 1];

static const char *const k_event_names[APEX_HM_EVENT_COUNT] = {
    "TIME_OVERRUN", "MEM_VIOLATION", "PORT_UNAUTH", "I2C_ERROR", "SD_MISSING", "SENSOR_MISSING",
    "SD_ERROR",
};
static const char *const k_action_names[] = {"LOG", "RESTART", "STOP"};

const char *hm_event_name(uint8_t ev)
{
    return ev < APEX_HM_EVENT_COUNT ? k_event_names[ev] : "UNKNOWN";
}

const char *hm_action_name(uint8_t act)
{
    return act <= HM_ACT_STOP ? k_action_names[act] : "?";
}

void hm_report(hm_event_t ev, uint8_t partition, uint32_t detail)
{
    uint32_t irq = save_and_disable_interrupts();
    s_total++;
    /* Eylem kuyruktan bagimsiz kaydedilir: kuyruk dolu olsa da uygulanir */
    uint8_t act = (uint8_t)(ev < APEX_HM_EVENT_COUNT ? g_config.hm_action[ev] : HM_ACT_LOG);
    if (partition <= APEX_MAX_PARTITIONS && act > s_pending_act[partition])
    {
        s_pending_act[partition] = act;
        s_pending_t[partition] = time_us_64();
    }
    if (s_head - s_tail >= HM_QUEUE_LEN)
    {
        s_lost++; /* A6.3: yeni olay atilir */
    }
    else
    {
        hm_record_t *r = &s_queue[s_head % HM_QUEUE_LEN];
        r->tick_us = time_us_64();
        r->partition = partition;
        r->event = (uint8_t)ev;
        r->action = (uint8_t)(ev < APEX_HM_EVENT_COUNT ? g_config.hm_action[ev] : HM_ACT_LOG);
        r->detail = detail;
        r->seq = inject_take_seq(partition); /* FR-4.7.9 */
        s_head++;
    }
    restore_interrupts(irq);
}

hm_action_t hm_take_action(uint8_t partition, uint64_t *t_us)
{
    if (partition > APEX_MAX_PARTITIONS)
        return HM_ACT_LOG;
    uint32_t irq = save_and_disable_interrupts();
    hm_action_t a = (hm_action_t)s_pending_act[partition];
    *t_us = s_pending_t[partition];
    s_pending_act[partition] = HM_ACT_LOG;
    restore_interrupts(irq);
    return a;
}

bool hm_pop(hm_record_t *out)
{
    uint32_t irq = save_and_disable_interrupts();
    bool ok = s_tail != s_head;
    if (ok)
    {
        *out = s_queue[s_tail % HM_QUEUE_LEN];
        s_tail++;
    }
    restore_interrupts(irq);
    return ok;
}

uint32_t hm_total_events(void) { return s_total; }
uint32_t hm_lost_events(void) { return s_lost; }
