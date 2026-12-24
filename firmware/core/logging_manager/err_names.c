/* Stands in for esp_err_to_name() of ESP-IDF (linker option --wrap in firmware/main/CMakeLists.txt).
 * Its table holds every error of every component. This one holds those that a user can meet; any other
 * one is shown as a number, to look up in the "Error Codes Reference" of ESP-IDF. */
#include <stdio.h>
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_tls_errors.h"
#include "esp_wifi.h"
#include "nvs.h"

const char *__wrap_esp_err_to_name(esp_err_t code);

const char *__wrap_esp_err_to_name(esp_err_t code) {
#define NAME(e) { e, #e }
    static const struct { esp_err_t code; const char *name; } kNames[] = {
        NAME(ESP_OK), NAME(ESP_FAIL), NAME(ESP_ERR_NO_MEM), NAME(ESP_ERR_INVALID_ARG), NAME(ESP_ERR_INVALID_STATE),
        NAME(ESP_ERR_INVALID_SIZE), NAME(ESP_ERR_NOT_FOUND), NAME(ESP_ERR_NOT_SUPPORTED), NAME(ESP_ERR_TIMEOUT),
        NAME(ESP_ERR_INVALID_RESPONSE), NAME(ESP_ERR_INVALID_CRC), NAME(ESP_ERR_INVALID_VERSION),
        NAME(ESP_ERR_NOT_FINISHED), NAME(ESP_ERR_NOT_ALLOWED), NAME(ESP_ERR_IMAGE_INVALID),
        NAME(ESP_ERR_OTA_VALIDATE_FAILED), NAME(ESP_ERR_NVS_NOT_FOUND), NAME(ESP_ERR_NVS_NOT_ENOUGH_SPACE),
        NAME(ESP_ERR_NVS_NO_FREE_PAGES), NAME(ESP_ERR_HTTP_CONNECT), NAME(ESP_ERR_HTTP_FETCH_HEADER),
        NAME(ESP_ERR_HTTP_CONNECTION_CLOSED), NAME(ESP_ERR_HTTP_EAGAIN), NAME(ESP_ERR_HTTP_INCOMPLETE_DATA),
        NAME(ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME), NAME(ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST),
        NAME(ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT), NAME(ESP_ERR_MBEDTLS_SSL_HANDSHAKE_FAILED),
        NAME(ESP_ERR_WIFI_STATE), NAME(ESP_ERR_WIFI_CONN), NAME(ESP_ERR_WIFI_SSID), NAME(ESP_ERR_WIFI_PASSWORD),
        NAME(ESP_ERR_WIFI_TIMEOUT),
    };
#undef NAME
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (kNames[i].code == code) return kNames[i].name;
    }
    /* Several tasks can ask at the same time, and one line of the log can hold two of them */
    static char s_num[4][16];
    static uint32_t s_at;
    char *out = s_num[__atomic_fetch_add(&s_at, 1U, __ATOMIC_RELAXED) % 4U];
    snprintf(out, sizeof(s_num[0]), "Error 0x%x", (unsigned)code);
    return out;
}
