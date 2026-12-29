/*
* STM32 HID Bootloader - USB HID bootloader for STM32F10X
* Copyright (c) 2018 Bruno Freitas - bruno@brunofreitas.com
*
* This program is free software: you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation, either version 3 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program.  If not, see <http://www.gnu.org/licenses/>.
*
* Modified 20 April 2018
*	by Vassilis Serasidis <info@serasidis.gr>
*	This HID bootloader works with STM32F103 + STM32duino + Arduino IDE <http://www.stm32duino.com/>
*
* Modified January 2019
*	by Michel Stempin <michel.stempin@wanadoo.fr>
*	Cleanup and optimizations
*
*/

/*
 * After reset the bootloader checks whether a usable application is installed and whether the
 * user or application requested an update. On a normal start it hands control to the
 * application. When an update is requested it waits for the PC to connect over USB. If there
 * is no valid application to return to, the loader stays available so the PC can send a
 * replacement.
 */

#include "beep.h"
#include "board.h"
#include "boot.h"
#include "boot_screen.h"
#include "config.h"
#include "flash.h"
#include "gd32f10x.h"
#include "boot_request.h"
#include "usb.h"

// -----------------------------------------------------------------------------
// Globals and prototypes
// -----------------------------------------------------------------------------

static volatile uint32_t milliseconds;

extern void boot_jump(uint32_t stack, uint32_t reset) __attribute__((noreturn));

static void run_bootloader(int recovery);
static void start_application(void) __attribute__((noreturn));

// -----------------------------------------------------------------------------
// Main flow
// -----------------------------------------------------------------------------

int main(void)
{
    /* Reset causes are sticky. Consume the SRAM request exactly once,
     * before any clock failure, USB timeout or post-upload reset. */
    bool requested = wm_take_boot_request(rcu_flag_get(RCU_FLAG_SWRST) == SET);
    rcu_all_reset_flag_clear();
    int ready = board_clock_init();
    int valid = flash_app_valid();
    /* USB needs a working clock. With one available, a missing application or a
     * CLI request takes priority over the physical entry checks. Only a normal
     * boot with a valid application needs to check the pins. */
    if (ready && (!valid || requested || board_entry_requested()))
    {
        SysTick_Config(WM_BOOT_CORE_CLOCK_HZ / 1000U);
        run_bootloader(!valid);
        /* Only an enumeration timeout returns here. Recheck flash in case
         * the connection reset while an upload was starting. */
        valid = flash_app_valid();
    }

    if (valid)
    {
        start_application();
    }

    /* No valid image and no usable USB clock. Never branch to erased flash. */
    for (;;)
    {
        __WFI();
    }
}

static void run_bootloader(int recovery)
{
    beep_init();
    USB_Init();

    /* Manual and CLI entry both time out if the host never configures HID.
     * Recovery has no application to return to, so it waits indefinitely. */
    uint32_t start = milliseconds;
    /* Keep the USB IRQ live during panel startup and count that time
     * against the original enumeration window. */
    boot_screen_show();
    while (!recovery && !USB_Configured())
    {
        if (milliseconds - start < USB_ENUMERATION_MS)
        {
            beep_poll();
            __WFI();
            continue;
        }
        /* Recheck with the USB interrupt masked to resolve a configuration
         * completing at the deadline before switching to the application. */
        NVIC_DisableIRQ(USBD_LP_CAN0_RX0_IRQn);
        if (!USB_Configured())
        {
            USB_Shutdown();
            beep_shutdown();
            return;
        }
        NVIC_EnableIRQ(USBD_LP_CAN0_RX0_IRQn);
        break;
    }

    /* FINISH queues the tone before the host sees the ACK. Sample the ACK
     * first so an intervening USB IRQ cannot skip the last queued tone. */
    for (;;)
    {
        int finished = USB_UploadFinished();
        if (!beep_poll() && finished)
        {
            break;
        }
        __WFI();
    }
    USB_Shutdown();
    beep_shutdown();
    NVIC_SystemReset();
}

static void start_application(void)
{
    /* Hand off with PA8 as an input. Older applications drive it immediately,
     * so keep waiting here unless the application checks release itself. */
    if (!flash_app_checks_pa8())
    {
        while (board_pwm_pin_high())
        {
        }
    }
    __disable_irq();
    SysTick->CTRL = 0;
    SysTick->VAL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    board_prepare_application();

    /* A jump to the application does not perform a hardware reset. Point
     * interrupts at its vector table, then use its first two words as the initial
     * stack pointer and the address to start executing. */
    SCB->VTOR = APP_BASE;
    __DSB();
    __ISB();
    boot_jump(REG32(APP_BASE), REG32(APP_BASE + 4U));
}

// -----------------------------------------------------------------------------
// Bootloader timebase
// -----------------------------------------------------------------------------

void SysTick_Handler(void)
{
    ++milliseconds;
}

void boot_delay_ms(uint32_t duration)
{
    uint32_t start = milliseconds;
    while (milliseconds - start <= duration)
    {
        beep_poll();
        __WFI();
    }
}
