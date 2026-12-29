#ifndef WM150_CONFIG_H
#define WM150_CONFIG_H

/* 0 = antialiased Roboto 16 and native Roboto 64.
 * 1 = one-bit Roboto 16, expanded 4x for the large readings to save flash. */
#ifndef WM_COMPACT_FONTS
#define WM_COMPACT_FONTS 0
#endif

/* PC STREAM MODE. These switches only choose the bare start_fast default.
 * Explicit rates from 10 to 100 kHz work in every build. The experimental
 * 200 kHz default requires simultaneous sampling. */
#ifndef WM_FAST_100KHZ
#define WM_FAST_100KHZ 0
#endif

#ifndef WM_FAST_200KHZ
#define WM_FAST_200KHZ 0
#endif

#ifndef WM_FAST_DUAL_ADC
#define WM_FAST_DUAL_ADC WM_FAST_200KHZ
#endif

#if (WM_FAST_100KHZ != 0 && WM_FAST_100KHZ != 1) || \
    (WM_FAST_200KHZ != 0 && WM_FAST_200KHZ != 1) || \
    (WM_FAST_DUAL_ADC != 0 && WM_FAST_DUAL_ADC != 1)
#error "Fast streaming switches must be 0 or 1"
#endif
#if WM_FAST_100KHZ && WM_FAST_200KHZ
#error "Select only one fast streaming default"
#endif
#if WM_FAST_200KHZ && !WM_FAST_DUAL_ADC
#error "200 kHz requires dual ADC sampling"
#endif

#endif /* WM150_CONFIG_H */
