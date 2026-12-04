/*
 * ADC0 scan and DMA driver, plus conversion of ADC samples to measurements.
 * Port ADC channel setup, hardware calibration, DMA startup and callbacks,
 * and the sample averaging and scaling routines. Keep the factory calibration
 * sequence and its flash saves in application code.
 */

#include "middle/adc.h"
