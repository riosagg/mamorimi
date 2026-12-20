set(identity_dir "../../../firmware/main")
idf_component_register(
    SRCS "provision.c" "${identity_dir}/g2_identity.c"
    PRIV_INCLUDE_DIRS "${identity_dir}"
    PRIV_REQUIRES bootloader_support efuse esp_driver_uart esp_driver_usb_serial_jtag
                  esp_hw_support esp_timer mbedtls
)
