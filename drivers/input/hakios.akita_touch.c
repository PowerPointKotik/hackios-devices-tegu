/*
 * (tegu, 2026-12-16: boot-arg touchscreen=2 is the Pixel 9a's Synaptics TCM instead -- its own reset pin, the TouchComm
 * protocol below; the bus, the clock, the polling and the hand-over to /dev/hakios-touch are shared.)
 *
 * The touch screen of the Pixel 8 (shiba): a Goodix Berlin-D touch chip (Android's tree: "goodix,brl-d"; the Pixel 8a's
 * is a GT9895, "goodix,nottingham", of the same Berlin family, on the same bus and pins) on the SPI controller
 * at 0x111D0000 (USI2 of zuma's HSI0 block), as a source of touches for /dev/hakios-touch (sys/hakios.input.h). Only with
 * boot-arg touchscreen=1.
 *
 * Who does what:
 *   U-Boot (devices/shiba/u-boot, $hakios_touch, run at every start): the chip's two supplies through Google's power
 *       firmware (S2MPG14 LDO4M, AVDD, set to 3.3 V on the Pixel 8 -- 3.0 V on the 8a; LDO25M, DVDD, 1.8 V: `acpm`), the reset pin low and then high around
 *       it (gpp21-2). The kernel now has an ACPM client (hakios.akita_acpm.c): on the Pixel 9a's Synaptics path
 *       (touchscreen=2) the driver reads LDO4M and LDO25M and turns either on if it is off, as the Pixel 9 Pro's
 *       (caiman) touch driver does (appmeloncreator/iTensor, drivers/board/zuma_touch.c).
 *   this driver: the SPI controller's clock (CMU_HSI0: USI2's mux to the 24.576 MHz crystal, divider 1, its gates held
 *       on: 6.1 MHz on the wire, the controller dividing by four), the USI block in SPI mode, the controller itself
 *       (Samsung's s3c64xx: polled, 8-bit, mode 0, chip select by hand), and the Goodix protocol: where the chip keeps its
 *       touch report and how big a finger's record is (14 bytes on this chip, 8 on others), read from its description.
 *
 * The chip keeps its firmware in its own flash (Android's driver finds it current and loads nothing), so nothing is
 * loaded here. No interrupt is used: the interrupt line (gpn0-0, low while a report waits) is looked at 250 times a
 * second, and the report read when it is low, or every 80 ms anyway.
 *
 * Found on the Pixel 8a (2026-11-01; not yet read on a Pixel 8, where the version should say "BERLIN" and the
 * Berlin-D's id): from U-Boot (uefi cmd/hakios_tspi.c) the chip's version block read back
 * "BERLIN", "9895", vid 1f 01 00 11, checksum good, once the USI2 clock was forced on: the bootloader leaves its gates
 * to the hardware and its mux on a parent that is not running.
 *
 * Register layouts: Linux drivers/spi/spi-s3c64xx.c (Google's, soc/gs), drivers/soc/google/cal-if/zuma/cmucal-sfr.c
 * (the clocks), Google's goodix_brl_spi.c and goodix_brl_hw.c (the protocol), the phone's device tree.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/thread.h>
extern kern_return_t kernel_thread_start_priority(thread_continue_t continuation, void *parameter, integer_t priority,
    thread_t *new_thread);       /* osfmk/kern/thread.c (XNU_KERNEL_PRIVATE in thread.h) */
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);

/* ---- the addresses ------------------------------------------------------------------------------------------------ */

#define SPI_PHYS                0x111d0000ULL   /* spi@111D0000, USI2 of HSI0 */
#define CMU_PHYS                0x11001000ULL   /* CMU_HSI0 (0x11000000) from its muxes on */
#define CMU_MUX_USI2            0x01c           /* CLK_CON_MUX_MUX_CLK_HSI0_USI2: bit 0, 1 = the crystal (OSCCLK) */
#define CMU_DIV_USI2            0x81c           /* CLK_CON_DIV_DIV_CLK_HSI0_USI2: the ratio less one, bits 3:0 */
#define CMU_GATE_RSTNSYNC_USI2  0x10bc
#define CMU_GATE_IPCLK_USI2     0x10fc
#define CMU_GATE_PCLK_USI2      0x1100
#define CMU_GATE_USI2           0x1120
#define CMU_GATE_ON             0x00300000      /* MANUAL (bit 20) and CG_VAL (bit 21): held on, not left to the hardware */
#define SYSREG_PHYS             0x11021000ULL   /* sysreg_hsi0 */
#define SYSREG_USI2_MODE        0x01c           /* + 0x1000 in the tree's terms: samsung,usi-offset = <0x101c> */
#define USI_MODE_SPI            0x2
#define PIN_INT_PHYS            0x15060000ULL   /* gpn0 of pinctrl@15060000: DAT at +4, bit 0 */
#define PIN_RESET_PHYS          0x10c40000ULL   /* gpp21 at +0x40 of pinctrl@10C40000: DAT at +0x44, bit 2 */
#define PIN_RESET_PHYS_TEGU     0x10840000ULL   /* the Pixel 9a's: gpp1 at +0x20 of pinctrl@10840000: DAT at +0x24, bit 1 */

/* s3c64xx SPI */
#define CH_CFG                  0x00
#define MODE_CFG                0x08
#define CS_REG                  0x0c
#define INT_EN                  0x10
#define STATUS                  0x14
#define TX_DATA                 0x18
#define RX_DATA                 0x1c
#define PACKET_CNT              0x20
#define PENDING_CLR             0x24
#define SWAP_CFG                0x28
#define USI_CON                 0xc4
#define USI_OPTION              0xc8
#define CH_TXCH_ON              (1u << 0)
#define CH_RXCH_ON              (1u << 1)
#define CH_SW_RST               (1u << 5)
#define CS_INACTIVE             (1u << 0)
#define PACKET_CNT_EN           (1u << 16)
#define USI_CON_RESET           (1u << 0)
#define USI_OPTION_CLKREQ_ON    (1u << 1)
#define USI_OPTION_CLKSTOP_ON   (1u << 2)
#define RX_LVL(s)               (((s) >> 15) & 0x7f)
#define FIFO_INFLIGHT           32              /* bytes out and not yet back, at most (the FIFOs hold 64) */

static vm_offset_t spi, cmu, sysreg, pin_int, pin_reset;
static uint32_t pin_reset_dat = 0x44, pin_reset_bit = 2;
static uint32_t chip_kind;              /* boot-arg touchscreen: 1 the Goodix (Pixel 8), 2 the Synaptics TCM (Pixel 9a) */

static inline uint32_t
rd(vm_offset_t a)
{
	return *(volatile uint32_t *)a;
}

static inline void
wr(vm_offset_t a, uint32_t v)
{
	*(volatile uint32_t *)a = v;
}

extern int akita_display_dark(void);            /* hakios.akita_display.c */

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static uint64_t
micros_now(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

/* ---- the clock, the USI block, the controller --------------------------------------------------------------------- */

static void
spi_clock_on(void)
{
	wr(cmu + CMU_GATE_PCLK_USI2, CMU_GATE_ON);
	wr(cmu + CMU_GATE_RSTNSYNC_USI2, CMU_GATE_ON);
	wr(cmu + CMU_GATE_USI2, CMU_GATE_ON);
	wr(cmu + CMU_MUX_USI2, 1);
	wr(cmu + CMU_DIV_USI2, 0);
	wr(cmu + CMU_GATE_IPCLK_USI2, CMU_GATE_ON);
}

static bool
spi_init(void)
{
	uint32_t v;

	wr(sysreg + SYSREG_USI2_MODE, USI_MODE_SPI);
	wr(spi + USI_CON, rd(spi + USI_CON) & ~USI_CON_RESET);
	delay_for_interval(10, NSEC_PER_USEC);
	v = rd(spi + USI_OPTION);
	wr(spi + USI_OPTION, (v & ~USI_OPTION_CLKSTOP_ON) | USI_OPTION_CLKREQ_ON);

	wr(spi + CH_CFG, CH_SW_RST);
	delay_for_interval(10, NSEC_PER_USEC);
	wr(spi + CH_CFG, 0);                    /* master, mode 0, channels off */
	wr(spi + MODE_CFG, 0);                  /* 8-bit, polled */
	wr(spi + CS_REG, CS_INACTIVE);          /* chip select by hand */
	wr(spi + INT_EN, 0);
	wr(spi + SWAP_CFG, 0);
	wr(spi + PENDING_CLR, 0x1f);
	wr(spi + PENDING_CLR, 0);

	/* the controller keeps what is written only with its bus clock running */
	wr(spi + MODE_CFG, 0x55u << 5);
	v = rd(spi + MODE_CFG);
	wr(spi + MODE_CFG, 0);
	return v == 0x55u << 5;
}

/* one transfer with chip select held; at most FIFO_INFLIGHT bytes on their way at a time */
static bool
spi_transfer(const uint8_t *tx, uint8_t *rx, uint32_t length)
{
	uint32_t sent = 0, got = 0;
	uint64_t start = micros_now();
	bool ok = true;

	wr(spi + CH_CFG, CH_SW_RST);
	wr(spi + CH_CFG, 0);
	wr(spi + PACKET_CNT, (length & 0xffff) | PACKET_CNT_EN);
	wr(spi + CH_CFG, CH_TXCH_ON | CH_RXCH_ON);
	wr(spi + CS_REG, 0);
	while (got < length) {
		while (sent < length && sent - got < FIFO_INFLIGHT) {
			wr(spi + TX_DATA, tx ? tx[sent] : 0);
			sent++;
		}
		for (uint32_t n = RX_LVL(rd(spi + STATUS)); n > 0 && got < length; n--) {
			uint8_t b = (uint8_t)rd(spi + RX_DATA);

			if (rx) {
				rx[got] = b;
			}
			got++;
		}
		if (micros_now() - start > 20000) {
			ok = false;
			break;
		}
	}
	wr(spi + CS_REG, CS_INACTIVE);
	wr(spi + CH_CFG, 0);
	wr(spi + PACKET_CNT, 0);
	return ok;
}

/* ---- the Goodix Berlin protocol (Google's goodix_brl_spi.c, goodix_brl_hw.c) -------------------------------------- */

#define GOODIX_FW_VERSION       0x10014         /* 28 bytes */
#define GOODIX_IC_INFO          0x10070         /* a 16-bit length, then the rest */
#define GOODIX_MAX_READ         1024
#define GOODIX_MAX_TOUCHES      10
#define GOODIX_HEADER           8
#define GOODIX_STATUS_TOUCH     0x80
#define GOODIX_STATUS_REQUEST   0x40
#define GOODIX_REQUEST_RESET    3

static uint8_t spi_tx[8 + GOODIX_MAX_READ], spi_rx[8 + GOODIX_MAX_READ];
static uint32_t touch_address, point_length = 8;
static uint32_t command_address;
static uint32_t max_x = 1080, max_y = 2400;
static uint32_t flip;           /* boot-arg touch_flip: 1 = mirror left-right, 2 = mirror top-bottom */

static bool
goodix_read(uint32_t address, uint8_t *data, uint32_t length)
{
	if (length > GOODIX_MAX_READ) {
		return false;
	}
	spi_tx[0] = 0xf1;
	spi_tx[1] = (uint8_t)(address >> 24);
	spi_tx[2] = (uint8_t)(address >> 16);
	spi_tx[3] = (uint8_t)(address >> 8);
	spi_tx[4] = (uint8_t)address;
	spi_tx[5] = spi_tx[6] = spi_tx[7] = 0xff;
	memset(spi_tx + 8, 0, length);
	if (!spi_transfer(spi_tx, spi_rx, 8 + length)) {
		return false;
	}
	memcpy(data, spi_rx + 8, length);
	return true;
}

static bool
goodix_write(uint32_t address, const uint8_t *data, uint32_t length)
{
	if (length > GOODIX_MAX_READ) {
		return false;
	}
	spi_tx[0] = 0xf0;
	spi_tx[1] = (uint8_t)(address >> 24);
	spi_tx[2] = (uint8_t)(address >> 16);
	spi_tx[3] = (uint8_t)(address >> 8);
	spi_tx[4] = (uint8_t)address;
	memcpy(spi_tx + 5, data, length);
	return spi_transfer(spi_tx, NULL, 5 + length);
}

/* the chip's blocks end in the 16-bit sum of their bytes; all zeros or all ones is no answer at all */
static bool
goodix_checksum_ok(const uint8_t *data, uint32_t length)
{
	uint32_t sum = 0;
	bool blank = true;

	if (length < 3) {
		return false;
	}
	for (uint32_t i = 0; i < length - 2; i++) {
		sum += data[i];
		blank &= data[i] == 0 || data[i] == 0xff;
	}
	return !blank && (uint16_t)sum == (uint16_t)(data[length - 2] | data[length - 1] << 8);
}

static uint16_t
le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t
le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/*
 * The touch chip's supplies through ACPM (the Pixel 9 Pro's touch driver, caiman): PMIC IPC channel 2, the S2MPG14
 * (bus 0, type 1), LDO4M's control 0x2e and LDO25M's 0x43, bit 7 on. Both are read first, and only an answer that is a
 * PMIC's (return 0) has its "on" bit set; the voltage the bootloader left is kept. If ACPM does not answer, the
 * supplies are left as they are (U-Boot's zuma touch normally turned them on already).
 */
extern int akita_acpm_xfer(unsigned channel, uint32_t cmd[4]);
#define TOUCH_PMIC_IPC          2
#define TOUCH_PMIC_TYPE         1
#define TOUCH_PMIC_READ         0
#define TOUCH_PMIC_UPDATE       2
#define TOUCH_LDO4M_CTRL        0x2e
#define TOUCH_LDO25M_CTRL       0x43

static bool
tcm_pmic(uint8_t func, uint8_t reg, uint8_t value, uint8_t mask, uint8_t *out)
{
	uint32_t cmd[4] = { 0u << 12 | TOUCH_PMIC_TYPE << 8 | reg, func | (uint32_t)value << 8 | (uint32_t)mask << 16, 0, 0 };

	if (akita_acpm_xfer(TOUCH_PMIC_IPC, cmd) != 0 || (cmd[1] >> 24) != 0) {
		return false;
	}
	if (out) {
		*out = (uint8_t)(cmd[1] >> 8);
	}
	return true;
}

static void
tcm_power_on(void)
{
	uint8_t l4 = 0, l25 = 0;

	if (!tcm_pmic(TOUCH_PMIC_READ, TOUCH_LDO4M_CTRL, 0, 0, &l4) ||
	    !tcm_pmic(TOUCH_PMIC_READ, TOUCH_LDO25M_CTRL, 0, 0, &l25)) {
		printf("akita touch: the power firmware did not answer a read of the PMIC: supplies left as they are\n");
		return;
	}
	if ((l4 & 0x80) && (l25 & 0x80)) {
		printf("akita touch: supplies on already (LDO4M %#x, LDO25M %#x)\n", l4, l25);
		return;
	}
	(void)tcm_pmic(TOUCH_PMIC_UPDATE, TOUCH_LDO4M_CTRL, 0x80, 0x80, NULL);
	(void)tcm_pmic(TOUCH_PMIC_UPDATE, TOUCH_LDO25M_CTRL, 0x80, 0x80, NULL);
	sleep_ms(5);
	printf("akita touch: supplies turned on (LDO4M %#x -> on, LDO25M %#x -> on)\n", l4, l25);
}

static void
touch_reset(void)
{
	wr(pin_reset + pin_reset_dat, rd(pin_reset + pin_reset_dat) & ~(1u << pin_reset_bit));
	sleep_ms(2);
	wr(pin_reset + pin_reset_dat, rd(pin_reset + pin_reset_dat) | (1u << pin_reset_bit));
	sleep_ms(chip_kind == 2 ? 200 : 100);
}

static bool
goodix_probe(void)
{
	static uint8_t info[GOODIX_MAX_READ];
	uint8_t version[28];
	uint32_t length, offset;

	if (!goodix_read(GOODIX_FW_VERSION, version, sizeof(version))) {
		printf("akita touch: the SPI transfer did not complete\n");
		return false;
	}
	if (!goodix_checksum_ok(version, sizeof(version))) {
		printf("akita touch: no valid version block (%02x %02x %02x %02x %02x %02x ... %02x %02x): is the chip powered "
		    "(U-Boot's $hakios_touch)?\n", version[0], version[1], version[2], version[3], version[4], version[5],
		    version[26], version[27]);
		return false;
	}
	printf("akita touch: chip \"%.6s\", firmware \"%.8s\" %02x.%02x.%02x.%02x\n", (const char *)version,
	    (const char *)version + 10, version[18], version[19], version[20], version[21]);

	if (!goodix_read(GOODIX_IC_INFO, info, 2)) {
		return false;
	}
	length = le16(info);
	if (length < 40 || length >= GOODIX_MAX_READ || !goodix_read(GOODIX_IC_INFO, info, length) ||
	    !goodix_checksum_ok(info, length)) {
		printf("akita touch: bad chip description (length %u)\n", length);
		return false;
	}
	/* the length, the version (16 bytes), the features (10), four counts, then five lists of 16-bit numbers */
	offset = 2 + 16 + 10 + 4;
	for (int i = 0; i < 5; i++) {
		if (offset >= length) {
			return false;
		}
		offset += 1 + 2u * info[offset];
	}
	/* then the "misc" part (122 bytes: touch_data_addr at 44, point_struct_len at 50), then the "other" (the size at 16) */
	if (offset + 122 + 20 + 2 > length) {
		printf("akita touch: chip description too short (%u, lists end at %u)\n", length, offset);
		return false;
	}
	command_address = le32(info + offset);          /* (the "misc" part begins with where commands are written) */
	touch_address = le32(info + offset + 44);
	point_length = le16(info + offset + 50);
	if (point_length < 8 || point_length > 32) {
		printf("akita touch: a finger's record is %u bytes? taking 8\n", point_length);
		point_length = 8;
	}
	if (le16(info + offset + 122 + 16) && le16(info + offset + 122 + 18)) {
		max_x = le16(info + offset + 122 + 16);
		max_y = le16(info + offset + 122 + 18);
	}
	printf("akita touch: report at %#x, %u bytes a finger, coordinates up to %u x %u\n", touch_address, point_length,
	    max_x, max_y);
	return touch_address != 0;
}

static struct {
	uint32_t polls, reports, touches, bad, last_x, last_y;
} seen;

static struct {
	bool down, seen;
	uint32_t x, y;
	uint64_t posted;                /* mach_absolute_time of its last sample handed on (the held finger's repeats) */
	/* (touch_jumps=1) */
	uint64_t down_at, chip_at;      /* when it came down; its last sample from the chip (not a repeat) */
	uint32_t down_x, down_y, travel, samples, chip_x, chip_y;
} contact[GOODIX_MAX_TOUCHES];

/*
 * Boot-arg touch_jumps=1 (11-11, the tester: "sliding things jumps when not intended"): each touch's coming down and
 * going up said -- where, how long, how far it went in all, how many samples, the chip's size (w) and pressure (p) of
 * the finger, how many fingers were down --, and any sample that moves a finger more than ~3 % of the screen in under
 * 25 ms from the chip's sample before (with the time and the record's raw bytes). The first 600 lines.
 */
static uint32_t jumps_on, jumps_said;

static uint64_t
abs_to_us(uint64_t abs)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(abs, &ns);
	return ns / 1000;
}

static uint32_t
fingers_down(void)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < GOODIX_MAX_TOUCHES; i++) {
		n += contact[i].down;
	}
	return n;
}
static uint32_t held_repeats;

/*
 * THE CHIP'S OWN PACE (11-11): the time between two reports while a finger is down, counted in buckets -- swipes felt
 * faster than the finger (the tester): a sample is stamped when it is posted, and UIKit takes a flick's velocity from
 * those stamps, so the looks' pace has to be well under the chip's. Said with the minute's line.
 */
static uint64_t report_last;            /* mach_absolute_time of the last report with a finger down (0: none) */
static uint32_t report_gaps[8];         /* <=1, <=2, <=4, <=6, <=8, <=10, <=17, longer (ms) */
static bool any_down;

static void
report_gap_count(void)
{
	uint64_t now = mach_absolute_time(), ns;

	if (report_last != 0) {
		absolutetime_to_nanoseconds(now - report_last, &ns);
		uint32_t us = (uint32_t)(ns / 1000);
		int b = us <= 1000 ? 0 : us <= 2000 ? 1 : us <= 4000 ? 2 : us <= 6000 ? 3 : us <= 8000 ? 4 : us <= 10000 ? 5 :
		    us <= 17000 ? 6 : 7;
		report_gaps[b]++;
	}
	report_last = now;
}

static void
goodix_report(const uint8_t *touches, uint32_t count)
{
	static unsigned shown;

	for (int i = 0; i < GOODIX_MAX_TOUCHES; i++) {
		contact[i].seen = false;
	}
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *t = touches + point_length * i;
		uint32_t id = t[0] >> 4;
		uint32_t x = le16(t + 2), y = le16(t + 4);

		if (id >= GOODIX_MAX_TOUCHES) {
			continue;
		}
		if (shown < 40) {
			shown++;
			printf("akita touch: finger %u at %u, %u (of %u x %u)\n", id, x, y, max_x, max_y);
		}
		seen.touches++;
		seen.last_x = x;
		seen.last_y = y;
		x = x >= max_x ? 65535 : x * 65535 / max_x;
		y = y >= max_y ? 65535 : y * 65535 / max_y;
		if (flip & 1) {
			x = 65535 - x;
		}
		if (flip & 2) {
			y = 65535 - y;
		}
		contact[id].seen = true;
		if (jumps_on) {
			uint64_t now = mach_absolute_time();
			uint32_t dx = x > contact[id].chip_x ? x - contact[id].chip_x : contact[id].chip_x - x;
			uint32_t dy = y > contact[id].chip_y ? y - contact[id].chip_y : contact[id].chip_y - y;

			if (!contact[id].down) {
				contact[id].down_at = now;
				contact[id].down_x = x;
				contact[id].down_y = y;
				contact[id].travel = contact[id].samples = 0;
				if (jumps_said++ < 600) {
					printf("akita touch: DOWN %u at %u, %u (w %u p %u major %u minor %u); %u fingers were down\n", id,
					    x, y, le16(t + 6), point_length > 8 ? t[8] : 0, point_length > 12 ? le16(t + 9) : 0,
					    point_length > 12 ? le16(t + 11) : 0, fingers_down());
				}
			} else {
				uint64_t us = abs_to_us(now - contact[id].chip_at);

				contact[id].travel += dx + dy;
				if (dx + dy > 2000 && us < 25000 && jumps_said++ < 600) {
					printf("akita touch: JUMP %u by %u, %u in %llu us (to %u, %u; w %u p %u); %u fingers; raw "
					    "%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x\n", id, dx, dy, us, x, y,
					    le16(t + 6), point_length > 8 ? t[8] : 0, fingers_down(), t[0], t[1], t[2], t[3], t[4], t[5],
					    t[6], t[7], t[8], t[9], t[10], t[11], t[12], t[13]);
				}
			}
			contact[id].samples++;
			contact[id].chip_at = now;
			contact[id].chip_x = x;
			contact[id].chip_y = y;
		}
		/*
		 * EVERY REPORT HANDED ON, moved or not (11-11): only changes were before, so a finger slowing down and stopping
		 * before it lifted sent nothing in its last moments, and UIKit flung with the speed it had before the stop --
		 * "slow and small swipes act as fast and big ones" (the tester). Apple's digitizer goes on reporting a resting
		 * finger; so does this, and the thread repeats the position while the chip is silent (see below).
		 */
		if (!contact[id].down) {
			hakios_touch_post(HAKIOS_TOUCH_DOWN, id, x, y);
		} else {
			hakios_touch_post(HAKIOS_TOUCH_MOVE, id, x, y);
		}
		contact[id].posted = mach_absolute_time();
		contact[id].down = true;
		contact[id].x = x;
		contact[id].y = y;
	}
	for (uint32_t id = 0; id < GOODIX_MAX_TOUCHES; id++) {
		if (contact[id].down && !contact[id].seen) {
			contact[id].down = false;
			hakios_touch_post(HAKIOS_TOUCH_UP, id, contact[id].x, contact[id].y);
			if (jumps_on && jumps_said++ < 600) {
				uint32_t dx = contact[id].x > contact[id].down_x ? contact[id].x - contact[id].down_x :
				    contact[id].down_x - contact[id].x;
				uint32_t dy = contact[id].y > contact[id].down_y ? contact[id].y - contact[id].down_y :
				    contact[id].down_y - contact[id].y;

				printf("akita touch: UP %u at %u, %u after %llu ms: %u, %u from where it came down, %u travelled, %u "
				    "samples\n", id, contact[id].x, contact[id].y, abs_to_us(mach_absolute_time() - contact[id].down_at) / 1000,
				    dx, dy, contact[id].travel, contact[id].samples);
			}
		}
	}
	any_down = false;
	for (uint32_t id = 0; id < GOODIX_MAX_TOUCHES; id++) {
		any_down = any_down || contact[id].down;
	}
	if (any_down) {
		report_gap_count();
	} else {
		report_last = 0;
	}
}

/* read the report if there is one, and tell the chip it has been read */
static void
goodix_poll(void)
{
	static uint8_t report[GOODIX_HEADER + 32 * GOODIX_MAX_TOUCHES + 2];
	static unsigned bad;
	const uint8_t zero = 0;
	uint32_t first = GOODIX_HEADER + 2 * point_length + 2;  /* the header and two fingers: most of the time, all */
	uint32_t count;

	seen.polls++;
	if (!goodix_read(touch_address, report, first) || report[0] == 0) {
		return;
	}
	seen.reports++;
	count = report[2] & 0xf;
	if ((report[0] & GOODIX_STATUS_TOUCH) && count > 2 && count <= GOODIX_MAX_TOUCHES &&
	    !goodix_read(touch_address + first, report + first, point_length * count + 2 - (first - GOODIX_HEADER))) {
		return;
	}
	goodix_write(touch_address, &zero, 1);
	if (!goodix_checksum_ok(report, GOODIX_HEADER)) {
		seen.bad++;
		if (bad++ < 8) {
			printf("akita touch: bad report header: %02x %02x %02x %02x %02x %02x %02x %02x\n", report[0], report[1],
			    report[2], report[3], report[4], report[5], report[6], report[7]);
		}
		return;
	}
	if (report[0] & GOODIX_STATUS_REQUEST) {
		if ((report[2] & 0xf) == GOODIX_REQUEST_RESET || report[2] == GOODIX_REQUEST_RESET) {
			printf("akita touch: the chip asks to be reset\n");
			touch_reset();
		}
		return;
	}
	if (!(report[0] & GOODIX_STATUS_TOUCH)) {
		return;
	}
	if (count > GOODIX_MAX_TOUCHES ||
	    (count && !goodix_checksum_ok(report + GOODIX_HEADER, count * point_length + 2))) {
		seen.bad++;
		if (bad++ < 8) {
			printf("akita touch: bad report (%u touches)\n", count);
		}
		return;
	}
	goodix_report(report + GOODIX_HEADER, count);
}

/* ---- the Synaptics TouchComm v1 protocol (the Pixel 9a's S3908; Google's synaptics_touch, syna_gtd/tcm) ------------- */

/*
 * (tegu, 2026-12-16) What Android's driver said of this chip: TouchComm v1, no CRC, application firmware in its own
 * flash at power on (no reflash: "Device firmware ID: 4455216, image build id: 4455216"), S3908GA1B0-15.0, reads of up
 * to 2048 bytes, writes of 1024. A message from the chip: 0xa5, a status or report code, a 16-bit length (LE); then,
 * when there is more, a second read: 0xa5, 0x03 ("continued read"), the payload, 0x5a. The host clocks 0xff while it
 * reads. A command: the command byte, a 16-bit length, the payload; the answer is read as a message (polled).
 */
#define TCM_MARKER              0xa5
#define TCM_MAX_READ            2048
#define TCM_STATUS_IDLE         0x00
#define TCM_STATUS_OK           0x01
#define TCM_STATUS_CONTINUED    0x03
#define TCM_REPORT_IDENTIFY     0x10
#define TCM_REPORT_TOUCH        0x11
#define TCM_CMD_IDENTIFY        0x02
#define TCM_CMD_RUN_APP         0x14
#define TCM_CMD_GET_APP_INFO    0x20
#define TCM_CMD_SET_DYNAMIC     0x24
#define TCM_CMD_GET_TR_CONFIG   0x25
#define TCM_CMD_SET_TR_CONFIG   0x26
#define TCM_DC_CONTINUOUSLY     0xf5

static uint8_t tcm_tx[TCM_MAX_READ + 8], tcm_rx[TCM_MAX_READ + 8];
static uint8_t tcm_msg[TCM_MAX_READ];   /* the last message's payload */
static uint32_t tcm_msg_length;
static uint8_t tcm_config[256];         /* the touch report's format, as the chip has it */
static uint32_t tcm_config_length, tcm_max_objects = 10;
static bool tcm_own_format;
static uint32_t tcm_format_max = 13;    /* the app info's max_touch_report_config_size: the format padded to it */
static uint32_t tcm_codes[8], tcm_unmarked; /* (diagnosis) messages read: idle, ok, other status, identify, touch, other report */
static uint8_t tcm_last_head[4];             /* the format set here: a count, then per object index, class, x, y */

/* a message from the chip: its code (0xff: none, or not one), its payload in tcm_msg */
static uint8_t
tcm_read_message(void)
{
	uint32_t length;
	uint8_t code;

	memset(tcm_tx, 0xff, 4);
	if (!spi_transfer(tcm_tx, tcm_rx, 4)) {
		return 0xff;
	}
	memcpy(tcm_last_head, tcm_rx, 4);
	if (tcm_rx[0] != TCM_MARKER) {
		tcm_unmarked++;
		return 0xff;
	}
	code = tcm_rx[1];
	tcm_codes[code == 0 ? 0 : code == 1 ? 1 : code < 0x10 ? 2 : code == 0x10 ? 3 : code == 0x11 ? 4 : 5]++;
	length = tcm_rx[2] | tcm_rx[3] << 8;
	tcm_msg_length = 0;
	if (length == 0) {
		return code;
	}
	if (length + 3 > TCM_MAX_READ) {
		printf("akita touch: a message of %u bytes (code %#x): too long\n", length, code);
		return 0xff;
	}
	delay_for_interval(80, NSEC_PER_USEC);          /* the bus's turnaround */
	memset(tcm_tx, 0xff, length + 3);
	if (!spi_transfer(tcm_tx, tcm_rx, length + 3) || tcm_rx[0] != TCM_MARKER || tcm_rx[1] != TCM_STATUS_CONTINUED) {
		static unsigned said;

		if (said++ < 8) {
			printf("akita touch: the rest of a message (code %#x, %u bytes) did not come: %02x %02x\n", code, length,
			    tcm_rx[0], tcm_rx[1]);
		}
		return 0xff;
	}
	memcpy(tcm_msg, tcm_rx + 2, length);
	tcm_msg_length = length;
	return code;
}

static void tcm_touch_report(void);

/* a command, and its answer's code (0xff: none in 3 s); touch reports that come meanwhile are handled */
static uint8_t
tcm_command(uint8_t command, const uint8_t *payload, uint32_t n)
{
	if (n + 3 > 1024) {
		return 0xff;
	}
	tcm_tx[0] = command;
	tcm_tx[1] = (uint8_t)n;
	tcm_tx[2] = (uint8_t)(n >> 8);
	if (n) {
		memcpy(tcm_tx + 3, payload, n);
	}
	if (!spi_transfer(tcm_tx, NULL, n + 3)) {
		return 0xff;
	}
	for (int tries = 0; tries < 1500; tries++) {
		uint8_t code;

		sleep_ms(2);
		code = tcm_read_message();
		if (code == 0xff || code == TCM_STATUS_IDLE) {
			continue;
		}
		if (code == TCM_REPORT_TOUCH) {
			tcm_touch_report();
			continue;
		}
		if (code >= 0x10) {             /* another report (an identify after a reset): not the answer */
			continue;
		}
		return code;
	}
	return 0xff;
}

/* bits from the report, least significant first (syna_tcm_get_touch_data) */
static uint32_t
tcm_bits(const uint8_t *report, uint32_t size, uint32_t offset, uint32_t bits)
{
	uint32_t out = 0, done = 0;

	if (bits == 0 || bits > 32 || offset + bits > size * 8) {
		return 0;
	}
	while (done < bits) {
		uint32_t byte = report[(offset + done) / 8], shift = (offset + done) % 8, take = 8 - shift;

		if (take > bits - done) {
			take = bits - done;
		}
		out |= ((byte >> shift) & ((1u << take) - 1)) << done;
		done += take;
	}
	return out;
}

/* a touch report: the fingers in it, handed on as the Goodix driver's are (8-byte records: id << 4, -, x, y, -) */
static void
tcm_touch_report(void)
{
	static uint8_t points[16 * GOODIX_MAX_TOUCHES + 16];
	static unsigned said;
	const uint8_t *r = tcm_msg;
	uint32_t size = tcm_msg_length, count = 0, fingers = 0;
	uint32_t id[GOODIX_MAX_TOUCHES], cls[GOODIX_MAX_TOUCHES], x[GOODIX_MAX_TOUCHES], y[GOODIX_MAX_TOUCHES];

	seen.reports++;
	if (tcm_own_format) {
		uint32_t n = size ? r[0] : 0;

		for (uint32_t i = 0; i < n && 1 + 6 * i + 6 <= size && count < GOODIX_MAX_TOUCHES; i++) {
			const uint8_t *o = r + 1 + 6 * i;

			id[count] = o[0];
			cls[count] = o[1];
			x[count] = o[2] | o[3] << 8;
			y[count] = o[4] | o[5] << 8;
			count++;
		}
	} else {
		/* the chip's own format, walked as syna_tcm_parse_touch_report does (unknown fields skipped by their bits) */
		uint32_t idx = 0, offset = 0, loop_start = 0, active = 0, done = 0, obj = 0, ox = 0, oy = 0, oc = 0;
		bool have_active = false, in_loop = false;

		while (idx < tcm_config_length && count < GOODIX_MAX_TOUCHES) {
			uint8_t code = tcm_config[idx++];
			uint32_t bits, v;

			if (code == 0x00) {
				break;
			}
			if (code == 0x01 || code == 0x02) {
				loop_start = idx;
				in_loop = true;
				done = 0;
				continue;
			}
			if (code == 0x03) {
				if (oc != 0) {
					id[count] = obj;
					cls[count] = oc;
					x[count] = ox;
					y[count] = oy;
					count++;
				}
				oc = 0;
				done++;
				if (in_loop && ((have_active && done < active) ||
				    (!have_active && offset + 8 <= size * 8 && done < tcm_max_objects))) {
					idx = loop_start;
				} else {
					in_loop = false;
				}
				continue;
			}
			if (code == 0x04) {
				offset = (offset + 7) / 8 * 8;
				continue;
			}
			if (idx >= tcm_config_length) {
				break;
			}
			bits = tcm_config[idx++];
			v = tcm_bits(r, size, offset, bits);
			offset += bits;
			switch (code) {
			case 0x06: obj = v; break;
			case 0x07: oc = v; break;
			case 0x08: ox = v; break;
			case 0x09: oy = v; break;
			case 0x18: active = v; have_active = true; break;
			default: break;
			}
		}
	}
	for (uint32_t i = 0; i < count; i++) {
		uint8_t *t = points + 8 * fingers;

		/* 1 finger, 2 gloved, 5 a small object; not 0 (lifted), 3 a stylus, 6 a palm, 8 an edge, 9 hovering */
		if (!(cls[i] == 1 || cls[i] == 2 || cls[i] == 5) || id[i] >= GOODIX_MAX_TOUCHES) {
			continue;
		}
		memset(t, 0, 16);
		t[0] = (uint8_t)(id[i] << 4);
		t[2] = (uint8_t)x[i];
		t[3] = (uint8_t)(x[i] >> 8);
		t[4] = (uint8_t)y[i];
		t[5] = (uint8_t)(y[i] >> 8);
		fingers++;
	}
	if (said < 12 && count) {
		said++;
		printf("akita touch: report of %u bytes: %u objects, the first: id %u class %u at %u, %u\n", size, count, id[0],
		    cls[0], x[0], y[0]);
	}
	point_length = 8;
	goodix_report(points, fingers);
}

/* the chip after a reset: identified, in its application firmware, its size known, the report's format set */
static bool
tcm_probe(void)
{
	static const uint8_t format[] = {
		0x18, 8,                /* the number of active objects */
		0x01,                   /* for each active object: */
		0x06, 8, 0x07, 8,       /*   its index, its class */
		0x08, 16, 0x09, 16,     /*   x, y */
		0x03, 0x00,
	};
	uint8_t code = 0xff;

	tcm_power_on();
	touch_reset();
	for (int tries = 0; tries < 50 && code != TCM_REPORT_IDENTIFY; tries++) {
		code = tcm_read_message();
		if (code != TCM_REPORT_IDENTIFY) {
			sleep_ms(10);
		}
	}
	if (code != TCM_REPORT_IDENTIFY) {
		code = tcm_command(TCM_CMD_IDENTIFY, NULL, 0);
		if (code != TCM_STATUS_OK) {
			printf("akita touch: no TouchComm chip answers (identify: %#x; first bytes %02x %02x %02x %02x): is it "
			    "powered (U-Boot's zuma touch)?\n", code, tcm_rx[0], tcm_rx[1], tcm_rx[2], tcm_rx[3]);
			return false;
		}
	}
	if (tcm_msg_length >= 24) {
		printf("akita touch: TouchComm v%u, mode %#x, \"%.16s\", build %u, writes of %u bytes at most\n", tcm_msg[0],
		    tcm_msg[1], (const char *)tcm_msg + 2, le32(tcm_msg + 18), le16(tcm_msg + 22));
	}
	if (tcm_msg_length >= 2 && tcm_msg[1] != 0x01) {
		printf("akita touch: not in its application firmware (mode %#x): started\n", tcm_msg[1]);
		(void)tcm_command(TCM_CMD_RUN_APP, NULL, 0);
		sleep_ms(200);
		code = tcm_command(TCM_CMD_IDENTIFY, NULL, 0);
		if (code != TCM_STATUS_OK || tcm_msg_length < 2 || tcm_msg[1] != 0x01) {
			printf("akita touch: still not (%#x, mode %#x)\n", code, tcm_msg_length >= 2 ? tcm_msg[1] : 0);
			return false;
		}
	}
	code = tcm_command(TCM_CMD_GET_APP_INFO, NULL, 0);
	if (code == TCM_STATUS_OK && tcm_msg_length >= 38) {
		max_x = le16(tcm_msg + 32) + 1;
		max_y = le16(tcm_msg + 34) + 1;
		tcm_max_objects = le16(tcm_msg + 36);
		tcm_format_max = le16(tcm_msg + 12);
		printf("akita touch: application status %u, %u x %u, %u objects at most\n", le16(tcm_msg + 2), max_x, max_y,
		    tcm_max_objects);
		if (max_x < 100 || max_y < 100) {
			max_x = 1080;
			max_y = 2424;
		}
	} else {
		printf("akita touch: no application info (%#x); %u x %u taken\n", code, max_x, max_y);
	}
	{
		/* padded with zeros (TOUCH_REPORT_END) to the chip's size for it, as Google's driver sends it */
		static uint8_t padded[256];
		uint32_t n = tcm_format_max >= sizeof(format) && tcm_format_max <= sizeof(padded) ? tcm_format_max :
		    (uint32_t)sizeof(format);

		memset(padded, 0, sizeof(padded));
		memcpy(padded, format, sizeof(format));
		code = tcm_command(TCM_CMD_SET_TR_CONFIG, padded, n);
		printf("akita touch: the report's format sent, %u bytes (the chip's size %u): %#x\n", n, tcm_format_max, code);
	}
	tcm_own_format = code == TCM_STATUS_OK;
	if (tcm_own_format) {
		printf("akita touch: the report's format set: a count, then index, class, x, y\n");
	} else {
		code = tcm_command(TCM_CMD_GET_TR_CONFIG, NULL, 0);
		tcm_config_length = code == TCM_STATUS_OK && tcm_msg_length <= sizeof(tcm_config) ? tcm_msg_length : 0;
		memcpy(tcm_config, tcm_msg, tcm_config_length);
		printf("akita touch: the report's format: ours not taken; the chip's, %u bytes: %02x %02x %02x %02x %02x %02x %02x "
		    "%02x %02x %02x %02x %02x\n", tcm_config_length, tcm_config[0], tcm_config[1], tcm_config[2], tcm_config[3],
		    tcm_config[4], tcm_config[5], tcm_config[6], tcm_config[7], tcm_config[8], tcm_config[9], tcm_config[10],
		    tcm_config[11]);
		if (tcm_config_length == 0) {
			return false;
		}
	}
	{
		/* every scan reported, a resting finger too (Android: "Enable continuous report") */
		const uint8_t dc[3] = { TCM_DC_CONTINUOUSLY, 1, 0 };

		code = tcm_command(TCM_CMD_SET_DYNAMIC, dc, sizeof(dc));
		printf("akita touch: continuous reports %s (%#x)\n", code == TCM_STATUS_OK ? "on" : "NOT on", code);
	}
	{
		const uint8_t touch = TCM_REPORT_TOUCH;

		code = tcm_command(0x05 /* ENABLE_REPORT */, &touch, 1);
		printf("akita touch: touch reports enabled: %#x; the interrupt pin (gpn0): CON %#x DAT %#x\n", code,
		    rd(pin_int), rd(pin_int + 4));
	}
	return true;
}

/* a message if there is one: a touch report handled, the chip's own reset noticed */
static void
tcm_poll(void)
{
	uint8_t code;

	seen.polls++;
	code = tcm_read_message();
	if (seen.polls % 5000 == 0) {
		printf("akita touch: messages in %u looks: idle %u, ok %u, other status %u, identify %u, touch %u, other report %u; "
		    "no marker %u; the last header %02x %02x %02x %02x; interrupt pin DAT %#x\n", seen.polls, tcm_codes[0],
		    tcm_codes[1], tcm_codes[2], tcm_codes[3], tcm_codes[4], tcm_codes[5], tcm_unmarked, tcm_last_head[0],
		    tcm_last_head[1], tcm_last_head[2], tcm_last_head[3], rd(pin_int + 4));
	}
	if (code == TCM_REPORT_TOUCH) {
		tcm_touch_report();
	} else if (code == TCM_REPORT_IDENTIFY) {
		printf("akita touch: the chip reset itself: set up again\n");
		(void)tcm_probe();
	}
}

/* ---- the thread -------------------------------------------------------------------------------------------------- */

static bool
interrupt_line_low(void)
{
	return (rd(pin_int + 4) & 1u) == 0;
}

/*
 * (11-19) A command to the chip, as Google's driver sends one (goodix_brl_hw.c, brl_send_cmd): at the command address
 * { state 0, ack 0, the length (itself, the command, its data and two bytes of sum), the command, the data, the sum of
 * those bytes }; the chip then writes 0x80 into the ack. False: not taken.
 */
static bool
goodix_command(uint8_t command, const uint8_t *data, uint32_t n)
{
	uint8_t m[16] = { 0, 0, (uint8_t)(4 + n), command }, back[2] = { 0, 0 };
	uint32_t sum = 0;

	if (command_address == 0 || n > 8) {
		return false;
	}
	memcpy(m + 4, data, n);
	for (uint32_t i = 2; i < 4 + n; i++) {
		sum += m[i];
	}
	m[4 + n] = (uint8_t)sum;
	m[5 + n] = (uint8_t)(sum >> 8);
	if (!goodix_write(command_address, m, 6 + n)) {
		return false;
	}
	for (int tries = 0; tries < 20; tries++) {
		sleep_ms(2);
		if (goodix_read(command_address, back, sizeof(back)) && back[1] == 0x80) {
			return true;
		}
	}
	printf("akita touch: command %#x not acknowledged (state %#x, ack %#x)\n", command, back[0], back[1]);
	return false;
}

/*
 * (11-19) THE CHIP SET AS ANDROID SETS IT. The tester's swipes recorded on Android (getevent, 54 strokes): a report
 * every 4.08 ms without fail while a finger is down -- 2692 of 2900 gaps at 4 ms, a resting finger too -- where this
 * driver saw the chip report "on only some scans", 18 % of the gaps over 17 ms, and repeats positions itself. Android's
 * driver (goodix_brl_touch.ko, disassembled) turns on CONTINUOUS REPORTING (command 0xc6, data 0: every scan is
 * reported) and sets the report rate to 240 a second (0x9d, data 0; 1 would be 120). The chip's own coordinate
 * filter, grip and palm rejection are left as they come (on). Boot-arg touch_android=0: not sent, as before.
 */
static void
goodix_set_as_android(void)
{
	static const uint8_t zero[1] = { 0 };
	uint32_t on = 1;
	bool continuous, rate;

	PE_parse_boot_argn("touch_android", &on, sizeof(on));
	if (!on) {
		return;
	}
	rate = goodix_command(0x9d, zero, 1);
	continuous = goodix_command(0xc6, zero, 1);
	printf("akita touch: as Android sets the chip: 240 reports a second %s, every scan reported %s\n", rate ? "taken" : "NOT taken",
	    continuous ? "taken" : "NOT taken");
}

static void
akita_touch_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint32_t poll_us = 4000, idle = 0, idle_looks;     /* 250 a second: about two looks in each 120 Hz refresh */
	uint32_t dark_us = 30000;
	uint32_t fast_us = 1000;                /* (11-11) while a finger is down, and 100 ms after: see below */
	uint64_t fast_until = 0, fast_span;
	bool found = false;

	PE_parse_boot_argn("touch_poll_us", &poll_us, sizeof(poll_us));
	if (poll_us < 250 || poll_us > 100000) {
		poll_us = 4000;
	}
	PE_parse_boot_argn("touch_fast_us", &fast_us, sizeof(fast_us));
	if (fast_us < 250 || fast_us > poll_us) {
		fast_us = poll_us;
	}
	nanoseconds_to_absolutetime(100 * NSEC_PER_MSEC, &fast_span);
	idle_looks = 80000 / poll_us;

	spi_clock_on();
	if (!spi_init()) {
		printf("akita touch: the SPI controller does not keep what is written: its clock is off\n");
		thread_terminate(current_thread());
		return;
	}
	for (int attempt = 0; attempt < 3 && !found; attempt++) {
		if (attempt == 2) {
			printf("akita touch: resetting the chip\n");
			touch_reset();
		}
		found = chip_kind == 2 ? tcm_probe() : goodix_probe();
		if (!found) {
			sleep_ms(200);
		}
	}
	if (!found) {
		printf("akita touch: no touch screen\n");
		thread_terminate(current_thread());
		return;
	}
	if (chip_kind != 2) {
		goodix_set_as_android();
	}
	PE_parse_boot_argn("touch_dark_us", &dark_us, sizeof(dark_us));
	printf("akita touch: ready; the interrupt line is looked at every %u us\n", poll_us);
	uint64_t next_say = 0, minute;

	nanoseconds_to_absolutetime(60 * NSEC_PER_SEC, &minute);
	for (unsigned tick = 1;; tick++) {
		/*
		 * LOOKED AT EVERY fast_us (1 ms) WHILE A FINGER IS DOWN, and for 100 ms after the last report (11-11): a sample is
		 * stamped when it is read, so 4 ms between looks put up to 4 ms of error into the stamps UIKit takes a flick's
		 * velocity from -- swipes that ran ahead of the finger. touch_fast_us=N, 4000 for the old pace.
		 */
		bool fast = any_down || mach_absolute_time() < fast_until;
		/* (11-19, a measurement: how long this loop really sleeps while a finger is down, and how long a read takes --
		 * the chip reports every 4 ms now and the reports still came 8-10 ms apart) */
		static uint64_t woke_before;
		static uint32_t wake_gap[6], read_us_sum, read_us_max, reads;
		uint64_t woke = mach_absolute_time(), span = 0;

		if (fast && woke_before != 0) {
			absolutetime_to_nanoseconds(woke - woke_before, &span);
			wake_gap[span <= 1500000 ? 0 : span <= 2500000 ? 1 : span <= 4500000 ? 2 : span <= 9000000 ? 3 : span <= 17000000 ? 4 : 5]++;
		}
		woke_before = woke;
		if (tick % 4096 == 0 && reads != 0) {
			printf("akita touch: timing: the loop's wakes with a finger down (ms): <=1.5 %u, <=2.5 %u, <=4.5 %u, <=9 %u, <=17 %u, longer "
			    "%u; a read of the chip: %u us on average, %u at most (%u reads)\n", wake_gap[0], wake_gap[1], wake_gap[2], wake_gap[3],
			    wake_gap[4], wake_gap[5], read_us_sum / reads, read_us_max, reads);
		}

		/*
		 * (11-19) WITH A FINGER DOWN THE REPORT IS READ AT EVERY LOOK, the line low or not. The loop wakes every
		 * millisecond and a read takes 0.1 ms (measured), yet reports came 8-10 ms apart and often 17 or more, where
		 * Android has one every 4 ms: the chip's line is low too briefly for a look a millisecond apart to catch every
		 * time (Linux takes its falling edge as an interrupt). A report that is not there costs one short read.
		 */
		/* (... and with no finger down but the panel lit, at every look too -- 250 a second: a finger coming down is
		 * then seen within 4 ms, not at the next time its brief pulse happens to be caught or 80 ms later) */
		if (interrupt_line_low() || fast || !akita_display_dark()) {
			uint64_t t0 = mach_absolute_time(), took = 0;

			unsigned reports_before = seen.reports;

			idle = 0;
			chip_kind == 2 ? tcm_poll() : goodix_poll();
			absolutetime_to_nanoseconds(mach_absolute_time() - t0, &took);
			read_us_sum += (uint32_t)(took / 1000);
			read_us_max = (uint32_t)(took / 1000) > read_us_max ? (uint32_t)(took / 1000) : read_us_max;
			reads++;
			if (seen.reports != reports_before) {
				/* (only a report that came keeps the fast pace: a look that found none must not -- it kept the loop at
				 * a thousand wakes a second for good) */
				fast_until = mach_absolute_time() + fast_span;
			}
		} else if (++idle >= (fast ? idle_looks * (poll_us / fast_us) : idle_looks)) {
			idle = 0;
			chip_kind == 2 ? tcm_poll() : goodix_poll();
		}
		if (any_down) {
			/*
			 * A FINGER DOWN AND THE CHIP SILENT for more than a refresh: its position again, stamped now (11-11). The chip
			 * scans at ~240 Hz but reports on only some scans -- 18 % of the gaps between moves over 17 ms while the tester
			 * swiped -- and a resting finger may not be reported at all.
			 */
			uint64_t now = mach_absolute_time(), refresh;

			nanoseconds_to_absolutetime(8333 * NSEC_PER_USEC, &refresh);
			for (uint32_t id = 0; id < GOODIX_MAX_TOUCHES; id++) {
				if (contact[id].down && now - contact[id].posted >= refresh) {
					hakios_touch_post(HAKIOS_TOUCH_MOVE, id, contact[id].x, contact[id].y);
					contact[id].posted = now;
					held_repeats++;
				}
			}
		}
		if (mach_absolute_time() >= next_say) {
			if (next_say != 0) {
				printf("akita touch: so far %u reports in %u looks (%u bad), %u finger positions, the last at %u, %u; "
				    "interrupt line %s; between reports with a finger down (ms): <=1 %u, <=2 %u, <=4 %u, <=6 %u, <=8 %u, "
				    "<=10 %u, <=17 %u, longer %u; %u positions repeated while the chip was silent\n", seen.reports,
				    seen.polls, seen.bad, seen.touches, seen.last_x, seen.last_y, interrupt_line_low() ? "low" : "high",
				    report_gaps[0], report_gaps[1], report_gaps[2], report_gaps[3], report_gaps[4], report_gaps[5],
				    report_gaps[6], report_gaps[7], held_repeats);
			}
			next_say = mach_absolute_time() + minute;
		}
		/* (no leeway: a 1 ms sleep may otherwise be coalesced into a much later wake)
		 * WHILE THE PANEL IS DARK (11-15) the line is looked at every dark_us (30 ms; touch_dark_us=N, 0: as when lit):
		 * 250 wakes a second of a locked phone otherwise, half of what kept its cores from staying down. A tap is
		 * still seen (a finger is down longer than that), and with a finger down the pace is the fast one at once. */
		delay_for_interval_with_leeway(fast ? fast_us : dark_us != 0 && akita_display_dark() ? dark_us : poll_us, 0,
		    NSEC_PER_USEC);
	}
}

static void
akita_touch_start(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	thread_t thread;

	/*
	 * (11-11) at the highest ordinary kernel priority, BASEPRI_PREEMPT_HIGH (93): while the tester swiped, 19 % of the
	 * moves came more than 17 ms after the one before -- the looks slipping behind busy threads, the report waiting or
	 * overwritten -- and a hitch then a jump is what UIKit's velocity reads as a fast flick
	 */
	if (kernel_thread_start_priority(akita_touch_thread, NULL, 93, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		printf("akita touch: no thread\n");
	}
}

__startup_func
static void
akita_touch_init(void)
{
	uint32_t enabled = 0;
	uint64_t deadline;
	static thread_call_t start;

	if (!PE_parse_boot_argn("touchscreen", &enabled, sizeof(enabled)) || !enabled) {
		return;
	}
	PE_parse_boot_argn("touch_flip", &flip, sizeof(flip));
	PE_parse_boot_argn("touch_jumps", &jumps_on, sizeof(jumps_on));
	spi = ml_io_map(SPI_PHYS, 0x1000);
	cmu = ml_io_map(CMU_PHYS, 0x2000);
	sysreg = ml_io_map(SYSREG_PHYS, 0x1000);
	pin_int = ml_io_map(PIN_INT_PHYS, 0x1000);
	chip_kind = enabled;
	if (chip_kind == 2) {
		pin_reset_dat = 0x24;
		pin_reset_bit = 1;
		max_y = 2424;
	}
	pin_reset = ml_io_map(chip_kind == 2 ? PIN_RESET_PHYS_TEGU : PIN_RESET_PHYS, 0x1000);
	if (!spi || !cmu || !sysreg || !pin_int || !pin_reset) {
		printf("akita touch: could not map its registers; off\n");
		return;
	}
	/* a thread of its own once the kernel is up: started from a thread call, a second from now */
	start = thread_call_allocate(akita_touch_start, NULL);
	clock_interval_to_deadline(1, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(start, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, akita_touch_init);
