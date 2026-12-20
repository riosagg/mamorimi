# G0 の計測と G2 の初回 Wi-Fi セットアップ

idf_component_register(
    SRCS "g0_main.c"
         "csi_probe.c"
         "boot_probe.c"
         "traffic.c"
         "g0_heap.c"
         "g0_tls.c"
         "g0_report.c"
         "g0_console.c"
         "g0_wifi_store.c"
         "g2_identity.c"
         "g2_wifi_setup.c"
         "g2_setup_http.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "g2_setup.html" "g2_setup.css" "g2_setup.js"
    REQUIRES
        esp_wifi
        esp_netif
        esp_event
        esp_timer
        nvs_flash
        driver
        esp_driver_uart
        lwip
        esp_http_client
        esp-tls
        esp_partition
        mbedtls
        esp_hw_support
    PRIV_REQUIRES
        efuse
        nvs_sec_provider
        esp_http_server
)

idf_component_get_property(setup_httpd esp_http_server COMPONENT_LIB)
target_compile_options(${setup_httpd} PRIVATE "-include" "${CMAKE_CURRENT_SOURCE_DIR}/g2_httpd_limits.h")
