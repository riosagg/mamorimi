#pragma once
#include "mock.h"

// Single-threaded host diagnostics. Reject nested locks and unpaired exits.
#include <assert.h>
typedef bool portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED false
static inline void portENTER_CRITICAL(portMUX_TYPE *lock) { assert(!*lock); *lock = true; }
static inline void portEXIT_CRITICAL(portMUX_TYPE *lock) { assert(*lock); *lock = false; }
