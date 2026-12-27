#ifndef WM_HARDWARE_H
#define WM_HARDWARE_H

/* Board pin assignments, peripheral mappings, and persistent flash addresses. */

/* gd32f10x.h declares its own bool typedef. Keep C's <stdbool.h> macro
 * intact for callers regardless of their header order.
 */
#pragma push_macro("bool")
#undef bool
#include "gd32f10x_adc.h"
#include "gd32f10x_dma.h"
#include "gd32f10x_gpio.h"
#include "gd32f10x_spi.h"
#include "gd32f10x_timer.h"
#pragma pop_macro("bool")

#include "meter_types.h"
#include "middle/settings_flash.h"

/* GD32F103CBT6. Mappings are from the manufacturer update at 0x08009000.
 * Peripheral and channel names use GigaDevice numbering.
 */

/* ADC0 regular scan, 64 interleaved frames of five halfwords via circular DMA.
 * Rank 1 is PA3/IN3 and feeds a second voltage threshold in the alert logic.
 * Rank 4 is PA7/IN7. The physical signals on PA3 and PA7 are unverified.
 */
#define WM_ADC_PERIPH                     ADC0
#define WM_ADC_DMA_PERIPH                 DMA0
#define WM_ADC_DMA_CHANNEL                DMA_CH0
#define WM_ADC_DMA_IRQ                    DMA0_Channel0_IRQn
#define WM_ADC_SAMPLE_TIME                ADC_SAMPLETIME_239POINT5
#define WM_ADC_SCAN_LENGTH                5U
#define WM_ADC_DMA_FRAME_COUNT            WM_ADC_WINDOW

#define WM_AUX_SENSE_PIN                  GPIO_PIN_3
#define WM_AUX_SENSE_ADC_CHANNEL          ADC_CHANNEL_3
#define WM_AUX_SENSE_ADC_RANK             1U

#define WM_UNKNOWN_SENSE_PIN              GPIO_PIN_7
#define WM_UNKNOWN_SENSE_ADC_CHANNEL      ADC_CHANNEL_7
#define WM_UNKNOWN_SENSE_ADC_RANK         4U

#define WM_VOLTAGE_SENSE_PORT             GPIOA
#define WM_VOLTAGE_SENSE_PIN              GPIO_PIN_4
#define WM_VOLTAGE_SENSE_ADC_CHANNEL      ADC_CHANNEL_4
#define WM_VOLTAGE_SENSE_ADC_RANK         2U

#define WM_CURRENT_SENSE_PORT             GPIOA
#define WM_CURRENT_SENSE_PIN              GPIO_PIN_6
#define WM_CURRENT_SENSE_ADC_CHANNEL      ADC_CHANNEL_6
#define WM_CURRENT_SENSE_ADC_RANK         3U

#define WM_PULSE_CONTROL_PORT             GPIOB
#define WM_PULSE_CONTROL_PIN              GPIO_PIN_0
#define WM_PULSE_CONTROL_ADC_CHANNEL      ADC_CHANNEL_8
#define WM_PULSE_CONTROL_ADC_RANK         5U

_Static_assert(WM_ADC_SCAN_LENGTH == WM_RANK_COUNT &&
               WM_AUX_SENSE_ADC_RANK == WM_RANK_AUX + 1 &&
               WM_VOLTAGE_SENSE_ADC_RANK == WM_RANK_VOLTAGE + 1 &&
               WM_CURRENT_SENSE_ADC_RANK == WM_RANK_CURRENT + 1 &&
               WM_UNKNOWN_SENSE_ADC_RANK == WM_RANK_UNKNOWN + 1 &&
               WM_PULSE_CONTROL_ADC_RANK == WM_RANK_KNOB + 1, "Meter scan order");

/* RGB565 LCD. PB14 is configured as SPI1 MISO input. Panel wiring is unverified.
 * The stock image reserves a TX DMA channel but the display routines poll SPI1.
 */
#define WM_LCD_WIDTH                      320U
#define WM_LCD_HEIGHT                     240U
#define WM_LCD_SPI                        SPI1
#define WM_LCD_SPI_CLOCK_MODE             SPI_CK_PL_HIGH_PH_2EDGE
#define WM_LCD_SPI_FRAME_SIZE             SPI_FRAMESIZE_16BIT
#define WM_LCD_SPI_PORT                   GPIOB
#define WM_LCD_SPI_SCK_PIN                GPIO_PIN_13
#define WM_LCD_SPI_MISO_PIN               GPIO_PIN_14
#define WM_LCD_SPI_MOSI_PIN               GPIO_PIN_15
#define WM_LCD_CS_PORT                    GPIOB
#define WM_LCD_CS_PIN                     GPIO_PIN_12  /* Active low. */
#define WM_LCD_DC_PORT                    GPIOB
#define WM_LCD_DC_PIN                     GPIO_PIN_2   /* Low for commands. */
#define WM_LCD_SPI_DMA_PERIPH             DMA0
#define WM_LCD_SPI_DMA_CHANNEL            DMA_CH4
#define WM_LCD_SPI_DMA_IRQ                DMA0_Channel4_IRQn

/* Observed during startup. The external functions of these pins are unknown. */
#define WM_SPLASH_OUTPUT_PORT             GPIOA
#define WM_SPLASH_OUTPUT_PIN              GPIO_PIN_15  /* High until splash is drawn. */
#define WM_STARTUP_OUTPUT_PORT            GPIOA
#define WM_STARTUP_OUTPUT_PIN             GPIO_PIN_9   /* Configured before PWM starts. */
#define WM_BOARD_INPUT_PORT               GPIOB
#define WM_BOARD_INPUT_PIN                GPIO_PIN_4   /* Floating input. */

/* Servo-style PWM. TIMER0 runs at 1 MHz with a 72 MHz timer clock. */
#define WM_PULSE_OUTPUT_PORT              GPIOA
#define WM_PULSE_OUTPUT_PIN               GPIO_PIN_8
#define WM_PULSE_OUTPUT_TIMER             TIMER0
#define WM_PULSE_OUTPUT_CHANNEL           TIMER_CH_0
#define WM_PULSE_OUTPUT_PRESCALER         71U
#define WM_PULSE_OUTPUT_AUTO_RELOAD       19999U
#define WM_PULSE_OUTPUT_INITIAL_US        WM_PULSE_MIN_US

/* TIMER2 CH1 toggles the alert GPIO in software and CH2 sequences tones.
 * The stock CH3 callback table appears empty. Measurements run on SysTick.
 */
#define WM_ALERT_OUTPUT_PORT              GPIOB
#define WM_ALERT_OUTPUT_PIN               GPIO_PIN_11
#define WM_COMPARE_TIMER                  TIMER2
#define WM_COMPARE_TIMER_IRQ              TIMER2_IRQn
#define WM_COMPARE_TIMER_PRESCALER        47U
#define WM_COMPARE_TIMER_AUTO_RELOAD      59999U
#define WM_ALERT_TOGGLE_CHANNEL           TIMER_CH_1
#define WM_ALERT_SEQUENCE_CHANNEL         TIMER_CH_2
#define WM_PERIODIC_TASK_CHANNEL          TIMER_CH_3

/* Legacy aliases for the stock startup path until the runtime switches
 * to the mirrored settings driver. Only that old path uses page 13. */
#define WM_FLASH_PAGE_SIZE               WM_SETTINGS_PAGE_SIZE
#define WM_APPLICATION_FLASH_ADDRESS     0x08009000UL
#define WM_CALIBRATION_FLASH_ADDRESS     0x08003400UL
#define WM_SETTINGS_FLASH_ADDRESS        WM_SETTINGS_MAIN_ADDRESS
#define WM_CALIBRATION_ID_ADDRESS        0x1FFFF7ACUL

_Static_assert(WM_CALIBRATION_FLASH_ADDRESS % WM_FLASH_PAGE_SIZE == 0, "Calibration page");
_Static_assert(WM_SETTINGS_FLASH_ADDRESS % WM_FLASH_PAGE_SIZE == 0, "Settings page");

#endif /* WM_HARDWARE_H */
