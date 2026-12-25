#ifndef WM150_TEST_GD32F10X_CRC_H
#define WM150_TEST_GD32F10X_CRC_H

/* Host substitutes for the GD32 word-only CRC port and Cortex-M3 RBIT. */
#include "gd32f10x.h"

#define CRC_DATA (*mock_crc_port())
uint32_t *mock_crc_port(void);
void crc_data_register_reset(void);
uint32_t crc_data_register_read(void);

static inline uint32_t __RBIT(uint32_t word)
{
    uint32_t reversed = 0;
    for (unsigned i = 0; i < 32; ++i)
    {
        reversed = (reversed << 1) | (word & 1U);
        word >>= 1;
    }
    return reversed;
}

#endif
