#ifndef SD_LOG_H
#define SD_LOG_H

#include <stdint.h>

typedef enum
{
    SD_LOG_OK = 0,
    SD_LOG_ERR_NOT_INIT,
    SD_LOG_ERR_MOUNT,
    SD_LOG_ERR_DIR,
    SD_LOG_ERR_OPEN,
    SD_LOG_ERR_WRITE,
    SD_LOG_ERR_SYNC
} sd_log_status_t;

typedef enum
{
    SD_LOG_LVL_INFO = 0,
    SD_LOG_LVL_WARN,
    SD_LOG_LVL_ERROR,
    SD_LOG_LVL_FATAL
} sd_log_level_t;

sd_log_status_t sd_log_init(void);

sd_log_status_t sd_log_write(const char *line);

sd_log_status_t sd_log_flush(void);

void sd_log_close(void);

uint32_t sd_log_boot_no(void);

/* Bekleyen ERROR kayitlari varsa tek f_sync yapar (P4 periyot sonunda). */
sd_log_status_t sd_log_sync_pending(void);

/* Bu acilista SD'ye yazilan ERROR seviyesindeki kayit sayisi. */
uint32_t sd_log_error_records(void);

sd_log_status_t sd_log_event(const char *partition,
                             const char *event,
                             sd_log_level_t level,
                             const char *action,
                             const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

/* Son basarisiz FatFs FRESULT kodu (0 = yok); acilis hatasinin tanisi icin */
int sd_log_last_fresult(void);

#endif