#pragma once
#include "freertos/FreeRTOS.h"
typedef uint32_t UBaseType_t;
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(void *task);
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name,
                                   uint32_t stack, void *arg,
                                   UBaseType_t prio, void **handle, int core);
