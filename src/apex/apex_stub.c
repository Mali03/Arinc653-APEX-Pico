/* APEX kullanici tarafi: her fonksiyon tek bir SVC'dir. Argumanlar r0-r3'te
 * gider, donus degeri cekirdegin yigindaki r0'a (64 bit icin r0:r1) yazdigi
 * degerdir. Bu dosya partition kodu ile birlikte yetkisiz modda calisir. */

#include "apex/apex.h"
#include "apex/apex_svc.h"

#define STR_(x) #x
#define STR(x) STR_(x)


#define DEFINE_SVC(name, NUM)                                                                \
    static inline __attribute__((always_inline)) uint32_t name(uint32_t a, uint32_t b,         \
                                                               uint32_t c, uint32_t d)         \
    {                                                                                          \
        register uint32_t r0 __asm__("r0") = a;                                                \
        register uint32_t r1 __asm__("r1") = b;                                                \
        register uint32_t r2 __asm__("r2") = c;                                                \
        register uint32_t r3 __asm__("r3") = d;                                                \
        __asm__ volatile("svc " STR(NUM) : "+r"(r0), "+r"(r1) : "r"(r2), "r"(r3) : "memory");  \
        return r0;                                                                             \
    }

DEFINE_SVC(svc_wait, APEX_SVC_PERIODIC_WAIT)
DEFINE_SVC(svc_pid, APEX_SVC_PARTITION_ID)
DEFINE_SVC(svc_get_port, APEX_SVC_GET_PORT)
DEFINE_SVC(svc_write_sampling, APEX_SVC_WRITE_SAMPLING)
DEFINE_SVC(svc_read_sampling, APEX_SVC_READ_SAMPLING)
DEFINE_SVC(svc_send_queuing, APEX_SVC_SEND_QUEUING)
DEFINE_SVC(svc_receive_queuing, APEX_SVC_RECEIVE_QUEUING)
DEFINE_SVC(svc_report_error, APEX_SVC_REPORT_ERROR)

#ifdef APEX_TEST_BUILD
void apex_inject_run(uint32_t type, uint32_t arg); /* apex_inject.c */

static void inject_poll(void)
{
    register uint32_t r0 __asm__("r0") = 0;
    register uint32_t r1 __asm__("r1") = 0;
    __asm__ volatile("svc " STR(APEX_SVC_INJECT_POLL) : "+r"(r0), "+r"(r1) : : "memory");
    if (r0)
        apex_inject_run(r0, r1);
}
#endif

void apex_periodic_wait(void)
{
    (void)svc_wait(0, 0, 0, 0);
#ifdef APEX_TEST_BUILD
    inject_poll(); /* FR-4.7: enjeksiyon partition'in kendi baglaminda */
#endif
}

uint64_t apex_get_time(void)
{
    register uint32_t r0 __asm__("r0") = 0;
    register uint32_t r1 __asm__("r1") = 0;
    __asm__ volatile("svc " STR(APEX_SVC_GET_TIME) : "+r"(r0), "+r"(r1) : : "memory");
    return ((uint64_t)r1 << 32) | r0;
}

uint8_t apex_partition_id(void) { return (uint8_t)svc_pid(0, 0, 0, 0); }

apex_ret_t apex_get_port(const char *name, apex_port_t *port)
{
    return (apex_ret_t)svc_get_port((uint32_t)name, (uint32_t)port, 0, 0);
}

apex_ret_t apex_write_sampling(apex_port_t port, const void *msg, uint16_t len)
{
    return (apex_ret_t)svc_write_sampling(port, (uint32_t)msg, len, 0);
}

apex_ret_t apex_read_sampling(apex_port_t port, void *buf, uint16_t cap, uint16_t *len)
{
    return (apex_ret_t)svc_read_sampling(port, (uint32_t)buf, cap, (uint32_t)len);
}

apex_ret_t apex_send_queuing(apex_port_t port, const void *msg, uint16_t len)
{
    return (apex_ret_t)svc_send_queuing(port, (uint32_t)msg, len, 0);
}

apex_ret_t apex_receive_queuing(apex_port_t port, void *buf, uint16_t cap, uint16_t *len)
{
    return (apex_ret_t)svc_receive_queuing(port, (uint32_t)buf, cap, (uint32_t)len);
}

void apex_report_error(uint8_t event, uint32_t detail) { (void)svc_report_error(event, detail, 0, 0); }
