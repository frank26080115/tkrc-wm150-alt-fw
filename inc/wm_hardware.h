#ifndef WM_HARDWARE_H
#define WM_HARDWARE_H

/* Board pin assignments, peripheral mappings, and persistent flash addresses. */

#include "gd32f10x_adc.h"
#include "gd32f10x_dma.h"
#include "gd32f10x_gpio.h"
#include "gd32f10x_spi.h"
#include "gd32f10x_timer.h"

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
#define WM_ADC_DMA_FRAME_COUNT            64U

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

/* RGB565 LCD. PB14 is configured as SPI1 MISO input. Panel wiring is unverified.
 * The display routines poll SPI1. Firmware also initializes a TX DMA channel.
 */
#define WM_LCD_WIDTH                      320U
#define WM_LCD_HEIGHT                     240U
#define WM_LCD_SPI                        SPI1
#define WM_LCD_SPI_CLOCK_MODE             SPI_CK_PL_HIGH_PH_2EDGE
#define WM_LCD_SPI_FRAME_SIZE             SPI_FRAMESIZE_16BIT
#define WM_LCD_SPI_PORT                   GPIOB
#define WM_LCD_SPI_SCK_PIN                GPIO_PIN_13
#define WM_LCD_SPI_MOSI_PIN               GPIO_PIN_15
#define WM_LCD_CS_PORT                    GPIOB
#define WM_LCD_CS_PIN                     GPIO_PIN_12  /* Active low. */
#define WM_LCD_DC_PORT                    GPIOB
#define WM_LCD_DC_PIN                     GPIO_PIN_2   /* Low for commands. */
#define WM_LCD_SPI_DMA_PERIPH             DMA0
#define WM_LCD_SPI_DMA_CHANNEL            DMA_CH4
#define WM_LCD_SPI_DMA_IRQ                DMA0_Channel4_IRQn

/* Servo-style PWM. TIMER0 runs at 1 MHz with a 72 MHz timer clock. */
#define WM_PULSE_OUTPUT_PORT              GPIOA
#define WM_PULSE_OUTPUT_PIN               GPIO_PIN_8
#define WM_PULSE_OUTPUT_TIMER             TIMER0
#define WM_PULSE_OUTPUT_CHANNEL           TIMER_CH_0
#define WM_PULSE_OUTPUT_PRESCALER         71U
#define WM_PULSE_OUTPUT_AUTO_RELOAD       19999U
#define WM_PULSE_OUTPUT_INITIAL_US        1000U

/* TIMER2 CH1 toggles the alert GPIO in software. CH2 sequences tones and
 * CH3 dispatches periodic tasks. These are compare interrupts.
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

/* Internal flash addresses used by the manufacturer firmware. */
#define WM_APPLICATION_FLASH_ADDRESS     0x08009000UL
#define WM_CALIBRATION_FLASH_ADDRESS     0x08003400UL
#define WM_SETTINGS_FLASH_ADDRESS        0x0801F800UL

#endif /* WM_HARDWARE_H */
