/*
 * Platform startup after the assembly entry has initialized SRAM. Own the
 * application vector table handoff and the IRC8M clock baseline. The board's
 * operating clock setup will be ported into init.c.
 */

#include "platform/system_clock.h"

#include "gd32f10x_rcu.h"

extern const uint32_t __vector_table[];

uint32_t SystemCoreClock;

void SystemInit(void)
{
    SCB->VTOR = (uint32_t)(uintptr_t)__vector_table;
    __DSB();
    __ISB();

    /* Clear interrupt and sleep state inherited from the bootloader. */
    SysTick->CTRL = 0U;
    SCB->SCR = 0U;
    NVIC->ICER[0] = UINT32_MAX;
    NVIC->ICER[1] = 0x0001FFFFU;
    NVIC->ICPR[0] = UINT32_MAX;
    NVIC->ICPR[1] = 0x0001FFFFU;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

    RCU_CTL |= RCU_CTL_IRC8MEN;
    while ((RCU_CTL & RCU_CTL_IRC8MSTB) == 0U)
    {
    }

    RCU_CFG0 &= ~RCU_CFG0_SCS;
    while ((RCU_CFG0 & RCU_CFG0_SCSS) != RCU_SCSS_IRC8M)
    {
    }

    RCU_CFG0 &= ~(RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC);
    SystemCoreClock = IRC8M_VALUE;
}

void SystemCoreClockUpdate(void)
{
    SystemCoreClock = rcu_clock_freq_get(CK_AHB);
}
