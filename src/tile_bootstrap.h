/* Integrated Dosyahan Media-tile bootstrap. */

#pragma once

/* Starts the one-shot installer thread without blocking the web listener. */
void dosyahan_tile_bootstrap_try(void);

int dosyahan_tile_bootstrap_busy(void);
