/*
 * GPIO, alternate-function, and timer operations. Port the GPIO configuration
 * and bit-write helpers and the TIMER0 PWM and TIMER2 compare register helpers
 * here. Application policy determines pulse width and tone sequences.
 */

#include "middle/io_utils.h"
