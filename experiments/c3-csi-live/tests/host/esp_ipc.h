#pragma once
#include "mock.h"

esp_err_t esp_ipc_call_blocking(uint32_t core, void (*callback)(void *), void *arg);
