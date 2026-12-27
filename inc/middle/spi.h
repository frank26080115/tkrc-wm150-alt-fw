#ifndef WM150_MIDDLE_SPI_H
#define WM150_MIDDLE_SPI_H

/* Write-only SPI1. Commands and boot artwork use synchronous words.
 * The meter uses DMA, with separate row and end-of-bus completion. */
#include "wm_common.h"

void setup_display_spi1(void);
void spi_transfer_word(uint16_t word);
void spi_begin_transfer(void);
bool spi_send_row(const uint16_t *pixels, unsigned count);
bool spi_row_done(void);
bool spi_bus_idle(void);
bool spi_transfer_failed(void);

#endif /* WM150_MIDDLE_SPI_H */
