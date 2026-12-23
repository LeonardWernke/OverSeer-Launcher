/* The flash functions in the chip's ROM do not wait for the end of an erase. ESP-IDF replaces them,
 * and the loader uses the same replacement. The file is not written for our warning level. */
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "patches/esp_rom_spiflash.c"
