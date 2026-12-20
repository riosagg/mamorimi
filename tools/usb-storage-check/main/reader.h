#pragma once
#include <stdbool.h>
#include <stdint.h>

bool prepare_storage_reader(void);
bool read_storage_region(void *dest, uint32_t address, uint32_t size);
