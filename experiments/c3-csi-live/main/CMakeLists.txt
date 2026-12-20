idf_component_register(
    SRCS "main.c" "measurement_probe.c" "measurement.c" "csi_selector.c" "detector.c"
         "detection_decision.c" "debug_log.c" "calibration.c"
         "dashboard_access.c" "telegram_settings.c" "telegram_api.c" "telegram_log.c"
         "notification_rules.c" "notification_monitor.c" "notification_json.c" "detection_history.c" "threshold_settings.c" "telegram_remote.c" "recovery_state.c" "recovery.c"
         "device_identity.c" "wifi_settings.c" "local_discovery.c" "setup_network.c" "setup_network_state.c"
         "login_limits.c" "settings_json.c" "audit_log.c" "telegram_display.c" "telegram_locale.c"
         "user_storage.c" "storage_key.c" "local_update.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer esp_hw_support nvs_flash lwip esp_https_server
                  esp_driver_gpio esp_driver_tsens bootloader_support mbedtls esp_http_client json efuse nvs_sec_provider app_update
    EMBED_TXTFILES "index.html"
)

if(CONFIG_CSI_LIVE_DEV_METRICS)
    target_sources(${COMPONENT_LIB} PRIVATE "dev_metrics.c" "dev_csi.c")
endif()

# The setup page and language catalogs can be sent from flash in compressed form.
idf_build_get_property(python PYTHON)
function(embed_gzip source name)
    set(input "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
    set(asset "${CMAKE_CURRENT_BINARY_DIR}/${name}.gz")
    add_custom_command(OUTPUT "${asset}"
        COMMAND "${python}" -c "import gzip, pathlib, sys; pathlib.Path(sys.argv[2]).write_bytes(gzip.compress(pathlib.Path(sys.argv[1]).read_bytes(), mtime=0))"
                "${input}" "${asset}"
        DEPENDS "${input}"
        VERBATIM)
    target_add_binary_data(${COMPONENT_LIB} "${asset}" BINARY)
endfunction()
embed_gzip("index.html" "setup_index")
foreach(locale IN ITEMS en zh_hans es)
    embed_gzip("locale_${locale}.json" "locale_${locale}")
endforeach()
