#pragma once
#include <stdint.h>
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
typedef void (*TaskFunction_t)(void *);
int xTaskCreate(TaskFunction_t f, const char *name, uint32_t stack, void *arg, int prio, void *out);
void vTaskDelete(void *t);
void vTaskDelay(uint32_t ticks);
