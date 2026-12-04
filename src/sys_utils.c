/*
 * Runtime timekeeping and interrupt dispatch. Port the SysTick tick and delay
 * routines, NVIC priority helpers, and timer interrupt dispatch here.
 * The platform startup vector table provides the IRQ entry points.
 */

#include "sys_utils.h"
