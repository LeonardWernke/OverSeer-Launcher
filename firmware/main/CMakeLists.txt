# CONFIG_RLP_HEADLESS: a board without a screen. It shares everything but the user interface.
if(CONFIG_RLP_HEADLESS)
    set(rlp_ui_srcs
        "../headless/main_headless.c"
        "../headless/console.c"
        "../headless/console_logic.c"
        "../headless/no_screen.c")
else()
    set(rlp_ui_srcs
        "main.c"
        "../core/hardware_manager/board_find.c"
        "../core/web_ui/live_logic.c"
        "../drivers/display/ili9341_driver.c"
        "../drivers/touchscreen/xpt2046_driver.c"
        "../drivers/touchscreen/cap_touch.c"
        "../ui/fonts/font_12.c"
        "../ui/fonts/font_14.c"
        "../ui/fonts/font_20.c"
        "../ui/fonts/font_kern.c"
        "../ui/ui_text.c"
        "../ui/boot/eye_render.c"
        "../ui/boot/ui_boot.c"
        "../ui/app_ui.c"
        "../ui/live_view.c"
        "../ui/pad_logic.c"
        "../ui/pad.c"
        "../ui/ui_apps.c"
        "../ui/ui_cfg.c"
        "../ui/ui_peer.c"
        "../ui/ui_find.c"
        "../ui/ui_usb.c"
        "../core/github_manager/find_logic.c"
        "../core/github_manager/find.c"
        "../ui/ui_vault.c")
endif()

idf_component_register(
    SRCS
        ${rlp_ui_srcs}
        "../core/logging_manager/logging_manager.c"
        "../core/logging_manager/err_names.c"
        "../../hardware/boards.c"
        "../core/hardware_manager/hardware_manager.c"
        "../core/configuration_manager/config_logic.c"
        "../core/configuration_manager/configuration_manager.c"
        "../core/storage_manager/storage_manager.c"
        "../core/storage_manager/usb_frame.c"
        "../core/storage_manager/usb_files.c"
        "../core/storage_manager/settings_file.c"
        "../core/storage_manager/sd_firmware_logic.c"
        "../core/storage_manager/sd_firmware.c"
        "../core/storage_manager/launcher_backup_logic.c"
        "../core/storage_manager/launcher_backup.c"
        "../core/app_manager/app_fix_logic.c"
        "../core/app_manager/app_net_logic.c"
        "../core/app_manager/app_net.c"
        "../core/app_manager/parts.c"
        "../core/app_manager/app_cal_logic.c"
        "../core/app_manager/app_space_logic.c"
        "../core/app_manager/app_space.c"
        "../core/app_manager/app_wide.c"
        "../core/app_manager/app_stream_logic.c"
        "../core/app_manager/app_install.c"
        "../core/app_manager/app_download_logic.c"
        "../core/app_manager/app_download.c"
        "../core/app_manager/app_updates.c"
        "../core/app_manager/app_catalog_logic.c"
        "../core/app_manager/app_catalog.c"
        "../core/app_manager/sd_files_logic.c"
        "../core/app_manager/sd_files.c"
        "../core/app_manager/app_data.c"
        "../core/app_manager/app_prefs.c"
        "../core/app_manager/app_rules_logic.c"
        "../core/app_manager/app_rules.c"
        "../core/network_manager/http_stream.c"
        "../core/network_manager/network_logic.c"
        "../core/network_manager/network_manager.c"
        "../core/network_manager/vpn_logic.c"
        "../core/network_manager/vpn.c"
        "../core/network_manager/relay_logic.c"
        "../core/network_manager/relay.c"
        "../core/network_manager/peer_logic.c"
        "../core/network_manager/peer.c"
        "../core/github_manager/github_manager.c"
        "../core/update_manager/version_logic.c"
        "../core/update_manager/manifest_logic.c"
        "../core/update_manager/pem_text.c"
        "../core/update_manager/crypto_verify.c"
        "../core/update_manager/ota_txn_logic.c"
        "../core/update_manager/ota_txn.c"
        "../core/update_manager/update_manager.c"
        "../core/diagnostics_manager/diagnostics_manager.c"
        "../core/diagnostics_manager/crash_logic.c"
        "../core/diagnostics_manager/crash_report.c"
        "../core/system_manager/boot_logic.c"
        "../core/system_manager/flash_boost.c"
        "../core/system_manager/clock_logic.c"
        "../core/system_manager/destruct.c"
        "../core/system_manager/destruct_logic.c"
        "../core/system_manager/clock.c"
        "../core/system_manager/services.c"
        "../core/system_manager/system_manager.c"
        "../core/system_manager/small_numbers.c"
        "../core/web_ui/web_tls_logic.c"
        "../core/web_ui/web_tls.c"
        "../core/web_ui/web_server.c"
        "../drivers/storage/sd_driver.c"
        "../core/vault/vault.c"
        "../core/vault/vault_plain.c"
        "../core/vault/vault_extra.c"
        "../core/vault/vault_scrub_logic.c"
        "../core/vault/vault_board.c"
        "../core/vault/card_file.c"
    INCLUDE_DIRS
        "."
        "../../hardware"
        "../configs"
        "../core"
        "../drivers"
        "../ui"
        "../headless"
    REQUIRES
        driver
        esp_adc
        esp_app_format
        esp_event
        esp_http_client
        esp_http_server
        esp_https_server
        esp_netif
        esp_timer
        esp_wifi
        fatfs
        json
        mbedtls
        nvs_flash
        app_update
        bootloader_support
        spi_flash
        spiffs
        tcp_transport
        lvgl
        wireguard
)

# Task stacks are 6 KB or more; one function must not take a large share of them.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1536)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    LV_CONF_INCLUDE_SIMPLE
    RLP_FW_CHANNEL="stable"
    RLP_MIN_BOOTLOADER_MAJOR=1
)

# The names of all errors of ESP-IDF take 8 KB. err_names.c has those that the log needs.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_err_to_name")

# crash_report.c notes a crash before ESP-IDF restarts the board.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")

# Reading and printing decimal numbers takes 14 KB. small_numbers.c does what the JSON needs.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=strtod")

# Build the parts of LVGL that draw for speed. Everything else is built for size.
idf_component_get_property(rlp_lvgl_lib lvgl__lvgl COMPONENT_LIB)
idf_component_get_property(rlp_lvgl_dir lvgl__lvgl COMPONENT_DIR)
file(GLOB rlp_lvgl_fast
    ${rlp_lvgl_dir}/src/draw/*.c
    ${rlp_lvgl_dir}/src/draw/sw/*.c
    ${rlp_lvgl_dir}/src/misc/*.c
    ${rlp_lvgl_dir}/src/font/lv_font.c
    ${rlp_lvgl_dir}/src/font/lv_font_fmt_txt.c
    ${rlp_lvgl_dir}/src/core/lv_refr.c
    ${rlp_lvgl_dir}/src/core/lv_obj_draw.c
    ${rlp_lvgl_dir}/src/core/lv_obj_pos.c
    ${rlp_lvgl_dir}/src/core/lv_obj_style.c
    ${rlp_lvgl_dir}/src/widgets/lv_label.c
)
set_source_files_properties(${rlp_lvgl_fast} TARGET_DIRECTORY ${rlp_lvgl_lib} PROPERTIES COMPILE_OPTIONS "-O2")
