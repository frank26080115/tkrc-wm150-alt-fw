/*
 * Internal flash access and persistent records. Port the record readers and
 * writers with the FMC lock, status, page-erase, and halfword-program helpers
 * they use. Board record addresses come from wm_hardware.h.
 */

#include "middle/flash.h"
