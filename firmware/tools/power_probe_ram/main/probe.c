#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heap_memory_layout.h"
#include <stdio.h>

/* ESP-IDF 5.5.4 places pure-RAM rodata after its default heap start on P4.
 * Keep that image region out of the heap, including its startup tables. */
extern char _heap_start;
SOC_RESERVE_MEMORY_REGION((intptr_t)&_heap_start, 0x4ff60000, power_probe_image);
void app_main(void) {
    gpio_reset_pin(GPIO_NUM_26);
    gpio_set_direction(GPIO_NUM_26, GPIO_MODE_OUTPUT);
    printf("RAM-ONLY POWER TEST: no flash writes; GPIO26 blinks\n");
    unsigned count = 0;
    for (;;) {
        printf("RAM-ONLY POWER TEST heartbeat %u\n", count++);
        fflush(stdout);
        gpio_set_level(GPIO_NUM_26, 0);
        vTaskDelay(pdMS_TO_TICKS(500));
        gpio_set_level(GPIO_NUM_26, 1);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
