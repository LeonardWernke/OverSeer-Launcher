/*
 * Entry points of the monitor. The installer writes two jumps into the vector table of the app:
 *
 *   level 1 (interrupts and exceptions) on core 0 -> mon_level1, which goes on to the app's own handler
 *   NMI                                          -> mon_nmi
 *
 * mon_level1 only starts the timer. That cannot be done earlier, because the start code of the app
 * takes all interrupt sources away.
 */
#define TIMER1_1      0x3FF60000    /* Timer 1 of group 1: the last one that ESP-IDF and Arduino hand out */
#define CONFIG        0x24
#define ALARM_LO      0x34
#define ALARM_HI      0x38
#define LOAD_LO       0x3C
#define LOAD_HI       0x40
#define LOAD          0x44
#define INT_ENA       0x98
#define INT_ST        0xA0
#define INT_CLR       0xA4
#define INT_ST_T1     1
#define OPTIONS0      0x3FF48000    /* RTC_CNTL_OPTIONS0_REG: bit 1 stops core 1, if touch_down() prepared it */
#define GPIO_STATUS1  0x3FF44050    /* Bit 1: the app has selected the touch chip */
#define PRO_MAP       0x3FF00150    /* DPORT_PRO_TG1_T1_LEVEL_INT_MAP_REG */
#define NMI_LINE      14
#define ON            0xE00A0C00    /* On, up, start again at the alarm, 80 MHz / 80, level, alarm */
#define TICK          5000          /* 5 ms, PAUSE_US in monitor.c */

/* Places in mon_nmi_data */
#define KEEP_A2       0
#define KEEP_A3       4
#define BUSY          8
#define ARMED         12            /* A finger is down in the browser */
#define CORE1         16            /* OPTIONS0 as it was */
#define STOPPED       20

    .section .head, "ax"
    .global mon_head
    .align  4
mon_head:
    .ascii  "SEERMON1"
    .word   mon_level1
    .word   mon_nmi
    .global mon_app_level1
mon_app_level1:                     /* The installer writes the address of the app's handler here */
    .word   0
    .word   mon_net                 /* For the module inside the app */
    .global mon_touch
mon_touch:                          /* The installer writes here how the touch chip measures. 0: no touch */
    .word   0, 0

    .text
    .literal_position
    .align  4
    /* a0 is free: the vector saved it. rsil keeps other levels out while the scratch registers are in use. */
mon_level1:
    rsil    a0, 6
    wsr     a2, MISC0
    movi    a2, TIMER1_1
    l32i    a2, a2, CONFIG
    bgez    a2, .Larm               /* Bit 31: the timer runs */
    movi    a2, TIMER1_1
    l32i    a2, a2, INT_ST
    bbsi    a2, 1, .Lagain          /* A tick waits, but no NMI runs on this core: its edge got lost */
.Lon:
    rsr     a2, MISC0
    wsr     a0, PS
    rsync
    l32r    a0, mon_app_level1
    jx      a0
.Larm:
    wsr     a3, MISC1
    movi    a2, mon_ready
    movi    a3, 0
    s32i    a3, a2, 0
    movi    a2, mon_nmi_data
    s32i    a3, a2, BUSY
    s32i    a3, a2, ARMED
    j       .Lset
.Lagain:
    wsr     a3, MISC1
.Lset:
    movi    a2, PRO_MAP
    movi    a3, NMI_LINE
    s32i    a3, a2, 0
    movi    a2, TIMER1_1
    movi    a3, 0
    s32i    a3, a2, LOAD_LO
    s32i    a3, a2, LOAD_HI
    s32i    a3, a2, LOAD
    s32i    a3, a2, ALARM_HI
    movi    a3, TICK
    s32i    a3, a2, ALARM_LO
    memw
    l32i    a3, a2, INT_ENA         /* The watchdog of the app has a bit in here too */
    srli    a3, a3, 2
    slli    a3, a3, 2
    addi    a3, a3, 2
    wsr     a0, MISC2
    l32i    a0, a2, INT_ENA
    extui   a0, a0, 0, 1
    add     a3, a3, a0
    rsr     a0, MISC2
    s32i    a3, a2, INT_ENA
    movi    a3, 2
    s32i    a3, a2, INT_CLR
    movi    a3, ON
    s32i    a3, a2, CONFIG
    memw
    rsr     a3, MISC1
    j       .Lon

    /* The C code uses only the 16 registers in view (call0 ABI) and no hardware loops. PS.EXCM stays
     * set, so it causes no window exceptions, and nothing of the app moves. */
    .align  4
mon_nmi:
    /* Nothing masks an NMI, not even an NMI. A second one goes back at once. It changes the return
     * registers of the level, so the first one keeps them in memory. */
    movi    a0, mon_nmi_data
    s32i    a2, a0, KEEP_A2
    l32i    a2, a0, BUSY
    bnez    a2, .Lsecond
    s32i    a3, a0, KEEP_A3
    l32i    a2, a0, ARMED
    beqz    a2, .Lkeep
    /* A finger is down, and the app may be asking the touch chip right now: core 1 stops first */
    movi    a3, OPTIONS0
    l32i    a2, a3, 0
    bbsi    a2, 1, .Lstopped        /* By the last run, which is on its way out, or by the app itself */
    addi    a2, a2, 2
    s32i    a2, a3, 0
    memw
    addi    a2, a2, -2
.Lstopped:
    s32i    a2, a0, STOPPED
    /* On the way out of the last run? Then the registers of the app are still in mon_regs. */
    rsr.epc7 a2
    movi    a3, .Lleave
    bltu    a2, a3, .Lfresh
    movi    a3, .Lleave_end
    bltu    a2, a3, .Lagain_run
.Lfresh:
    l32i    a2, a0, STOPPED
    s32i    a2, a0, CORE1
.Lkeep:
    l32i    a2, a0, KEEP_A2
    l32i    a3, a0, KEEP_A3
    movi    a0, mon_regs
    s32i    a1, a0, 4
    s32i    a2, a0, 8
    s32i    a3, a0, 12
    s32i    a4, a0, 16
    s32i    a5, a0, 20
    s32i    a6, a0, 24
    s32i    a7, a0, 28
    s32i    a8, a0, 32
    s32i    a9, a0, 36
    s32i    a10, a0, 40
    s32i    a11, a0, 44
    s32i    a12, a0, 48
    s32i    a13, a0, 52
    s32i    a14, a0, 56
    s32i    a15, a0, 60
    rsr     a2, SAR
    s32i    a2, a0, 0
    rsr.excsave7 a2
    s32i    a2, a0, 64
    rsr.epc7 a2
    s32i    a2, a0, 68
    rsr.eps7 a2
    s32i    a2, a0, 72
.Lagain_run:
    movi    a2, 1
    movi    a3, mon_nmi_data
    s32i    a2, a3, BUSY
    memw
    movi    a2, 1 << NMI_LINE       /* The line works on edges: the core keeps the request until this */
    wsr     a2, INTCLEAR
    movi    a1, mon_stack_top
    call0   mon_tick
    movi    a0, mon_nmi_data
    movi    a2, 0
    s32i    a2, a0, BUSY
    /* From here to the end a new NMI does not return: it starts again at .Lagain_run. So nothing in
     * this part may change mon_regs. */
.Lleave:
    memw
    /* What came while BUSY was set went back at once and must not get lost */
    l32i    a2, a0, ARMED
    beqz    a2, .Lnothing
    movi    a2, GPIO_STATUS1
    l32i    a2, a2, 0
    bbsi    a2, 1, .Lagain_run
    movi    a2, TIMER1_1
    l32i    a2, a2, INT_ST
    bbsi    a2, INT_ST_T1, .Lagain_run
.Lnothing:
    movi    a0, mon_regs
    l32i    a2, a0, 0
    wsr     a2, SAR
    l32i    a1, a0, 4
    l32i    a4, a0, 16
    l32i    a5, a0, 20
    l32i    a6, a0, 24
    l32i    a7, a0, 28
    l32i    a8, a0, 32
    l32i    a9, a0, 36
    l32i    a10, a0, 40
    l32i    a11, a0, 44
    l32i    a12, a0, 48
    l32i    a13, a0, 52
    l32i    a14, a0, 56
    l32i    a15, a0, 60
    l32i    a2, a0, 64
    wsr.excsave7 a2
    l32i    a2, a0, 68
    wsr.epc7 a2
    l32i    a2, a0, 72
    wsr.eps7 a2
    movi    a3, mon_nmi_data
    l32i    a2, a3, ARMED
    beqz    a2, .Lrunning
    l32i    a2, a3, CORE1           /* Core 1 goes on */
    movi    a3, OPTIONS0
    s32i    a2, a3, 0
    memw
.Lrunning:
    l32i    a2, a0, 8
    l32i    a3, a0, 12
    rsr.excsave7 a0
    rfi     7
.Lleave_end:
.Lsecond:
    movi    a2, 1 << NMI_LINE
    wsr     a2, INTCLEAR
    l32i    a2, a0, KEEP_A2
    rsr.excsave7 a0
    rfi     7
