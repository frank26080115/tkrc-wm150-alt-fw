#ifndef WM150_TEST_GD32F10X_FMC_H
#define WM150_TEST_GD32F10X_FMC_H

/* Host model of the bank 0 operations used by Src/flash.c. */
#include "gd32f10x.h"

enum { FMC_READY, FMC_PGERR, FMC_FLAG_BANK0_END, FMC_FLAG_BANK0_PGERR, FMC_FLAG_BANK0_WPERR };
#define FMC_CTL0_LK 128U
extern uint32_t mock_control;
#define FMC_CTL0 mock_control

void fmc_bank0_unlock(void);
void fmc_bank0_lock(void);
void fmc_flag_clear(uint32_t flag);
int fmc_page_erase(uint32_t address);
int fmc_halfword_program(uint32_t address, uint16_t value);

#endif
