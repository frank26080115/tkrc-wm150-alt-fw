/*
 * The processor runs this setup before main. It points the interrupt table at the application
 * so interrupts reach the correct handlers after the bootloader hands over control. It also
 * checks the clock registers because the bootloader may already have started the clocks. The
 * resulting processor speed is used to configure timers and delays.
 */

#include "platform/system_clock.h"

#include "gd32f10x_fmc.h"
#include "gd32f10x_rcu.h"

_Static_assert(HXTAL_VALUE == 8000000U, "WM150 clock setup requires an 8 MHz crystal");

extern const uint32_t __vector_table[];

uint32_t SystemCoreClock;

static int  wm150_clock_ready(void);
static void start_system_clock(void);
static void start_oscillator(rcu_osci_type_enum source);

// -----------------------------------------------------------------------------
// Application startup
// -----------------------------------------------------------------------------

void SystemInit(void)
{
    SCB->VTOR = (uint32_t)(uintptr_t)__vector_table;
    __DSB();
    __ISB();

    /* Clear interrupt and sleep state inherited from the bootloader. */
    SysTick->CTRL = 0U;
    SCB->SCR      = 0U;
    NVIC->ICER[0] = UINT32_MAX;
    NVIC->ICER[1] = 0x0001FFFFU;
    NVIC->ICPR[0] = UINT32_MAX;
    NVIC->ICPR[1] = 0x0001FFFFU;
    SCB->ICSR     = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;

    /* Normal entry is from bootloader/Src/board.c with the PLL running.
     * Inspect the hardware BEFORE any rcu_deinit() or PLL reconfiguration.
     * Reset_Handler has cleared .bss, so SystemCoreClock cannot tell us
     * which clock was handed over. */
    if (!wm150_clock_ready())
    {
        start_system_clock();
    }
    SystemCoreClockUpdate();
}

void SystemCoreClockUpdate(void)
{
    SystemCoreClock = rcu_clock_freq_get(CK_AHB);
}

// -----------------------------------------------------------------------------
// Bootloader handoff and standalone fallback
// -----------------------------------------------------------------------------

static int wm150_clock_ready(void)
{
    /* Break here before clock writes. Expected masked readings on WM150:
     * RCU_CTL  & 0x03070000 = 0x03030000  (crystal stable, PLL locked)
     * RCU_CFG0 & 0x18FFFFFF = 0x001D840A  (clock tree below)
     * FMC_WS   & 0x00000007 = 2           (flash wait states)
     *
     * RCU_CFG0.SCSS is the active source, SCS is only the requested source.
     * Require both to select PLL with HXTAL /1 x9.
     * AHB/APB1/APB2 = 72/36/72 MHz, ADC = 12 MHz, USB = 48 MHz.
     * APB1 timers still run at 72 MHz because APB1 is divided by two. */
    const uint32_t ready  = RCU_CTL_HXTALEN | RCU_CTL_HXTALSTB | RCU_CTL_PLLEN | RCU_CTL_PLLSTB;
    const uint32_t fields = RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_PLLSEL | RCU_CFG0_PREDV0 | RCU_CFG0_PLLMF |
                            RCU_CFG0_PLLMF_4 | RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC | RCU_CFG0_ADCPSC |
                            RCU_CFG0_ADCPSC_2 | RCU_CFG0_USBDPSC;
    /* The SDK supplies the ADC divisor unshifted, unlike the bus divisors. */
    const uint32_t expected = RCU_CKSYSSRC_PLL | RCU_SCSS_PLL | RCU_PLLSRC_HXTAL | RCU_PLL_MUL9 | RCU_AHB_CKSYS_DIV1 |
                              RCU_APB1_CKAHB_DIV2 | RCU_APB2_CKAHB_DIV1 | (RCU_CKADC_CKAPB2_DIV6 << 14) |
                              RCU_CKUSB_CKPLL_DIV1_5;
    return (RCU_CTL & (ready | RCU_CTL_HXTALBPS)) == ready && (RCU_CFG0 & fields) == expected &&
           (FMC_WS & FMC_WS_WSCNT) == WS_WSCNT_2;
}

static void start_system_clock(void)
{
    /* Direct debugger entry, older loaders and partial clock startup can
     * leave different settings. Switch off the PLL path before changing it. */
    start_oscillator(RCU_IRC8M);
    rcu_system_clock_source_config(RCU_CKSYSSRC_IRC8M);
    while (rcu_system_clock_source_get() != RCU_SCSS_IRC8M)
    {
    }
    rcu_deinit();
    while (RCU_CTL & RCU_CTL_PLLSTB)
    {
    }

    start_oscillator(RCU_HXTAL);
    rcu_predv0_config(RCU_PREDV0_DIV1);
    rcu_pll_config(RCU_PLLSRC_HXTAL, RCU_PLL_MUL9);
    start_oscillator(RCU_PLL_CK);
    fmc_wscnt_set(WS_WSCNT_2);
    rcu_ahb_clock_config(RCU_AHB_CKSYS_DIV1);
    rcu_apb1_clock_config(RCU_APB1_CKAHB_DIV2);
    rcu_apb2_clock_config(RCU_APB2_CKAHB_DIV1);
    rcu_adc_clock_config(RCU_CKADC_CKAPB2_DIV6);
    rcu_usb_clock_config(RCU_CKUSB_CKPLL_DIV1_5);
    rcu_system_clock_source_config(RCU_CKSYSSRC_PLL);
    while (rcu_system_clock_source_get() != RCU_SCSS_PLL)
    {
    }
}

static void start_oscillator(rcu_osci_type_enum source)
{
    rcu_osci_on(source);
    if (rcu_osci_stab_wait(source) != SUCCESS)
    {
        /* Keep PWM off if its timebase cannot be established. */
        for (;;)
        {
            __WFI();
        }
    }
}
