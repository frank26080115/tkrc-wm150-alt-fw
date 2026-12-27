#ifndef WM150_CONFIG_H
#define WM150_CONFIG_H

/* 0 = antialiased Roboto 16 and native Roboto 64.
 * 1 = one-bit Roboto 16, expanded 4x for the large readings to save flash. */
#ifndef WM_COMPACT_FONTS
#define WM_COMPACT_FONTS 0
#endif

/* PC STREAM MODE only. 0 = 50 kHz per channel, 1 = experimental 100 kHz.
 * Both rates use start_fast and the same four-byte voltage/current pairs. */
#ifndef WM_FAST_100KHZ
#define WM_FAST_100KHZ 0
#endif

#if WM_FAST_100KHZ != 0 && WM_FAST_100KHZ != 1
#error "WM_FAST_100KHZ must be 0 or 1"
#endif

#endif /* WM150_CONFIG_H */
