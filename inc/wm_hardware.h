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

/* Each DMA half holds one normal scan or 15 fast PA4/PA6 scans. Normal
 * ranks below are one-based. PA3 and PA7 remain unidentified.
 */
#define WM_ADC_PERIPH                     ADC0
#define WM_ADC_DMA_PERIPH                 DMA0
#define WM_ADC_DMA_CHANNEL                DMA_CH0
#define WM_ADC_DMA_IRQ                    DMA0_Channel0_IRQn
#define WM_ADC_SAMPLE_TIME                ADC_SAMPLETIME_239POINT5
#define WM_ADC_SCAN_LENGTH                5U

/* The internal CH0 reference paces ADC0 at one rising edge per pair.
 * The 72 MHz timer and 12 MHz ADC clocks are shared across all builds.
 * At 200 kHz the parallel conversions leave 6 ADC clocks before the
 * next trigger, before accounting for trigger latency. */
#define WM_FAST_TIMER                     TIMER2
#define WM_FAST_TIMER_HZ                  72000000U
#define WM_FAST_SAMPLE_TIME(hz)           (WM_FAST_SHORT_SAMPLE(hz) ? ADC_SAMPLETIME_41POINT5 : ADC_SAMPLETIME_71POINT5)

/* Check the shortest period for each acquisition window. */
#define WM_FAST_SCAN_NS(hz) (WM_FAST_CURRENT_DELAY_NS(hz) + WM_FAST_CONVERSION_NS(hz))
_Static_assert(WM_FAST_SCAN_NS(50000U) < 20000U && WM_FAST_SCAN_NS(100000U) < 10000U &&
               (!WM_FAST_200KHZ || WM_FAST_SCAN_NS(200000U) < 5000U),
               "Fast ADC conversions must finish within a timer period");

/* PA3 failed the USB VBUS presence test. Raw ADC counts were about 3262
 * on USB alone, 3300 with USB and 24 V, and 3269 on 24 V alone. */
#define WM_AUX_SENSE_PIN                  GPIO_PIN_3
#define WM_AUX_SENSE_ADC_CHANNEL          ADC_CHANNEL_3
#define WM_AUX_SENSE_ADC_RANK             1U

/* PA7 rose from about 208 to 270 counts as the Atorch load went from
 * off to 5 A at 24 V. Its source is unconfirmed. Keep it diagnostic. */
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

/* RGB565 LCD. SPI1 transmits rows through DMA0 CH4. PB14 remains an input.
 * Verify continuous chip select and sustained 18 MHz writes on the board.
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

/* Dormant tone generator. PB11 stays low. Fast mode owns TIMER2 exclusively. */
#define WM_ALERT_OUTPUT_PORT              GPIOB
#define WM_ALERT_OUTPUT_PIN               GPIO_PIN_11
#define WM_COMPARE_TIMER                  TIMER2
#define WM_COMPARE_TIMER_IRQ              TIMER2_IRQn
#define WM_COMPARE_TIMER_PRESCALER        47U
#define WM_COMPARE_TIMER_AUTO_RELOAD      59999U
#define WM_ALERT_TOGGLE_CHANNEL           TIMER_CH_1
#define WM_ALERT_SEQUENCE_CHANNEL         TIMER_CH_2

/* HID loader handoff. The only application writes use middle/settings_flash.h. */
#define WM_APPLICATION_FLASH_ADDRESS     0x08009000UL

#endif /* WM_HARDWARE_H */
