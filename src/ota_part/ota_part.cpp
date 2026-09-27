#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" void app_main(void)
{
	unsigned long counter = 0;
	while (true) {
		printf("[OTA_PART] Counter: %lu\r\n", counter++);
		vTaskDelay(pdMS_TO_TICKS(1000));
	}
}
