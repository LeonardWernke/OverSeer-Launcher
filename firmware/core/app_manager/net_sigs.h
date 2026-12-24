#pragma once
/* Made by scripts/make_app_net_sigs.py from the libraries of Arduino-ESP32. Do not edit. */
#include "app_manager/app_net_logic.h"

static const net_sig_t k_net_sigs_0[NET_FN_ALL] = {
    { 0x2f16d0e1cf67eb35ULL, 74U, 6U }, /* tcpip_thread */
    { 0x4676d5d9006bc1a1ULL, 46U, 8U }, /* xTaskCreatePinnedToCore */
    { 0xdd18c60a6715c5d4ULL, 23U, 4U }, /* vTaskDelay */
    { 0xecaaa0b8f95a738aULL, 60U, 4U }, /* lwip_socket */
    { 0x699c67fa38f667f8ULL, 65U, 8U }, /* lwip_bind */
    { 0x9cb91480a4ee5e88ULL, 36U, 4U }, /* lwip_listen */
    { 0x32d3bc198db3af10ULL, 185U, 14U }, /* lwip_accept */
    { 0x6be430adb272a17bULL, 81U, 12U }, /* lwip_recvfrom */
    { 0x83d371b4c52e9105ULL, 52U, 6U }, /* lwip_send */
    { 0xd4645ab309c4b721ULL, 122U, 10U }, /* lwip_close */
    { 0x180211d292b19ccdULL, 61U, 4U }, /* lwip_fcntl */
    { 0xd26d09770554e395ULL, 15U, 8U }, /* sys_thread_new */
    { 0xff570aae7948f032ULL, 89U, 4U }, /* vTaskDelete */
};
static const net_rule_t k_net_rules_0[] = {
    { 0, 3, 13 }, { 2, 0, 23 }, { 2, 1, 13 }, { 2, 2, 22 }, { 2, 4, 21 }, { 2, 5, 16 }, { 3, 1, 14 }, { 3, 2, 14 },
    { 3, 4, 17 }, { 4, 1, 15 }, { 4, 2, 14 }, { 5, 2, 14 }, { 5, 4, 15 }, { 5, 5, 14 }, { 6, 2, 14 }, { 6, 4, 14 },
    { 6, 5, 13 }, { 6, 7, 17 }, { 6, 11, 19 }, { 6, 12, 20 }, { 6, 14, 18 }, { 6, 16, 15 }, { 7, 2, 18 }, { 7, 6, 15 },
    { 7, 7, 14 }, { 8, 4, 15 }, { 8, 5, 14 }, { 9, 8, 15 }, { 9, 9, 14 }, { 9, 11, 13 }, { 10, 1, 14 }, { 10, 3, 19 },
    { 10, 4, 20 }, { 11, 0, 1 }, { 12, 0, 22 }, { 12, 6, 21 }, { 12, 9, 23 }, { 12, 10, 13 }, { 12, 12, 16 },
};
static const net_sig_t k_net_sigs_1[NET_FN_ALL] = {
    { 0x2f16d0e1cf67eb35ULL, 74U, 6U }, /* tcpip_thread */
    { 0x4676d5d9006bc1a1ULL, 46U, 8U }, /* xTaskCreatePinnedToCore */
    { 0x3ea2721a3bafdb7fULL, 23U, 4U }, /* vTaskDelay */
    { 0xecaaa0b8f95a738aULL, 60U, 4U }, /* lwip_socket */
    { 0x699c67fa38f667f8ULL, 65U, 8U }, /* lwip_bind */
    { 0x9cb91480a4ee5e88ULL, 36U, 4U }, /* lwip_listen */
    { 0x32d3bc198db3af10ULL, 185U, 14U }, /* lwip_accept */
    { 0x6be430adb272a17bULL, 81U, 12U }, /* lwip_recvfrom */
    { 0x83d371b4c52e9105ULL, 52U, 6U }, /* lwip_send */
    { 0xd4645ab309c4b721ULL, 122U, 10U }, /* lwip_close */
    { 0x180211d292b19ccdULL, 61U, 4U }, /* lwip_fcntl */
    { 0xd26d09770554e395ULL, 15U, 8U }, /* sys_thread_new */
    { 0x30c629e81dca1addULL, 89U, 4U }, /* vTaskDelete */
};
static const net_rule_t k_net_rules_1[] = {
    { 0, 3, 13 }, { 2, 0, 23 }, { 2, 1, 13 }, { 2, 2, 22 }, { 2, 4, 21 }, { 2, 5, 16 }, { 3, 1, 14 }, { 3, 2, 14 },
    { 3, 4, 17 }, { 4, 1, 15 }, { 4, 2, 14 }, { 5, 2, 14 }, { 5, 4, 15 }, { 5, 5, 14 }, { 6, 2, 14 }, { 6, 4, 14 },
    { 6, 5, 13 }, { 6, 7, 17 }, { 6, 11, 19 }, { 6, 12, 20 }, { 6, 14, 18 }, { 6, 16, 15 }, { 7, 2, 18 }, { 7, 6, 15 },
    { 7, 7, 14 }, { 8, 4, 15 }, { 8, 5, 14 }, { 9, 8, 15 }, { 9, 9, 14 }, { 9, 11, 13 }, { 10, 1, 14 }, { 10, 3, 19 },
    { 10, 4, 20 }, { 11, 0, 1 }, { 12, 0, 22 }, { 12, 6, 21 }, { 12, 9, 23 }, { 12, 10, 13 }, { 12, 12, 16 },
};
static const net_lib_t k_net_libs[] = {
    { "v4.4.7", k_net_sigs_0, k_net_rules_0, sizeof(k_net_rules_0) / sizeof(k_net_rules_0[0]) },
    { "v4.4.6", k_net_sigs_1, k_net_rules_1, sizeof(k_net_rules_1) / sizeof(k_net_rules_1[0]) },
    { "v4.4.5", k_net_sigs_1, k_net_rules_1, sizeof(k_net_rules_1) / sizeof(k_net_rules_1[0]) },
};
