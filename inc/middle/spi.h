#ifndef WM150_MIDDLE_SPI_H
#define WM150_MIDDLE_SPI_H

/* Polled, 16-bit SPI1 transfers for the LCD. */
#include "wm_common.h"

void setup_display_spi1(void);
void spi_transfer_word(uint16_t word);

#endif /* WM150_MIDDLE_SPI_H */
