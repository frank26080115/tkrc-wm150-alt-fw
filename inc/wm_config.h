#ifndef WM150_CONFIG_H
#define WM150_CONFIG_H

/* 0 = antialiased Roboto 16 and native Roboto 64.
 * 1 = one-bit Roboto 16, expanded 4x for the large readings to save flash. */
#ifndef WM_COMPACT_FONTS
#define WM_COMPACT_FONTS 0
#endif

/* PC STREAM MODE uses ADC0 for voltage and ADC1 for current. Set to 0
 * to compare against the old sequential ADC0 scan. Normal metering
 * always uses the five-rank ADC0 scan. */
#ifndef WM_FAST_DUAL_ADC
#define WM_FAST_DUAL_ADC 1
#endif

/* Only the bare start_fast rate changes here. Explicit rates from 10 to
 * 100 kHz work in every build. The 200 kHz experiment requires both ADCs. */
#ifndef WM_FAST_100KHZ
#define WM_FAST_100KHZ 0
#endif

#ifndef WM_FAST_200KHZ
#define WM_FAST_200KHZ 0
#endif

#if (WM_FAST_100KHZ != 0 && WM_FAST_100KHZ != 1) || (WM_FAST_200KHZ != 0 && WM_FAST_200KHZ != 1) ||                    \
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
