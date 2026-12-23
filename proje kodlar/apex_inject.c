/* Hata enjeksiyonu: partition baglaminda, YETKISIZ modda calisir (FR-4.7).
 * Her tur gercek bir hatayi tetikler; yakalama cekirdek/HM'nin isidir. */
#ifdef APEX_TEST_BUILD
#include "apex/apex.h"

/* Not: bu dosyada statik degisken yok; cekirdek bellegine dusup istenmeyen
 * bir ihlal uretirdi. Her sey partition stack inde. */
/* Her cerceve bir oncekinin tamponuna yazar: tampon adresi kacar, derleyici
 * ozyinelemeyi donguye ceviremez ve stack gercekten tukenir (PSPLIM). */
static void __attribute__((noinline)) blow_stack(volatile uint8_t *prev, uint32_t depth)
{
    volatile uint8_t pad[256];
    pad[0] = (uint8_t)depth;
    if (depth < 1000000u)
        blow_stack(pad, depth + 1);
    prev[0] = pad[0];
}

void apex_inject_run(uint32_t type, uint32_t arg)
{
    switch (type)
    {
    case 1: /* cekirdek RAM'ine yazma */
        *(volatile uint32_t *)arg = 0xDEADBEEFu;
        break;
    case 2: /* baska partition'in bolgesini okuma */
    {
        volatile uint32_t v = *(volatile uint32_t *)arg;
        (void)v;
    }
        break;
    case 3: /* XN olan kendi stack'inden kod calistirma */
    {
        volatile uint16_t code[2] = {0x4770, 0x4770}; /* bx lr */
        void (*fn)(void) = (void (*)(void))((uintptr_t)code | 1u);
        fn();
        break;
    }
    case 4:
    {
        volatile uint8_t root[4];
        blow_stack(root, 0);
        break;
    }
        break;
    case 5: /* periyodu asan yogun dongu */
    {
        uint64_t until = apex_get_time() + arg;
        while (apex_get_time() < until)
            ;
        break;
    }
    case 6: /* yetkisiz porta yazma */
    {
        uint8_t msg[4] = {0};
        (void)apex_send_queuing((apex_port_t)arg, msg, sizeof msg);
        break;
    }
    default:
        break;
    }
}
#endif
