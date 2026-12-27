#ifndef WM150_TEST_SETTINGS_FMC_H
#define WM150_TEST_SETTINGS_FMC_H

/* Host substitute for the FMC operations used by the settings driver. */
#include <stdint.h>

enum { FMC_READY, FMC_PGERR, FMC_FLAG_BANK0_END, FMC_FLAG_BANK0_WPERR, FMC_FLAG_BANK0_PGERR };
#define FMC_CTL0_LK 128U
extern uint32_t mock_control;
#define FMC_CTL0 mock_control

uint16_t *mock_halfword(uint32_t address);
#define REG8(address)  (*(volatile uint8_t *)mock_halfword(address))
#define REG16(address) (*(volatile uint16_t *)mock_halfword(address))

void fmc_bank0_unlock(void);
void fmc_bank0_lock(void);
void fmc_flag_clear(uint32_t flag);
int fmc_page_erase(uint32_t address);
int fmc_halfword_program(uint32_t address, uint16_t value);

#endif /* WM150_TEST_SETTINGS_FMC_H */
