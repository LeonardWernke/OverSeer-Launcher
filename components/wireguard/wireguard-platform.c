/* OverSeer's own: time and random numbers of ESP-IDF. */
#include "wireguard-platform.h"

#include <sys/time.h>
#include "crypto.h"
#include "esp_random.h"
#include "lwip/sys.h"

esp_err_t wireguard_platform_init(void) { return ESP_OK; }

/* Runs only while Wi-Fi is on. The generator of the chip gives true random numbers then. */
void wireguard_random_bytes(void *bytes, size_t size) { esp_fill_random(bytes, size); }

uint32_t wireguard_sys_now(void) { return sys_now(); }

/* The other end refuses a time that is older than the last one, so the tunnel waits for the clock. */
void wireguard_tai64n_now(uint8_t *output) {
	struct timeval tv;
	gettimeofday(&tv, NULL);
	const uint64_t seconds = 0x400000000000000aULL + (uint64_t)tv.tv_sec;
	const uint32_t nanos = (uint32_t)tv.tv_usec * 1000U;
	U64TO8_BIG(output + 0, seconds);
	U32TO8_BIG(output + 8, nanos);
}

bool wireguard_is_under_load(void) { return false; }
