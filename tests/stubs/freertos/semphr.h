#pragma once
typedef int *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
void xSemaphoreTake(SemaphoreHandle_t s, int wait);
void xSemaphoreGive(SemaphoreHandle_t s);
