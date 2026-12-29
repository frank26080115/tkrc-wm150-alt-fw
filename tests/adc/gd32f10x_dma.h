#ifndef WM150_TEST_ADC_DMA_H
#define WM150_TEST_ADC_DMA_H

/* Host DMA0 channel 0 with native-width pointers for both endpoints. */
#include "gd32f10x.h"

enum { DMA0, DMA_CH0, DMA_PERIPHERAL_WIDTH_16BIT, DMA_MEMORY_WIDTH_16BIT,
       DMA_PERIPHERAL_WIDTH_32BIT, DMA_MEMORY_WIDTH_32BIT,
       DMA_PERIPH_INCREASE_DISABLE, DMA_MEMORY_INCREASE_ENABLE,
       DMA_PERIPHERAL_TO_MEMORY, DMA_PRIORITY_ULTRA_HIGH };
enum { DMA_FLAG_G = 1, DMA_FLAG_FTF = 2, DMA_FLAG_HTF = 4, DMA_FLAG_ERR = 8 };
enum { DMA_INT_FTF = 2, DMA_INT_HTF = 4, DMA_INT_ERR = 8 };
typedef struct
{
    uintptr_t periph_addr, memory_addr;
    unsigned periph_width, periph_inc, memory_width, memory_inc;
    unsigned number, direction, priority;
} dma_parameter_struct;

extern uint32_t dma_flags, dma_remaining, dma_interrupts;
extern unsigned dma_enabled, dma_circular;
#define DMA_INTF(periph) dma_flags
#define DMA_CHCNT(periph, channel) dma_remaining
#define dma_channel_enable(periph, channel) (dma_enabled = 1U)
#define dma_channel_disable(periph, channel) (dma_enabled = 0U)
#define dma_circulation_enable(periph, channel) (dma_circular = 1U)
#define dma_interrupt_enable(periph, channel, flags) (dma_interrupts |= (flags))
#define dma_interrupt_disable(periph, channel, flags) (dma_interrupts &= ~(flags))

void dma_deinit(unsigned periph, unsigned channel);
void dma_init(unsigned periph, unsigned channel, dma_parameter_struct *config);
void dma_interrupt_flag_clear(unsigned periph, unsigned channel, uint32_t flags);

#endif /* WM150_TEST_ADC_DMA_H */
