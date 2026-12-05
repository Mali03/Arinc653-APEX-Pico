#ifndef APEX_SAFE_STATE_H
#define APEX_SAFE_STATE_H

/* Guvenli durum (FR-4.1.12, NFR-E-02): hicbir partition calismaz,
 * hata kodu UART'a periyodik yazilir. Geri donulmez. */

typedef enum
{
    SAFE_ERR_CONFIG_CRC = 1,    /* FR-4.1.11/12: yapilandirma CRC-32 uyusmuyor */
    SAFE_ERR_CONFIG_FORMAT = 2, /* blob bicimi bozuk */
    SAFE_ERR_CONFIG_LIMITS = 3, /* blob derleme zamani sinirlarini asiyor */
    SAFE_ERR_SCHEDULER = 10,    /* NFR-E-02: zaman tablosu / zamanlayici kurtarilamaz hata */
    SAFE_ERR_HM = 11,           /* NFR-E-02: Health Monitor kurtarilamaz hata */
    SAFE_ERR_FAULT = 12,        /* partition'a atfedilemeyen donanim hatasi */
} safe_err_t;

void safe_state_enter(safe_err_t code, const char *reason) __attribute__((noreturn));

/* Acilista: onceki reset watchdog kaynakliysa nedenini yazar (NFR-E-03). */
void safe_state_report_last_reset(void);

#endif
