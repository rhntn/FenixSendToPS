#pragma once
#include <stdint.h>

/* Compact QR Code generator (Byte mode, ECC-L, Version 1..4: up to 78 bytes).
 * Returns QR grid size (21, 25, 29, or 33), or 0 on error.
 * out_modules must have at least 33 * 33 = 1089 bytes (1 = black, 0 = white). */
int qr_encode(const char *text, uint8_t *out_modules);
