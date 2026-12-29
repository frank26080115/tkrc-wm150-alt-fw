/*
 * This string identifies the application firmware running on the meter. The splash screen,
 * version command and PC stream header all read the same value so they agree about the
 * installed version. Keep the product name and other descriptive text in the code that
 * displays it.
 */

#include "version.h"

const char firmware_version[] = "v2.2";
