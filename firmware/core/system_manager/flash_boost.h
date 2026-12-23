#pragma once
/*
 * Reads program code from flash faster while OverSeer runs.
 *
 * The bootloader stays at DIO 40 MHz, because installed apps are built for it.
 * Every restart goes back to that speed, so apps never see the boost.
 */

/** Tries QIO 80 MHz, then DIO 80 MHz. Keeps the first one that reads correctly. */
void rlp_flash_boost_start(void);

/** "QIO 80 MHz", "DIO 80 MHz" or "Standard". */
const char *rlp_flash_boost_str(void);
