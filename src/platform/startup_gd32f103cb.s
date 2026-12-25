/* GNU Cortex-M3 startup for the WM150 application at 0x08009000. */

.syntax unified
.cpu cortex-m3
.thumb

.section .text.Reset_Handler, "ax", %progbits
.global Reset_Handler
.type Reset_Handler, %function
.thumb_func
Reset_Handler:
    cpsid i
    movs r0, #0
    msr control, r0
    msr basepri, r0
    isb
    ldr r0, =__stack_top
    msr msp, r0

    ldr r0, =__data_load
    ldr r1, =__data_start
    ldr r2, =__data_end
.Lcopy_data:
    cmp r1, r2
    bhs .Lstart_bss
    ldr r3, [r0], #4
    str r3, [r1], #4
    b .Lcopy_data

.Lstart_bss:
    ldr r1, =__bss_start
    ldr r2, =__bss_end
    movs r3, #0
.Lzero_bss:
    cmp r1, r2
    bhs .Lstart_c
    str r3, [r1], #4
    b .Lzero_bss

.Lstart_c:
    bl SystemInit
    cpsie f
    cpsie i
    bl main
    b Default_Handler
.size Reset_Handler, . - Reset_Handler
.ltorg

.section .text.Default_Handler, "ax", %progbits
.type Default_Handler, %function
.thumb_func
Default_Handler:
    b .
.size Default_Handler, . - Default_Handler

/* Each weak vector can be overridden by a strong C interrupt handler. */
.macro vector handler
    .word \handler
    .weak \handler
    .thumb_set \handler, Default_Handler
.endm

.section .isr_vector, "a", %progbits
.balign 512
.global __vector_table
.type __vector_table, %object
__vector_table:
    .word __stack_top
    .word Reset_Handler
    vector NMI_Handler
    vector HardFault_Handler
    vector MemManage_Handler
    vector BusFault_Handler
    vector UsageFault_Handler
    .word 0, 0, 0, 0
    vector SVC_Handler
    vector DebugMon_Handler
    .word 0
    vector PendSV_Handler
    vector SysTick_Handler

    /* Device IRQ order follows the GD32F10X_MD CMSIS header. */
    vector WWDGT_IRQHandler
    vector LVD_IRQHandler
    vector TAMPER_IRQHandler
    vector RTC_IRQHandler
    vector FMC_IRQHandler
    vector RCU_IRQHandler
    vector EXTI0_IRQHandler
    vector EXTI1_IRQHandler
    vector EXTI2_IRQHandler
    vector EXTI3_IRQHandler
    vector EXTI4_IRQHandler
    vector DMA0_Channel0_IRQHandler
    vector DMA0_Channel1_IRQHandler
    vector DMA0_Channel2_IRQHandler
    vector DMA0_Channel3_IRQHandler
    vector DMA0_Channel4_IRQHandler
    vector DMA0_Channel5_IRQHandler
    vector DMA0_Channel6_IRQHandler
    vector ADC0_1_IRQHandler
    vector USBD_HP_CAN0_TX_IRQHandler
    vector USBD_LP_CAN0_RX0_IRQHandler
    vector CAN0_RX1_IRQHandler
    vector CAN0_EWMC_IRQHandler
    vector EXTI5_9_IRQHandler
    vector TIMER0_BRK_IRQHandler
    vector TIMER0_UP_IRQHandler
    vector TIMER0_TRG_CMT_IRQHandler
    vector TIMER0_Channel_IRQHandler
    vector TIMER1_IRQHandler
    vector TIMER2_IRQHandler
    vector TIMER3_IRQHandler
    vector I2C0_EV_IRQHandler
    vector I2C0_ER_IRQHandler
    vector I2C1_EV_IRQHandler
    vector I2C1_ER_IRQHandler
    vector SPI0_IRQHandler
    vector SPI1_IRQHandler
    vector USART0_IRQHandler
    vector USART1_IRQHandler
    vector USART2_IRQHandler
    vector EXTI10_15_IRQHandler
    vector RTC_Alarm_IRQHandler
    vector USBD_WKUP_IRQHandler
    .word 0, 0, 0, 0, 0
    vector EXMC_IRQHandler
.size __vector_table, . - __vector_table

/* Read-only application identity for HID v4. The linker supplies the load
 * length and the build fills the final word with the image CRC32. */
.section .wm_image, "a", %progbits
.balign 4
    .ascii "WMF1W150"
    .word __image_length
    .word 0

.section .note.GNU-stack, "", %progbits
