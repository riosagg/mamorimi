#pragma once
// Host build: the Telegram connection reuse is on, matching the firmware
// defaults. The code under test must include sdkconfig.h like the ESP build.
#ifndef CONFIG_CSI_LIVE_TELEGRAM_REUSE
#define CONFIG_CSI_LIVE_TELEGRAM_REUSE 1
#endif
