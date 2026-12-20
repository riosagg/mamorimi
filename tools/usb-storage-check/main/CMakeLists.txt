set(storage "${CMAKE_CURRENT_LIST_DIR}/../../../experiments/c3-csi-live/main")
idf_component_register(SRCS "probe.c" "reader.c" "check.c" "shadow.c" "readonly.c" "${storage}/storage_key.c" "${storage}/user_storage.c"
    INCLUDE_DIRS "." "${storage}" PRIV_REQUIRES spi_flash esp_partition nvs_flash nvs_sec_provider efuse mbedtls)
# All NVS and migration operations see only RAM copies of the projected layout.
foreach(function esp_partition_find_first esp_partition_read esp_partition_read_raw esp_partition_write
                 esp_partition_write_raw esp_partition_erase_range esp_flash_write esp_flash_write_encrypted
                 esp_flash_erase_chip esp_flash_erase_region esp_efuse_write_key)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${function}")
endforeach()
