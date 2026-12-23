idf_component_register(SRCS "launcher_return.c" REQUIRES bootloader_support spi_flash esp_app_format)

# The bootloader declares its hooks as weak symbols, so this file must be forced into the link.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bootloader_hooks_include")
