/*
 * App monitor: shows the screen of a finished app and can end the app, without a change in its code.
 *
 * Runs on core 0 every 5 ms as a non-maskable interrupt, above everything an app can do. It must not
 * call or touch anything of the app: no flash, no heap, no RTOS. Only its own memory and registers.
 * The app's interrupts wait meanwhile, and code in this memory is slow. So each run does one small
 * piece of work, and the time to the next run counts from its end.
 *
 * While nobody watches it looks at two lines and returns:
 *   UART RX low for 50 ms (a "break" from the PC): somebody watches. Output goes to UART0.
 *   BOOT button down for 4 s: back to OverSeer.
 *
 * While somebody watches, it reads the memory of the display a row at a time, whenever the bus is
 * idle, and sends the rows that changed. It borrows the SPI unit whose pins the display is wired to and puts
 * every register back. The other core stands still during a read.
 *
 * Output: A5 5A | type | row | length, 2 bytes | data | Fletcher-16 of type to data, 2 bytes. Low byte first.
 *   'R' a row: 0 or 1 for a wide picture, then packed as in live_logic.c
 *   'S' state, twice a second: version, MADCTL, wide, 1 = the app keeps the bus busy, 1 = takes touches
 * Input: 'k' at least every 3 s, 'x' back to OverSeer, 'a' 'w' 'u' picture automatic, wide, upright,
 *   'f' send all rows again.
 *
 * Touch: 't' and three bytes with the highest bit set, 7 bits of each count, the lowest first: x (9 bits) and y
 * (9 bits) in the picture, 1 = down. Works if the installer has filled in mon_touch. While a finger is down, this
 * code also runs when the app selects the touch chip, and answers in its place (touch_run()).
 *
 * With the module of app_net/ in the app, output and input go through mon_net instead, to the app's Wi-Fi. The
 * rows then go into the app's memory as the display sends them, and the module packs them: its code runs from
 * the cache and is much faster, and the app's interrupts do not wait for it.
 */
#include <stdbool.h>
#include <stdint.h>
#include "board_cyd_2432s024r.h"
#include "soc/dport_reg.h"
#include "soc/gpio_reg.h"
#include "soc/io_mux_reg.h"
#include "soc/pcnt_reg.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/spi_reg.h"
#include "soc/timer_group_reg.h"
#include "soc/uart_reg.h"
#include "touch_chip.h"

#define VERSION     1U
#define PAUSE_US    5000U          /* While nobody watches. Also in vectors.S */
#define PAUSE_WATCHED_US 1000U     /* The app gets at least this, and at least as much as a run took */
#define PAUSE_BUSY_US 250U         /* The app uses the display: look again soon */
#define BUDGET_US   900U           /* No new piece after this time in one run */
#define BREAK_US    50000U
#define LONG_BREAK_US 2000000U
#define BOOT_US     4000000U
#define LEAVE_US    3000000U
#define STATE_US    500000U
#define FORCE_US    25000U         /* A display that is never at rest is read anyway */
#define BUSY_US     150000U
#define HELD_US     1500000U       /* A finger that the viewer does not confirm for so long goes up */
#define PIECE       112U           /* Pixels to pack in one run */
/* 80 MHz / 3 = 26.7 MHz, or / 4 = 20 MHz if a row reads differently that way. On the board 40 MHz read wrong. */
#define CLOCK(n) ((((n) - 1U) << SPI_CLKCNT_N_S) | (((n) / 2U - 1U) << SPI_CLKCNT_H_S) | (((n) - 1U) << SPI_CLKCNT_L_S))
#define CHECKS      32U            /* So many rows are read both ways at first, then one after as many runs */
#define LONG_SIDE   320U
#define PIXELS      (240U * 320U)
#define FIFO        120U
#define STEP        8U             /* While nothing changes, only one row of this many is looked at */
#define GAP         4U             /* So many equal rows in a line end a change */
#define BAUD        921600U

#define PIN_SCLK RLP_LCD_PIN_SCLK
#define PIN_MOSI RLP_LCD_PIN_MOSI
#define PIN_MISO RLP_LCD_PIN_MISO
#define PIN_CS   RLP_LCD_PIN_CS
#define PIN_DC   RLP_LCD_PIN_DC
#define PIN_RX   3U
#define MUX_SCLK IO_MUX_GPIO14_REG
#define MUX_MOSI IO_MUX_GPIO13_REG
#define MUX_MISO IO_MUX_GPIO12_REG
#define MUX_CS   IO_MUX_GPIO15_REG
#define MUX_DC   IO_MUX_GPIO2_REG
#define MUX_TCS  IO_MUX_GPIO33_REG
#define GPIO_OUT_SIGNAL 256U
_Static_assert(PIN_SCLK == 14 && PIN_MOSI == 13 && PIN_MISO == 12 && PIN_CS == 15 && PIN_DC == 2 &&
               RLP_TOUCH_PIN_CS == 33, "The MUX_ names above must match the pins");

#define HIGH(p) REG_WRITE(GPIO_OUT_W1TS_REG, 1UL << (p))
#define LOW(p)  REG_WRITE(GPIO_OUT_W1TC_REG, 1UL << (p))
#define IN(p)   ((REG_READ(GPIO_IN_REG) >> (p)) & 1U)

/* The bootloader counts quick restarts here and goes to the launcher after the fifth
 * (bootloader_components/launcher_return). The second word tells the launcher that it was wanted. */
#define NOTE_REG   RTC_CNTL_STORE0_REG
#define NOTE_FULL  ((0xC7UL << 24) | (0xFUL << 20) | 0U)
#define ASKED_ADDR 0x50001FC0UL    /* RTC slow memory: both cores of the launcher can read it */
#define ASKED_MARK 0x4B434142UL    /* "BACK" */

#define SLOW __attribute__((section(".slow,\"aw\",@nobits#")))

uint32_t mon_regs[19];
/* None of these is volatile: vectors.S and the module never run while the C code here does */
uint32_t mon_ready;       /* vectors.S clears it before the first run, and `busy` and `armed` */
struct { uint32_t keep_a2, keep_a3, busy, armed, core1, stopped; } mon_nmi_data;
/* How the touch chip measures along the 320 and the 240 pixels of the panel: the value at 0 in 12 bits, bit 15 of
 * the first word if X of the chip runs along the short side, and from bit 16 the step per pixel, times 256 */
extern const uint32_t mon_touch[2];

static struct {
    uint32_t rx_low, boot_low, quiet, state_wait, busy; /* Microseconds */
    uint32_t since;                /* From the last run to this one */
    uint32_t clkdiv, conf0, int_ena;
    uint32_t spi[4];
    uint32_t sum_a, sum_b, hash;
    uint32_t touch, held;          /* The bits of a 't' so far. Microseconds since the last one */
    uint16_t out_len, out_at;      /* The part that is being sent */
    uint16_t in_len;               /* Bytes in the part that is being filled */
    uint16_t row, col, hit, heal;
    uint8_t  block, turn, miss;
    enum { LOOK, UP, DOWN } way;
    uint8_t  force;                /* 0 automatic, 1 wide, 2 upright */
    uint8_t  madctl;
    uint8_t  checks;
    uint8_t  touch_left;           /* So many bytes of a 't' are still to come */
    uint8_t  fill;                 /* Number of the part that is being filled */
    bool     slow;                 /* Only 20 MHz reads right */
    bool     watched, wide, send_state, full, boot_up, packing;
} m;
/* The module inside the app (app_net/module.c) watches through this instead of UART0. Both run on core 0.
 * It takes the output from the places below. A place is one word, 'R' or 'S'
 * in the lowest byte, and for 'R' the pixels with 3 bytes each. */
struct { uint32_t on, ring, places, wr, rd, key; } mon_net;

static bool net;
static uint16_t sums[LONG_SIDE] SLOW;
#define HEAD 6U
/* Never touch the memory of the app while core 1 stands still: it can stand in the middle of an atomic access
 * (s32c1i) and keep the bus, and then this core waits for ever. So the rows for Wi-Fi wait here for the module.
 * Without Wi-Fi the two packets for the serial port take the same bytes. */
#define PLACES 3U
static union {
    uint32_t places[PLACES][1U + LONG_SIDE * 3U / 4U];
    uint8_t  part[2][HEAD + 1U + LONG_SIDE * 2U + 10U]; /* One is being sent while the other is being filled */
} buf SLOW;
static uint32_t raw[PIECE * 3U / 4U]; /* As the display sends it: 3 bytes a pixel. Too slow in the other memory */
#define part buf.part
#define px ((uint16_t *)raw)          /* The same place after pixels_of() */
static uint8_t  state[HEAD + 5U];
static const uint8_t *sending;

/* ---- output ---- */

static void head(uint8_t *o, uint32_t type, uint32_t row, uint32_t len) {
    o[0] = 0xA5U;
    o[1] = 0x5AU;
    o[2] = (uint8_t)type;
    o[3] = (uint8_t)row;
    o[4] = (uint8_t)len;
    o[5] = (uint8_t)(len >> 8);
}

static void start_sending(const uint8_t *o, uint32_t len) {
    sending = o;
    m.out_at = 0;
    m.out_len = (uint16_t)(HEAD + len);
    m.sum_a = m.sum_b = 0;
}

static bool sent(void) { return m.out_at >= m.out_len + 2U; }

static void send_some(void) {
    uint32_t used = (REG_READ(UART_STATUS_REG(0)) >> UART_TXFIFO_CNT_S) & 0xFFU;
    for (; !sent() && used < FIFO; ++used, ++m.out_at) {
        uint32_t b;
        if (m.out_at < m.out_len) {
            b = sending[m.out_at];
            if (m.out_at >= 2U) {
                m.sum_a += b;
                if (m.sum_a >= 255U) m.sum_a -= 255U;
                m.sum_b += m.sum_a;
                if (m.sum_b >= 255U) m.sum_b -= 255U;
            }
        } else {
            b = m.out_at == m.out_len ? m.sum_a : m.sum_b;
        }
        REG_WRITE(UART_FIFO_AHB_REG(0), b);
    }
}

/* The next free place for the module, or 0 */
static uint32_t *place(void) {
    const uint32_t wr = mon_net.wr;
    return wr - mon_net.rd >= PLACES ? 0 : buf.places[wr % PLACES];
}

/* Same packing as firmware/core/web_ui/live_logic.c */
static uint32_t pack(uint32_t n, uint8_t *o) {
    uint8_t *const start = o;
    uint32_t i = 0;
    while (i < n) {
        uint32_t r = 1;
        while (r < 128U && i + r < n && px[i + r] == px[i]) r++;
        if (r >= 3U || i + r == n) {
            *o++ = (uint8_t)(r - 1U);
            *o++ = (uint8_t)(px[i] >> 8);
            *o++ = (uint8_t)px[i];
            i += r;
            continue;
        }
        uint8_t *const head = o++;
        uint32_t len = 0;
        while (len < 128U && i < n && !(i + 2U < n && px[i] == px[i + 1U] && px[i] == px[i + 2U])) {
            *o++ = (uint8_t)(px[i] >> 8);
            *o++ = (uint8_t)px[i];
            i++;
            len++;
        }
        *head = (uint8_t)(127U + len);
    }
    return (uint32_t)(o - start);
}

static void forget_rows(void) {
    /* The value of a real row is never this one: see next_piece() */
    for (uint32_t i = 0; i < LONG_SIDE; ++i) sums[i] = 0xFFFFU;
}

/* ---- display ---- */

#ifndef MON_TEST
#define DISPLAY_SPI   2
#define DISPLAY_SPI_F 1UL          /* IO_MUX function of its own pins 12, 13 and 14 */
#define MISO_IN_SEL   (GPIO_FUNC0_IN_SEL_CFG_REG + 4U * 9U) /* HSPIQ_IN */
#define KEPT_REGS     14U          /* SPI_ADDR_REG to SPI_SLAVE_REG */
static struct { uint32_t mux[4], sel[4], gpio, en, miso, miso_in, c0, c1, clk, rst, spi[KEPT_REGS], w[16]; } s;

/* A literal per register would cost more code: offsets from SPI_CMD_REG in words */
#define SPI(o)      (((volatile uint32_t *)SPI_CMD_REG(DISPLAY_SPI))[(o) / 4U])
#define O(reg)      ((reg(0)) - (SPI_CMD_REG(0)))
_Static_assert(O(SPI_ADDR_REG) == 4U && O(SPI_SLAVE_REG) == 4U * KEPT_REGS, "One block of registers");
#define SPI_W(i)    (((volatile uint32_t *)SPI_W0_REG(DISPLAY_SPI))[i])

static void take_pin(uint32_t i, uint32_t p, uint32_t mux) {
    s.mux[i] = REG_READ(mux);
    s.sel[i] = REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p);
    REG_WRITE(GPIO_ENABLE_W1TS_REG, 1UL << p);
    REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p, GPIO_OUT_SIGNAL);
    REG_WRITE(mux, (s.mux[i] & ~(MCU_SEL_M)) | (2UL << MCU_SEL_S));
}

/* Clock and data come from the SPI unit itself */
static void take_spi_pin(uint32_t i, uint32_t p, uint32_t mux) {
    s.mux[i] = REG_READ(mux);
    s.sel[i] = REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p);
    REG_WRITE(mux, (s.mux[i] & ~(MCU_SEL_M)) | (DISPLAY_SPI_F << MCU_SEL_S));
}

/* The plain DPORT macros: the other core stands still here, so the fault they guard against cannot happen. */
static void take_spi(void) {
    s.clk = _DPORT_REG_READ(DPORT_PERIP_CLK_EN_REG);
    s.rst = _DPORT_REG_READ(DPORT_PERIP_RST_EN_REG);
    if (!(s.clk & DPORT_SPI2_CLK_EN) || (s.rst & DPORT_SPI2_RST)) { /* The app uses another one */
        _DPORT_REG_WRITE(DPORT_PERIP_CLK_EN_REG, s.clk | DPORT_SPI2_CLK_EN);
        _DPORT_REG_WRITE(DPORT_PERIP_RST_EN_REG, s.rst & ~DPORT_SPI2_RST);
    }
    for (uint32_t i = 0; i < KEPT_REGS; ++i) s.spi[i] = SPI(4U + 4U * i);
    for (uint32_t i = 0; i < 16U; ++i) s.w[i] = SPI_W(i);
    SPI(O(SPI_SLAVE_REG)) = 0;                 /* Master, and no interrupt for the app */
    SPI(O(SPI_CTRL_REG)) = 0;
    SPI(O(SPI_CTRL2_REG)) = 0;
    SPI(O(SPI_CLOCK_REG)) = m.slow ? CLOCK(4U) : CLOCK(3U);
    SPI(O(SPI_USER1_REG)) = 7U << SPI_USR_DUMMY_CYCLELEN_S;
    SPI(O(SPI_USER2_REG)) = 0;
    SPI(O(SPI_PIN_REG)) = SPI_CS0_DIS | SPI_CS1_DIS | SPI_CS2_DIS;
    s.miso_in = REG_READ(MISO_IN_SEL);
    REG_WRITE(MISO_IN_SEL, 0);
}

static void give_spi(void) {
    REG_WRITE(MISO_IN_SEL, s.miso_in);
    for (uint32_t i = 0; i < 16U; ++i) SPI_W(i) = s.w[i];
    /* The last one is SPI_SLAVE_REG, with the "done" mark that the app's driver waits for */
    for (uint32_t i = 0; i < KEPT_REGS; ++i) SPI(4U + 4U * i) = s.spi[i];
    _DPORT_REG_WRITE(DPORT_PERIP_RST_EN_REG, s.rst);
    _DPORT_REG_WRITE(DPORT_PERIP_CLK_EN_REG, s.clk);
}

static void give_pin(uint32_t i, uint32_t p, uint32_t mux) {
    if (s.gpio & (1UL << p)) HIGH(p); else LOW(p);
    REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + 4U * p, s.sel[i]);
    REG_WRITE(mux, s.mux[i]);
    if (!(s.en & (1UL << p))) REG_WRITE(GPIO_ENABLE_W1TC_REG, 1UL << p);
}

static void stop_core1(void) {
    s.c0 = REG_READ(RTC_CNTL_OPTIONS0_REG);
    s.c1 = REG_READ(RTC_CNTL_SW_CPU_STALL_REG);
    REG_WRITE(RTC_CNTL_SW_CPU_STALL_REG, (s.c1 & ~RTC_CNTL_SW_STALL_APPCPU_C1_M) | (0x21UL << RTC_CNTL_SW_STALL_APPCPU_C1_S));
    REG_WRITE(RTC_CNTL_OPTIONS0_REG, (s.c0 & ~RTC_CNTL_SW_STALL_APPCPU_C0_M) | (2UL << RTC_CNTL_SW_STALL_APPCPU_C0_S));
}

static void go_core1(void) {
    REG_WRITE(RTC_CNTL_OPTIONS0_REG, s.c0);
    REG_WRITE(RTC_CNTL_SW_CPU_STALL_REG, s.c1);
}

/* The display and the touch chip are not selected and no transfer runs. An app that switches the
 * display on and off again between the parts of one drawing shows itself by registers that change. */
static bool bus_idle(void) {
    const bool touch_sel = (REG_READ(GPIO_ENABLE1_REG) & 2U) && !(REG_READ(GPIO_IN1_REG) & 2U);
    const uint32_t now[4] = { REG_READ(SPI_W0_REG(2)), REG_READ(SPI_MOSI_DLEN_REG(2)),
                              REG_READ(SPI_W0_REG(3)), REG_READ(SPI_MOSI_DLEN_REG(3)) };
    bool same = true;
    for (uint32_t i = 0; i < 4U; ++i) {
        if (now[i] != m.spi[i]) same = false;
        m.spi[i] = now[i];
    }
    return IN(PIN_CS) && !touch_sel && !(REG_READ(SPI_CMD_REG(2)) & SPI_USR) &&
           !(REG_READ(SPI_CMD_REG(3)) & SPI_USR) && (same || m.busy > FORCE_US);
}

static void wait_spi(void) {
    while (SPI(0) & SPI_USR) {}
}

static void go(void) {
    SPI(0) = SPI_USR;
    wait_spi();
}

/* `bits` of data, lowest byte first */
static void put(uint32_t v, uint32_t bits) {
    SPI(O(SPI_USER_REG)) = SPI_USR_MOSI;
    SPI(O(SPI_MOSI_DLEN_REG)) = bits - 1U;
    SPI_W(0) = v;
    go();
}

static void get(uint32_t bits, uint32_t dummy) {
    SPI(O(SPI_USER_REG)) = SPI_USR_MISO | dummy;
    SPI(O(SPI_MISO_DLEN_REG)) = bits - 1U;
    SPI(0) = SPI_USR;
}

static void command(uint32_t c) {
    LOW(PIN_DC);
    LOW(PIN_CS);
    put(c, 8);
    HIGH(PIN_DC);
}

static void range(uint32_t c, uint32_t a, uint32_t b) {
    command(c);
    put((a >> 8) | ((a & 0xFFU) << 8) | ((b >> 8) << 16) | (b << 24), 32);
    HIGH(PIN_CS);
}

/* The bus is ours until end_reading(). False: not now */
static bool begin_reading(void) {
    REG_SET_BIT(MUX_CS, FUN_IE);
    stop_core1();
    if (!bus_idle()) {
        go_core1();
        return false;
    }
    s.gpio = REG_READ(GPIO_OUT_REG);
    s.en = REG_READ(GPIO_ENABLE_REG);
    s.miso = REG_READ(MUX_MISO);
    HIGH(PIN_CS);
    take_pin(2, PIN_CS, MUX_CS);
    take_pin(3, PIN_DC, MUX_DC);
    take_spi();
    take_spi_pin(0, PIN_SCLK, MUX_SCLK);
    take_spi_pin(1, PIN_MOSI, MUX_MOSI);
    REG_WRITE(MUX_MISO, (s.miso & ~(MCU_SEL_M)) | (DISPLAY_SPI_F << MCU_SEL_S) | FUN_IE);
    return true;
}

static void end_reading(void) {
    give_pin(0, PIN_SCLK, MUX_SCLK);
    give_pin(1, PIN_MOSI, MUX_MOSI);
    REG_WRITE(MUX_MISO, s.miso);
    give_spi();
    give_pin(2, PIN_CS, MUX_CS);
    give_pin(3, PIN_DC, MUX_DC);
    go_core1();
}

/* Reads n pixels, adds them to the hash, and keeps them if `to` is given. Each block is worked on while the
 * next one comes in. */
static void read_piece(uint32_t *to, uint32_t x, uint32_t y, uint32_t n) {
    if (x == 0U) {
        command(0x0BU); /* Read MADCTL: tells whether the app draws wide or upright */
        get(8, 0);
        wait_spi();
        m.madctl = (uint8_t)SPI_W(0);
        HIGH(PIN_CS);
    }
    range(0x2AU, x, x + n - 1U);
    range(0x2BU, y, y);
    command(0x2EU);
    uint32_t h = m.hash, left = n * 3U, bytes = left < 64U ? left : 64U;
    uint32_t *d = to ? to : raw;
    get(bytes * 8U, SPI_USR_DUMMY);
    while (bytes > 0U) {
        const uint32_t words = (bytes + 3U) / 4U;
        const uint32_t *const w = (const uint32_t *)SPI_W0_REG(DISPLAY_SPI);
        wait_spi();
        __asm__ volatile("memw");
        for (uint32_t i = 0; i < words; ++i) d[i] = w[i];
        __asm__ volatile("memw");
        left -= bytes;
        bytes = left < 64U ? left : 64U;
        if (bytes > 0U) get(bytes * 8U, 0);
        for (uint32_t i = 0; i < words; ++i) {
            h = (h ^ d[i]) * 0x01000193U;
            h ^= h >> 15;
        }
        if (to) d += words;
    }
    m.hash = h;
    HIGH(PIN_CS);
}

/* Not every display may keep up with the faster clock. The app stands still here, so both ways must give the same. */
static void check_clock(void) {
    if (m.slow || (++m.checks > CHECKS && m.checks <= 2U * CHECKS)) return;
    if (m.checks > CHECKS) m.checks = CHECKS;
    uint32_t h[2];
    for (uint32_t i = 0; i < 2U; ++i) {
        m.hash = 0;
        read_piece(0, 0, m.row, PIXELS / LONG_SIDE);
        h[i] = m.hash;
        SPI(O(SPI_CLOCK_REG)) = i ? CLOCK(3U) : CLOCK(4U);
    }
    if (h[0] == h[1]) return;
    m.slow = true;
    SPI(O(SPI_CLOCK_REG)) = CLOCK(4U);
    m.hash = 0;
    forget_rows();
}
#else
static void check_clock(void) {}
/* In the emulator there is no display: a picture that can be checked */
static bool begin_reading(void) { return true; }
static void end_reading(void) {}
static void read_piece(uint32_t *to, uint32_t x, uint32_t y, uint32_t n) {
    m.madctl = 0x28U;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t c = (((x + i) >> 3) * 0x0841U ^ y) & 0xFFFFU;
        m.hash = (m.hash ^ c) * 0x01000193U;
        const uint8_t rgb[3] = { (uint8_t)((c >> 8) & 0xF8U), (uint8_t)((c >> 3) & 0xFCU), (uint8_t)(c << 3) };
        for (uint32_t k = 0; to && k < 3U; ++k) ((uint8_t *)to)[i * 3U + k] = rgb[k];
    }
}
#endif

/* 3 bytes a pixel become 2, in place */
static void pixels_of(uint32_t n) {
    const uint8_t *f = (const uint8_t *)raw;
    uint16_t *t = px;
    for (; n > 0U; --n, f += 3) {
        const uint32_t c = ((f[0] & 0xF8U) << 8) | ((f[1] & 0xFCU) << 3) | (f[2] >> 3);
        *t++ = (uint16_t)c;
    }
}

/* ---- touch ---- */

/*
 * The app asks the touch chip over the bus of the display. While a finger is down in the browser, the input of its
 * SPI unit gets what the unit itself sends (HSPIQ_IN or VSPIQ_IN from the MOSI pin). So after each part of the
 * conversation the unit's memory holds what the app said, and touch_run() writes the answer of the chip over it
 * before the app looks. The app must do that on core 1, which stands still meanwhile, and without DMA.
 *
 * The start of a conversation is the falling edge of the chip's select pin, as an NMI. Unit 7 of the pulse counter
 * counts the clocks while the chip is selected: they tell a part that is over from one that has not begun.
 */
#ifndef MON_TEST
_Static_assert(PCNT_U7_CONF2_REG == PCNT_U7_CONF0_REG + 8U && DPORT_PERIP_RST_EN_REG == DPORT_PERIP_CLK_EN_REG + 4U,
               "touch_down() counts on this");
#define COUNTER_RST PCNT_PLUS_CNT_RST_U7
#define COUNTER_IN  79U            /* PCNT_SIG_CH0_IN7 */
#define COUNTER_CS  81U            /* PCNT_CTRL_CH0_IN7 */
#define VIA_MATRIX  0x80U
#define VSPICLK     63U
#define HSPIQ       9U
#define VSPIQ       64U
#define MUX_TIRQ    IO_MUX_GPIO36_REG
#define CORE1_C1    (0x21UL << RTC_CNTL_SW_STALL_APPCPU_C1_S)
_Static_assert(RLP_TOUCH_PIN_IRQ == 36, "MUX_TIRQ must match the pin");

static struct {
    touch_chip_t chip;
    uint32_t line;                 /* What the chip puts out now */
    uint32_t spi, input;           /* The app's unit and its input signal */
    uint32_t old_input, old_pin;
} t;

static uint32_t clocks(void) { return REG_READ(PCNT_U7_CNT_REG) & 0xFFFFU; }
static uint32_t cycles(void) { uint32_t c; __asm__ volatile("rsr %0, ccount" : "=a"(c)); return c; }

static void forget_clocks(void) {
    const uint32_t others = REG_READ(PCNT_CTRL_REG) & ~(COUNTER_RST | PCNT_CNT_PAUSE_U7);
    REG_WRITE(PCNT_CTRL_REG, others | COUNTER_RST);
    REG_WRITE(PCNT_CTRL_REG, others);
}

/* Core 1 stands still at the start and at the end. vectors.S lets it go on. */
static void touch_run(void) {
    volatile uint32_t *const spi = (volatile uint32_t *)t.spi;
    uint32_t seen = 0;
    for (;;) {
        if (REG_READ(GPIO_STATUS1_REG) & 2U) {
            REG_WRITE(GPIO_STATUS1_W1TC_REG, 2U);
            touch_select(&t.chip);
            t.line = 0;
        }
        while (spi[0] & SPI_USR) {}
        const uint32_t now = clocks(), bits = now - seen;
        if (bits && bits <= 512U) {
            for (uint32_t i = 0; i < bits; ++i) {
                volatile uint32_t *const w = spi + O(SPI_W0_REG) / 4U + i / 32U;
                const uint32_t at = i % 32U ^ 7U, v = *w; /* Lowest byte first, highest bit first */
                *w = (v & ~(1UL << at)) | t.line << at;
                touch_rise(&t.chip, v >> at & 1U);
                t.line = touch_fall(&t.chip);
            }
        }
        seen = now;
        if (REG_READ(GPIO_IN1_REG) & 2U) break;
        REG_WRITE(RTC_CNTL_OPTIONS0_REG, mon_nmi_data.core1);
        const uint32_t from = cycles();
        uint32_t late = 0; /* After 1.1 ms at 240 MHz the app does something else */
        while (!(spi[0] & SPI_USR) && !(REG_READ(GPIO_IN1_REG) & 2U) && clocks() == seen && !late) late = (cycles() - from) >> 18;
        REG_WRITE(RTC_CNTL_OPTIONS0_REG, mon_nmi_data.core1 | 2U);
        if (late) break;
    }
    forget_clocks();
}

#define G(reg)      (((volatile uint32_t *)DR_REG_GPIO_BASE)[((reg) - DR_REG_GPIO_BASE) / 4U])
#define D(reg)      (((volatile uint32_t *)DR_REG_DPORT_BASE)[((reg) - DR_REG_DPORT_BASE) / 4U])
#define MUX(reg)    (((volatile uint32_t *)DR_REG_IO_MUX_BASE)[((reg) - DR_REG_IO_MUX_BASE) / 4U])
#define IN_SEL(n)   G(GPIO_FUNC0_IN_SEL_CFG_REG + 4U * (n))

static void touch_up(void) {
    if (!mon_nmi_data.armed) return;
    D(DPORT_PRO_GPIO_INTERRUPT_NMI_MAP_REG) = 16U; /* To nowhere */
    G(GPIO_PIN33_REG) = t.old_pin;
    G(GPIO_STATUS1_W1TC_REG) = 2U;
    IN_SEL(t.input) = t.old_input;
    MUX(MUX_TIRQ) |= FUN_IE;
    mon_nmi_data.armed = 0;
    REG_WRITE(RTC_CNTL_OPTIONS0_REG, mon_nmi_data.core1);
    REG_CLR_BIT(RTC_CNTL_SW_CPU_STALL_REG, RTC_CNTL_SW_STALL_APPCPU_C1_M);
}

static void touch_down(void) {
    MUX(MUX_SCLK) |= FUN_IE;
    MUX(MUX_MOSI) |= FUN_IE;
    MUX(MUX_TCS) |= FUN_IE;
    /* In the middle of a conversation the app would get half of it from here */
    for (uint32_t i = 0; i < 2000U && !(G(GPIO_IN1_REG) & 2U); ++i) {}
    /* Bit 1 of the other register then stops core 1 alone */
    mon_nmi_data.core1 = REG_READ(RTC_CNTL_OPTIONS0_REG);
    REG_SET_BIT(RTC_CNTL_SW_CPU_STALL_REG, CORE1_C1);
    REG_WRITE(RTC_CNTL_OPTIONS0_REG, mon_nmi_data.core1 | 2U);
    volatile uint32_t *unit = &D(DPORT_PERIP_CLK_EN_REG);
    __asm__("" : "+r"(unit));
    unit[0] |= DPORT_PCNT_CLK_EN;
    unit[1] &= ~DPORT_PCNT_RST;    /* DPORT_PERIP_RST_EN_REG */
    /* The compiler would keep an address of its own for each of the two */
    volatile uint32_t *in = &IN_SEL(COUNTER_IN);
    __asm__("" : "+r"(in));
    in[0] = VIA_MATRIX | PIN_SCLK;
    in[COUNTER_CS - COUNTER_IN] = VIA_MATRIX | RLP_TOUCH_PIN_CS;
    volatile uint32_t *conf = (volatile uint32_t *)PCNT_U7_CONF0_REG;
    __asm__("" : "+r"(conf));
    conf[0] = 1UL << PCNT_CH0_POS_MODE_U7_S | 2UL << PCNT_CH0_HCTRL_MODE_U7_S;
    conf[2] = 0x80007FFFU;         /* Count as far as it goes */
    forget_clocks();
    t.spi = SPI_CMD_REG(2);
    t.input = HSPIQ;
    if ((G(GPIO_FUNC14_OUT_SEL_CFG_REG) & 0x1FFU) == VSPICLK) {
        t.spi = SPI_CMD_REG(3);
        t.input = VSPIQ;
    }
    t.old_input = IN_SEL(t.input);
    IN_SEL(t.input) = VIA_MATRIX | PIN_MOSI;
    t.old_pin = G(GPIO_PIN33_REG);
    G(GPIO_STATUS1_W1TC_REG) = 2U;
    G(GPIO_PIN33_REG) = 2UL << GPIO_PIN33_INT_TYPE_S | 8UL << GPIO_PIN33_INT_ENA_S;
    D(DPORT_PRO_GPIO_INTERRUPT_NMI_MAP_REG) = 14U; /* NMI_LINE */
    MUX(MUX_TIRQ) &= ~FUN_IE; /* A pin without its input reads as low: the chip says that a finger is there */
    mon_nmi_data.armed = 1;
}

static uint32_t measured(uint32_t how, uint32_t at) {
    return ((how & 0xFFFU) + (uint32_t)(((int32_t)how >> 16) * (int32_t)at >> 8)) & 0xFFFU;
}

static void touch_word(uint32_t v) {
    const uint32_t how = mon_touch[0];
    if (!how) return;
    if (!(v >> 18 & 1U)) {
        touch_up();
        return;
    }
    const uint32_t x = v & 0x1FFU, y = v >> 9 & 0x1FFU;
    uint32_t col = x, row = y;
    if (m.madctl & 0x20U) {
        col = y;
        row = x;
    }
    if (m.madctl & 0x40U) col = 239U - col;
    if (m.madctl & 0x80U) row = 319U - row;
    const uint32_t a = measured(how, row), b = measured(mon_touch[1], col);
    if (how & 0x8000U) touch_put(&t.chip, b, a, 1U); else touch_put(&t.chip, a, b, 1U);
    m.held = 0;
    if (!mon_nmi_data.armed) touch_down();
}
#else
static void touch_up(void) {}
static void touch_word(uint32_t v) { (void)v; }
#endif

/* ---- control ---- */

static void back_to_launcher(void) {
    touch_up(); /* What stops core 1 outlasts the reset */
    REG_WRITE(RTC_CNTL_TIME_UPDATE_REG, RTC_CNTL_TIME_UPDATE);
    for (uint32_t i = 0; i < 100000U && !(REG_READ(RTC_CNTL_TIME_UPDATE_REG) & RTC_CNTL_TIME_VALID); ++i) {}
    const uint32_t units = (REG_READ(RTC_CNTL_TIME0_REG) >> 17) | (REG_READ(RTC_CNTL_TIME1_REG) << 15);
    REG_WRITE(NOTE_REG, NOTE_FULL | (units & 0xFFFFFU));
    *(volatile uint32_t *)ASKED_ADDR = ASKED_MARK;
    REG_SET_BIT(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_SYS_RST_M);
    for (;;) {}
}

static void start_over(void) {
    m.row = m.col = 0;
    m.block = m.turn = 0;
    m.way = LOOK;
    m.packing = false;
}

/* Which row comes next. Most of a picture stands still, so this looks at every eighth row only, at
 * another one of the eight each time round. From a row that changed it goes up and down to the ends
 * of the change. A small change shows up about seven times sooner than row by row. */
static void next_row(bool changed, uint32_t rows) {
    if (m.way != LOOK) {
        m.miss = changed ? 0 : (uint8_t)(m.miss + 1U);
    } else if (changed) {
        m.way = UP;
        m.hit = m.row;
        m.miss = 0;
    }
    if (m.way == UP) {
        if (m.row > 0U && m.miss < GAP) {
            m.row--;
            return;
        }
        m.way = DOWN;
        m.row = m.hit;
        m.miss = 0;
    }
    uint32_t block = m.block + 1U;
    if (m.way == DOWN) {
        if (m.row + 1U < rows && m.miss < GAP) {
            m.row++;
            return;
        }
        m.way = LOOK;
        if ((m.row + 1U) / STEP > block) block = (m.row + 1U) / STEP;
    }
    if (block * STEP >= rows) {
        block = 0;
        m.turn = (uint8_t)((m.turn + 3U) % STEP);
    }
    m.block = (uint8_t)block;
    m.row = (uint16_t)(block * STEP + m.turn);
}

static void attach(void) {
    if (!net) {
    m.clkdiv = REG_READ(UART_CLKDIV_REG(0));
    m.conf0 = REG_READ(UART_CONF0_REG(0));
    m.int_ena = REG_READ(UART_INT_ENA_REG(0));
    REG_WRITE(UART_INT_ENA_REG(0), 0);     /* The input is for the monitor now */
    const uint32_t div16 = (80000000U << 4) / BAUD;
    REG_WRITE(UART_CLKDIV_REG(0), (div16 >> 4) | ((div16 & 15U) << UART_CLKDIV_FRAG_S));
    REG_WRITE(UART_CONF0_REG(0), (3U << UART_BIT_NUM_S) | (1U << UART_STOP_BIT_NUM_S) | UART_TICK_REF_ALWAYS_ON);
    }
    m.watched = true;
    m.quiet = 0;
    start_over();
    m.out_len = 0;
    m.out_at = 2; /* Nothing to send */
    m.full = false;
    m.send_state = true;
    forget_rows();
}

static void detach(void) {
    m.watched = false;
    touch_up();
    if (net) return;
    REG_WRITE(UART_CLKDIV_REG(0), m.clkdiv);
    REG_WRITE(UART_CONF0_REG(0), m.conf0);
    REG_WRITE(UART_INT_ENA_REG(0), m.int_ena);
}

static void take_input(void) {
    uint32_t n = net ? mon_net.key != 0U : REG_READ(UART_STATUS_REG(0)) & 0xFFU;
    m.quiet = !net ? m.quiet + m.since : mon_net.on ? 0U : LEAVE_US + 1U;
    while (n--) {
        uint32_t c = net ? mon_net.key : REG_READ(UART_FIFO_REG(0)) & 0xFFU;
        if (net) {
            mon_net.key = 0;
            if ((c & 0xFFU) == 't') { /* All in one word */
                touch_word((c >> 8 & 0x7FU) | (c >> 9 & 0x3F80U) | (c >> 10 & 0x1FC000U));
                continue;
            }
        }
        if (c & 0x80U) { /* No letter looks like this, so a lost byte does no harm */
            m.touch = m.touch >> 7 | (c & 0x7FU) << 14;
            if (m.touch_left && --m.touch_left == 0U) touch_word(m.touch);
            continue;
        }
        m.touch_left = c == 't' ? 3U : 0U;
        if (c == 'x') back_to_launcher();
        if (c == 'a') m.force = 0;
        if (c == 'w') m.force = 1;
        if (c == 'u') m.force = 2;
        if (c == 'f') forget_rows();
        if (c == 'k' || c == 'a' || c == 'w' || c == 'u' || c == 'f') m.quiet = 0;
    }
}

#define HASH_START 0x811C9DC5U

static uint32_t short_hash(void) {
    const uint32_t sum = (m.hash ^ (m.hash >> 16)) & 0xFFFFU;
    return sum == 0xFFFFU ? 0 : sum; /* That one stands for "send it" */
}

/* The app turned the picture: everything starts again */
static bool turned(void) {
    const bool wide = m.force ? m.force == 1U : (m.madctl & 0x20U) != 0U;
    if (wide == m.wide) return false;
    m.wide = wide;
    start_over();
    forget_rows();
    return true;
}

/* One row for the module. It is read once, and stays if it changed. */
static void next_place(uint32_t *o) {
    const uint32_t w = m.wide ? LONG_SIDE : PIXELS / LONG_SIDE, row = m.row;
    m.hash = HASH_START;
    read_piece(o + 1, 0, row, w);
    if (turned()) return;
    const uint32_t sum = short_hash();
    const bool changed = sum != sums[row];
    sums[row] = (uint16_t)sum;
    next_row(changed, PIXELS / w);
    if (!changed) return;
    o[0] = 'R' | (m.wide ? 0x100U : 0U) | row << 16;
    mon_net.wr++;
}

/* First reads a whole row only to see whether it changed. Most have not. One that has is read again
 * in pieces and packed, and is sent before the next one. The bus takes most of the time: 480 of
 * the 558 us for a row of 320 pixels, measured on the board. */
static void next_piece(void) {
    uint8_t *const o = part[m.fill];
    const uint32_t w = m.wide ? LONG_SIDE : PIXELS / LONG_SIDE;
    const uint32_t row = m.row;
    const uint32_t n = !m.packing ? w : w - m.col < PIECE ? w - m.col : PIECE;
    if (m.col == 0U) m.hash = HASH_START;
    read_piece(m.packing ? raw : 0, m.col, row, n);
    if (m.col == 0U && turned()) return;
    if (!m.packing) {
        m.packing = short_hash() != sums[row];
        if (!m.packing) next_row(false, PIXELS / w);
        return;
    }
    if (m.col == 0U) m.in_len = HEAD + 1U;
    pixels_of(n);
    m.in_len = (uint16_t)(m.in_len + pack(n, o + m.in_len));
    m.col = (uint16_t)(m.col + n);
    if (m.col < w) return;
    m.col = 0;
    const uint32_t sum = short_hash();
    const bool changed = sum != sums[row];
    sums[row] = (uint16_t)sum;
    next_row(changed, PIXELS / w);
    m.packing = m.way != LOOK; /* Next to a change most rows changed too: pack at once */
    if (!changed) return;
    /* An upright picture has more than 256 rows: bit 1 of the first data byte is bit 8 of the row */
    o[HEAD] = (uint8_t)((m.wide ? 1U : 0U) | ((row >> 8) << 1));
    head(o, 'R', row, m.in_len - HEAD);
    m.full = true;
}

/* Since the start of this run */
static uint32_t time_us(void) {
    REG_WRITE(TIMG_T1UPDATE_REG(1), 1);
    return REG_READ(TIMG_T1LO_REG(1));
}

static void send_next(void) {
    if (sent()) {
        if (m.send_state) {
            m.send_state = false;
            state[HEAD] = VERSION;
            state[HEAD + 1U] = m.madctl;
            state[HEAD + 2U] = m.wide;
            state[HEAD + 3U] = m.busy > BUSY_US;
            state[HEAD + 4U] = mon_touch[0] != 0U;
            head(state, 'S', 0, 5);
            start_sending(state, 5);
        } else if (m.full) {
            start_sending(part[m.fill], m.in_len - HEAD);
            m.fill ^= 1U;
            m.full = false;
        }
    }
    if (!sent()) send_some();
}

static void work(void) {
    if (!mon_ready) {
        uint32_t *p = (uint32_t *)&m;
        for (uint32_t i = 0; i < sizeof(m) / 4U; ++i) p[i] = 0;
        REG_SET_BIT(IO_MUX_GPIO0_REG, FUN_IE);
        mon_net.on = 0;
        mon_net.ring = (uint32_t)buf.places;
        mon_net.places = PLACES;
        mon_ready = 1;
    }

    /* A pin that the app itself drives says nothing about the button. */
#ifdef MON_TEST
    const bool button = false; /* The emulator has no pins: they read as low */
#else
    const bool button = !(REG_READ(GPIO_ENABLE_REG) & 1U) && !IN(0);
#endif
    if (button) {
        /* A pin that was never high is no button: something else holds it down */
        if (m.boot_up && (m.boot_low += m.since) >= BOOT_US) back_to_launcher();
    } else {
        m.boot_up = true;
        m.boot_low = 0;
    }

    if (!m.watched) {
        net = mon_net.on;
        if (net) {
            attach();
            return;
        }
        /* A line that is always low has nobody at the other end: only low and then high again counts. */
        if (!(REG_READ(UART_STATUS_REG(0)) & UART_RXD)) {
            if (m.rx_low < LONG_BREAK_US) m.rx_low += m.since;
        } else {
            const uint32_t low = m.rx_low;
            m.rx_low = 0;
            if (low >= BREAK_US && low < LONG_BREAK_US) attach();
        }
#ifdef MON_TEST
        if ((m.quiet += m.since) > 1000000U && !m.watched) attach();
#endif
        return;
    }

    take_input();
    if (m.quiet > LEAVE_US) {
        detach();
        return;
    }
    if (mon_nmi_data.armed && (m.held += m.since) > HELD_US) touch_up();
    if ((m.state_wait += m.since) >= STATE_US) {
        m.state_wait = 0;
        m.send_state = true;
        /* What the app prints can damage a row on its way. So all of them go out again once in 20 s. */
        for (uint32_t i = 0; i < STEP; ++i) {
            sums[m.heal] = 0xFFFFU;
            m.heal = (uint16_t)((m.heal + 1U) % LONG_SIDE);
        }
    }
    uint32_t *o = 0;
    if (net) {
        o = place();
        if (o && m.send_state) {
            m.send_state = false;
            o[0] = 'S' | (m.wide ? 0x100U : 0U) | (m.busy > BUSY_US ? 0x200U : 0U) | (mon_touch[0] ? 0x400U : 0U) | (uint32_t)m.madctl << 16;
            mon_net.wr++;
            o = place();
        }
        if (!o) return;
    } else {
        send_next();
        if (m.full) return;
    }
    if (!begin_reading()) {
        m.busy += m.since;
        return;
    }
    m.busy = 0;
    if (net || m.col == 0U) check_clock();
    do {
        if (net) {
            next_place(o);
            o = place();
            if (!o) break;
        } else {
            next_piece();
            send_next();
        }
    } while ((net || !m.full) && time_us() < BUDGET_US);
    end_reading();
}

void mon_tick(void) {
#ifndef MON_TEST
    if (mon_nmi_data.armed) {
        if (G(GPIO_STATUS1_REG) & 2U) {
            touch_run();
            return; /* If the timer waits too, vectors.S comes back at once */
        }
        if (G(GPIO_IN1_REG) & 2U) {
            forget_clocks(); /* Those of a conversation that went on without touch_run() */
        }
    }
#endif
    work();
    /* The chip switches the alarm off each time. The count starts at 0 before that, so the alarm does
     * not come at once, and again after it, so it cannot be missed. */
    /* The count started at 0 with this run. The app gets at least as much time as the run took. */
    const uint32_t took = time_us();
    const uint32_t least = !m.watched ? PAUSE_US : m.busy ? PAUSE_BUSY_US : PAUSE_WATCHED_US;
    const uint32_t pause = took > least && took < 100000U ? took : least;
    m.since = took + pause;
    REG_WRITE(TIMG_T1ALARMLO_REG(1), pause);
    REG_WRITE(TIMG_T1LOAD_REG(1), 1);
    REG_WRITE(TIMG_INT_CLR_TIMERS_REG(1), TIMG_T1_INT_CLR);
    REG_SET_BIT(TIMG_T1CONFIG_REG(1), TIMG_T1_ALARM_EN);
    REG_WRITE(TIMG_T1LOAD_REG(1), 1);
}
