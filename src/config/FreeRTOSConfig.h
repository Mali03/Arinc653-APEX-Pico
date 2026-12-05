#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* RP2350 (Cortex-M33) + Raspberry Pi FreeRTOS portu (RP2350_ARM_NTZ).
 * Ilgili isterler: K-01, K-03 / FR-4.2.12 (yalniz cekirdek 0), NFR-E-04 (statik ayirma). */

/* ---- Portun zorunlu kildigi ayarlar (port README) ---- */
#define configENABLE_MPU                        0   /* MPU'yu FreeRTOS degil APEX yonetir (K-04) */
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
#define configENABLE_FPU                        1
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16

/* ---- Cekirdek ve zamanlama ---- */
#define configNUMBER_OF_CORES                   1   /* partition'lar yalniz cekirdek 0'da */
#define configTICK_CORE                         0
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  0   /* ayni oncelikte time-slice yok: pencereleri scheduler belirler */
#define configTICK_RATE_HZ                      1000
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                256
#define configMAX_TASK_NAME_LEN                 16
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0

/* ---- Bellek: yalniz statik ayirma (NFR-E-04) ---- */
#define configSUPPORT_STATIC_ALLOCATION         1
#define configSUPPORT_DYNAMIC_ALLOCATION        0
#define configKERNEL_PROVIDED_STATIC_MEMORY     1

/* ---- Kancalar ---- */
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configUSE_MALLOC_FAILED_HOOK            0
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0

/* ---- Senkronizasyon nesneleri ---- */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_TASK_NOTIFICATIONS            1
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0

/* ---- Yazilim zamanlayicilari ---- */
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               ( configMAX_PRIORITIES - 2 )
#define configTIMER_QUEUE_LENGTH                8
#define configTIMER_TASK_STACK_DEPTH            512

/* ---- Pico SDK uyumu ---- */
#define configSUPPORT_PICO_SYNC_INTEROP         1
#define configSUPPORT_PICO_TIME_INTEROP         1

/* ---- Tani ---- */
#define configUSE_TRACE_FACILITY                1
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

#include <assert.h>
#define configASSERT( x )                       assert( x )

/* ---- API secimi ---- */
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 1
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xTaskResumeFromISR              1

/* APEX: gorev gecisinde MPU bolgeleri ve CONTROL.nPRIV (kernel/mpu.c, FR-4.3.1) */
#if !defined(__ASSEMBLER__)
void apex_on_task_switched_in(void);
#endif
#define traceTASK_SWITCHED_IN() apex_on_task_switched_in()

#endif /* FREERTOS_CONFIG_H */
