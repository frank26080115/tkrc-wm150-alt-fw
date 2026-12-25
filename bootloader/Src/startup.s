/* GNU Cortex-M3 startup for the GD32F103CBT6 HID bootloader. */
.syntax unified
.cpu cortex-m3
.thumb

.section .isr_vector, "a", %progbits
.balign 512
.global boot_vectors
boot_vectors:
    .word _estack, Reset_Handler
    .rept 5
    .word Default_Handler
    .endr
    .word 0, 0, 0, 0
    .word Default_Handler, Default_Handler, 0, Default_Handler
    .word SysTick_Handler
    .rept 20
    .word Default_Handler
    .endr
    .word USBD_LP_CAN0_RX0_IRQHandler
    .rept 22
    .word Default_Handler
    .endr
    .word 0, 0, 0, 0, 0
    .word Default_Handler

.section .text.Reset_Handler, "ax", %progbits
.global Reset_Handler
.type Reset_Handler, %function
.thumb_func
Reset_Handler:
    cpsid i
    ldr r0, =0xe000ed08
    ldr r1, =boot_vectors
    str r1, [r0]
    dsb
    isb

    ldr r0, =_sidata
    ldr r1, =_sdata
    ldr r2, =_edata
1:
    cmp r1, r2
    bhs 2f
    ldr r3, [r0], #4
    str r3, [r1], #4
    b 1b
2:
    ldr r1, =_sbss
    ldr r2, =_ebss
    movs r3, #0
3:
    cmp r1, r2
    bhs 4f
    str r3, [r1], #4
    b 3b
4:
    cpsie i
    bl main
    b Default_Handler
.size Reset_Handler, . - Reset_Handler
.ltorg

/* From here on no code can reference the bootloader's stack frame. */
.global boot_jump
.type boot_jump, %function
.thumb_func
boot_jump:
    msr msp, r0
    isb
    cpsie i
    bx r1
.size boot_jump, . - boot_jump

.type Default_Handler, %function
.thumb_func
Default_Handler:
    b .
.size Default_Handler, . - Default_Handler

.section .note.GNU-stack, "", %progbits
