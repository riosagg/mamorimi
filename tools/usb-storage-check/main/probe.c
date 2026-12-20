#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "shadow.h"
#include "reader.h"

void app_main(void)
{
    const char *result = prepare_storage_reader() ? storage_check_verdict() : "unreadable";
    // Emit only the compatibility verdict on the board's UART and USB consoles.
    for (;;) {
        printf("MAMORIMI_PREFLIGHT 1 %s\n", result);
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}
