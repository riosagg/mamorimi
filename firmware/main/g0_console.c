// 対話コンソール（UART0 / USB Serial-JTAG）
//
// G0 の実測は「PC を繋いで 30 分回す」ことが中心になるため、
// 操作は最小限のコマンドに絞る。
//
//   h        ヘルプ
//   s        状態表示
//   rN       要求レートを N 件/秒へ変更（例: r25 / r50 / r100、即時反映）
//   c        CSI 取得の ON/OFF
//   p        CSV レポート出力の ON/OFF
//   t        TLS ハンドシェイク 1 回の計測
//   m        ヒープ最小値の計測開始／終了
//   v        タスク一覧とスタック余裕
//   i        G0 計測項目の要約（仕様 §15.1）
//   w        Wi-Fi 設定を暗号化保存して再起動
//
// 入力は ESP-IDF 標準の stdin（VFS）から読む。コンソールドライバを
// 二重にインストールしないため、UART を自前で開かない。

#include "g0.h"
#include "g0_traffic.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "sdkconfig.h"

static int console_getchar(void)
{
    for (;;) {
        const int c = getchar();
        if (c != EOF) {
            return c;
        }
        // 非ブロッキングのシリアル VFS は、入力待ちでも EOF を返す。
        clearerr(stdin);
        vTaskDelay(1);
    }
}

static size_t read_wifi_field(uint8_t *field, size_t capacity)
{
    size_t length = 0;
    bool discard = false;

    for (;;) {
        const int c = console_getchar();
        if (c == '\r' || c == '\n') {
            // CRLF の残りや空行は次の入力として扱わない。
            if (!discard && length == 0) {
                continue;
            }
            const size_t used = discard ? 0 : length;
            mbedtls_platform_zeroize(field + used, capacity - used);
            return used;
        }
        if (discard) {
            continue;
        }
        if (c == '\b' || c == 0x7f) {
            // UTF-8 の継続バイトもまとめて取り除く。
            while (length > 0) {
                const uint8_t removed = field[--length];
                field[length] = 0;
                if ((removed & 0xc0) != 0x80) {
                    break;
                }
            }
        } else if (c < ' ' || length == capacity) {
            discard = true;
        } else {
            field[length++] = (uint8_t)c;
        }
    }
}

void g0_console_read_wifi_config(wifi_config_t *config)
{
    puts("\nG0 Wi-Fi setup. Input is hidden. Press Enter after each value.");

    for (;;) {
        puts("SSID (2.4 GHz, 1-32 bytes):");
        fflush(stdout);
        if (read_wifi_field(config->sta.ssid, sizeof(config->sta.ssid)) != 0) {
            break;
        }
        puts("Invalid SSID.");
    }

    for (;;) {
        puts("WPA2 password (8-63 bytes or 64 hex digits):");
        fflush(stdout);
        const size_t length = read_wifi_field(config->sta.password, sizeof(config->sta.password));
        if (g0_wifi_password_valid(config->sta.password, length)) {
            return;
        }
        mbedtls_platform_zeroize(config->sta.password, sizeof(config->sta.password));
        puts("Invalid WPA2 password.");
    }
}

static void change_wifi_config(void)
{
    if (!g0_wifi_store_ready()) {
        puts("Encrypted Wi-Fi storage unavailable. Reboot to change RAM-only settings.");
        return;
    }

    wifi_config_t config = {0};
    g0_console_read_wifi_config(&config);
    const esp_err_t err = g0_wifi_store_save(&config);
    mbedtls_platform_zeroize(&config, sizeof(config));
    if (err != ESP_OK) {
        printf("Wi-Fi settings save failed (%s).\n", esp_err_to_name(err));
        return;
    }
    puts("Wi-Fi settings saved to encrypted NVS. Restarting.");
    fflush(stdout);
    esp_restart();
}

static void print_help(void)
{
    printf("\n"
           "  h : help\n"
           "  s : status\n"
           "  rN: set request rate to N/s (e.g. r25, r50, r100)\n"
           "  c : toggle CSI capture\n"
           "  p : toggle CSV report\n"
           "  t : one TLS handshake measurement\n"
           "  m : start/stop heap-minimum sampling\n"
           "  v : task list / stack high-water\n"
           "  i : G0 summary (spec 15.1)\n"
           "  w : save new Wi-Fi settings and restart\n"
           "\n");
}

static void print_status(void)
{
    wifi_ap_record_t ap = {0};
    const esp_err_t e = esp_wifi_sta_get_ap_info(&ap);

    printf("[status] uptime=%" PRIu32 "s csi=%d report=%d rate=%d\n",
           (uint32_t)(esp_timer_get_time() / 1000000),
           (int)csi_probe_running(),
           (int)report_enabled(),
           traffic_get_rate());

    if (e == ESP_OK) {
        printf("         bssid=%02x:%02x:%02x:%02x:%02x:%02x ch=%u rssi=%d\n",
               ap.bssid[0], ap.bssid[1], ap.bssid[2],
               ap.bssid[3], ap.bssid[4], ap.bssid[5],
               ap.primary, ap.rssi);
    } else {
        printf("         STA not connected (%s)\n", esp_err_to_name(e));
    }

    printf("         heap free=%" PRIu32 " largest=%zu"
           " min_ever=%" PRIu32 "\n",
           esp_get_free_heap_size(),
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
           esp_get_minimum_free_heap_size());

    printf("         boot presses=%" PRIu32 " max_press=%" PRIu32 "ms\n",
           boot_probe_press_count(), boot_probe_max_press_ms());
}

static void print_tasks(void)
{
    const UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *st = pvPortMalloc(n * sizeof(TaskStatus_t));
    if (st == NULL) {
        printf("  (no memory)\n");
        return;
    }
    const UBaseType_t got = uxTaskGetSystemState(st, n, NULL);

    printf("\n  %-16s %-4s %-10s\n", "task", "prio", "stack_free");
    for (UBaseType_t i = 0; i < got; i++) {
        printf("  %-16s %-4u %-10u\n",
               st[i].pcTaskName,
               (unsigned)st[i].uxCurrentPriority,
               (unsigned)st[i].usStackHighWaterMark * sizeof(StackType_t));
    }
    vPortFree(st);
    printf("\n");
}

static void print_summary(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    printf("\n===== G0 SUMMARY (spec 15.1) =====\n");
    printf("chip          : %s rev%d, %d core(s)\n",
           CONFIG_IDF_TARGET, chip.revision, chip.cores);
    printf("idf           : %s\n", esp_get_idf_version());
    printf("flash         : %s\n", CONFIG_ESPTOOLPY_FLASHSIZE);
    printf("heap free     : %" PRIu32 "\n", esp_get_free_heap_size());
    printf("heap min ever : %" PRIu32 "\n", esp_get_minimum_free_heap_size());
    printf("largest block : %zu\n",
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    printf("uptime        : %" PRIu32 " s\n",
           (uint32_t)(esp_timer_get_time() / 1000000));
    printf("csi callbacks : %" PRIu64 "\n", csi_probe_total_callbacks());
    printf("boot presses  : %" PRIu32 " (max %" PRIu32 " ms)\n",
           boot_probe_press_count(), boot_probe_max_press_ms());
    printf("boot held ms  : %" PRIu32 " (at power-on)\n",
           boot_probe_boot_time_pressed_ms());
    printf("===================================\n\n");
}

static void handle_line(char *line, size_t length)
{
    if (length == 1 && line[0] == 'w') {
        change_wifi_config();
        return;
    }
    switch (line[0]) {
    case '\0':
        break;
    case 'h':
        print_help();
        break;
    case 's':
        print_status();
        break;
    case 'r': {
        const int rate = atoi(&line[1]);
        if (rate >= 1 && rate <= 200) {
            traffic_set_rate(rate);
            printf("  rate -> %d/s (applied immediately)\n", traffic_get_rate());
        } else {
            printf("  invalid rate (1..200)\n");
        }
        break;
    }
    case 'c': {
        const bool en = !csi_probe_running();
        csi_probe_set_enabled(en);
        printf("  CSI -> %s\n", en ? "ON" : "OFF");
        break;
    }
    case 'p':
        report_set_enabled(!report_enabled());
        printf("  report -> %s\n", report_enabled() ? "ON" : "OFF");
        break;
    case 't':
        g0_tls_probe_once();
        break;
    case 'm': {
        if (!heap_min_running()) {
            heap_min_start(CONFIG_G0_SAMPLE_PERIOD_MS);
            printf("  heap sampling: ON (min tracking)\n");
        } else {
            g0_heap_min_t r;
            heap_min_stop(&r);
            printf("  heap min: free=%" PRIu32 " largest=%" PRIu32
                   " samples=%" PRIu32 "\n",
                   r.free_min, r.largest_min, r.samples);
        }
        break;
    }
    case 'v':
        print_tasks();
        break;
    case 'i':
        print_summary();
        break;
    default:
        puts("  unknown command (h for help)");
        break;
    }
}

void g0_console_task(void *arg)
{
    (void)arg;
    char   line[64];
    size_t len = 0;

    printf("\nG0 console ready. Press 'h' for help.\n");

    for (;;) {
        const int c = console_getchar();
        if (c == '\r' || c == '\n') {
            if (len > 0) {
                line[len] = '\0';
                handle_line(line, len);
                len = 0;
            }
            continue;
        }
        if ((c == 0x7f || c == 0x08) && len > 0) {
            len--;
            continue;
        }
        if (len < sizeof(line) - 1) {
            line[len++] = (char)c;
        }
    }
}
