idf_component_register(
    SRCS "wireguard.c" "wireguardif.c" "wireguard-platform.c" "crypto.c"
         "refc/blake2s.c" "refc/chacha20.c" "refc/chacha20poly1305.c" "refc/poly1305-donna.c" "refc/x25519.c"
    INCLUDE_DIRS "."
    REQUIRES lwip
    PRIV_REQUIRES esp_netif)
target_compile_definitions(${COMPONENT_LIB} PUBLIC CONFIG_WIREGUARD_MAX_SRC_IPS=4)
# The key exchange is the slow part. It runs in the task of the network.
set_source_files_properties("refc/x25519.c" "refc/chacha20.c" "refc/poly1305-donna.c" PROPERTIES COMPILE_OPTIONS "-O2;-Wno-stringop-overread")
