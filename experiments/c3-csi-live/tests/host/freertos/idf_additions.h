#pragma once
#include "mock.h"

typedef uint64_t configRUN_TIME_COUNTER_TYPE;
int xPortGetCoreID(void);
uint64_t ulTaskGetIdleRunTimeCounterForCore(int core);
