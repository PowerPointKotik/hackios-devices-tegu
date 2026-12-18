/*
 * The Pixel 9a's battery, for Darwin: the fuel gauge and the charger of its MAX77779, read over I2C every ten seconds
 * (fuelgauge=1; caiman's zbatt=1 is accepted too), and handed to drivers/power/hakios.battery.c (hakios_battery_report),
 * which keeps them for the kern.hakios.battery_* sysctls and passes them on to HakiosBattery, the IOPMPowerSource the
 * status bar's battery, the lock screen's "Charging" and Settings > Battery read.
 *
 * Ported from the Pixel 9 Pro (caiman, the same Tensor G4 / zumapro and the same MAX77779 on hsi2c_6): HakiOS caiman's
 * driver in appmeloncreator/iTensor, branch kernel, drivers/board/zuma_usb_net.c (2026-12-10). The bus, the chips and
 * their registers are the same on the Pixel 9a (device.conf: MAX77779 fuel gauge and charger on hsi2c6 0x108d0000).
 * Not yet run on a Pixel 9a.
 *
 * The bus: hsi2c_6 at 0x108d0000 (USI6 of PERIC0). Android's bootloader leaves it ready: USI6 in I2C mode, its clocks
 * on, the pins (gpp12-0/1 function 3) and the controller's timing for its speed. Nothing of that is changed here except
 * the controller's own transfer registers: the Exynos HSI2C's auto mode, polled (no interrupt is enabled at the GIC),
 * every wait bounded, a software reset (timing put back as it was) after a failed transfer.
 *
 * The chips (caiman's, read on the Pixel 9 Pro):
 *   gauge 0x36 (MAX77779 ModelGauge m5, MAX1720x layout): 0x06 RepSOC, 0x0d MixSOC, 0x0e AvSOC in 1/256 %, 0x1a VCell
 *               in 78.125 uV, 0x1b Temp in 1/256 C, 0x1c Current (0x1d AvgCurrent) in 1.5625 uV over the 2 mOhm sense
 *               resistor, 0x10 FullCapRep and 0x18 DesignCap in 5 uVh over it. Read only: the gauge is never written.
 *   charger 0x69: CHG_INT 0xb0 .. CHG_CNFG_17 0xcd; CHG_INT_OK 0xb6, CHG_DETAILS_00..02 0xb7..0xb9, CHG_CNFG_00 0xbc
 *               (MODE [3:0], 5 = charger and buck on), CHG_CNFG_02 0xbe (CHGCC), CHG_CNFG_09 0xc5 (CHGIN_ILIM).
 *   TCPC 0x25 (the MAX77779's USB-C port controller, TCPCI, product 0x7779): 0x1d CC_STATUS, 0x1e POWER_STATUS (bit 2
 *               VBUS), 0x10 ALERT.
 *
 * Charging by what the cable offers (caiman's zc_policy): the input limit follows the source's CC advertisement
 * (CHG_CNFG_09 CHGIN_ILIM [6:0], 100 mA + 25 mA a step from 3: 0x13 500 mA, 0x3b 1.5 A, 0x77 3.0 A); the battery's
 * charge current (CHG_CNFG_02 CHGCC, 100 mA + 50 mA a step from 2) goes to 2 A only between 10 and 40 C, else back to
 * the bootloader's 0x1d (1.45 A). No USB PD: 5 V only. Boot-arg zcharge=0: left alone.
 *
 * The charge current's thermal limit (Android's fcc cooling device, from hakios.akita_dvfs.c's controllers): asked for
 * from any thread, written by this driver's own thread on its next look (the I2C is its). kern.hakios.charge_limit_ma
 * (0: none).
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.input.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

#define HSI2C_PHYS              0x108d0000UL    /* hsi2c_6, USI6 of PERIC0 */

/* the HSI2C's registers (U-Boot's struct exynos5_hsi2c) */
#define CTL                     0x00
#define FIFO_CTL                0x04
#define INT_STAT                0x24
#define FIFO_STAT               0x30
#define TX_DATA                 0x34
#define RX_DATA                 0x38
#define CONF                    0x40
#define AUTO_CONF               0x44
#define TIMING_HS1              0x54
#define TRANS_STATUS            0x50
#define ADDR                    0x70
#define USI_CON                 0xc4
#define USI_OPTION              0xc8

#define CTL_FUNC_I2C            (1u << 0)
#define CTL_MASTER              (1u << 3)
#define CTL_RXCHON              (1u << 6)
#define CTL_TXCHON              (1u << 7)
#define CTL_SW_RST              (1u << 31)
#define FIFO_RX_EN              (1u << 0)
#define FIFO_TX_EN              (1u << 1)
#define CONF_AUTO               (1u << 31)
#define AUTO_READ               (1u << 16)
#define AUTO_STOP               (1u << 17)
#define AUTO_RUN                (1u << 31)
#define INT_TRANS_DONE          (1u << 7)
#define INT_ERRORS              (0xfu << 8)     /* abort, no ack, no device, timeout */
#define FIFO_RX_EMPTY           (1u << 24)
#define FIFO_TX_EMPTY           (1u << 8)
#define RX_LVL(s)               (((s) >> 16) & 0x7f)
#define MASTER_BUSY             (1u << 17)

#define GAUGE                   0x36
#define CHARGER                 0x69
#define TCPC                    0x25
#define TCPC_ALERT              0x10
#define TCPC_CC_STATUS          0x1d
#define TCPC_POWER_STATUS       0x1e
#define RSENSE_MOHM             2

#define CHG_INT_OK              0xb6
#define CHG_DETAILS_01          0xb8
#define CHG_CNFG_00             0xbc
#define CHG_CNFG_02             0xbe
#define CHG_CNFG_09             0xc5

#if defined(HAKIOS_AKITA_USB)
extern bool akita_usb_host_configured(void);    /* drivers/usb/hakios.akita_usb.c */
extern void akita_usb_reconnect(void);          /* drivers/usb/hakios.akita_usb.c */
#else
static bool akita_usb_host_configured(void) { return false; }
static void akita_usb_reconnect(void) { }
#endif

static vm_offset_t i2c;
static uint32_t saved_conf, saved_timing[7], saved_trailing;
static uint64_t reads, failures, resets;
static char last[256] = "not started";
static char first[256];
static char dump[1400];
static char charge_state[160] = "not looked";
static char i2c_last[200] = "nothing asked";

static LCK_GRP_DECLARE(batt_grp, "akita-battery");
static LCK_MTX_DECLARE(batt_lock, &batt_grp);

static inline uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(i2c + off);
}

static inline void
wr(uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(i2c + off) = v;
}

/* until (register & mask) == want, at most usecs; true if it came */
static bool
wait_for(uint32_t off, uint32_t mask, uint32_t want, unsigned usecs)
{
	for (unsigned i = 0; i < usecs / 10; i++) {
		if ((rd(off) & mask) == want) {
			return true;
		}
		delay(10);
	}
	return (rd(off) & mask) == want;
}

static void
bus_reset(void)
{
	resets++;
	wr(CTL, rd(CTL) | CTL_SW_RST);
	delay(10);
	wr(CTL, rd(CTL) & ~CTL_SW_RST);
	wr(CONF, saved_conf | CONF_AUTO);
	for (unsigned i = 0; i < 7; i++) {
		wr(TIMING_HS1 + 4 * i, saved_timing[i]);
	}
	wr(USI_OPTION, saved_trailing);
	wr(INT_STAT, INT_ERRORS | INT_TRANS_DONE);
	wr(CTL, CTL_MASTER | CTL_FUNC_I2C);
}

/* the end of one auto-mode transfer: TRANS_DONE, or (if that bit does not show unenabled) the FIFO and the master gone quiet */
static int
transfer_done(bool reading, unsigned want_rx)
{
	for (unsigned i = 0; i < 2000; i++) {           /* 20 ms */
		uint32_t is = rd(INT_STAT), fs = rd(FIFO_STAT);

		if (is & INT_ERRORS) {
			return (int)(is & INT_ERRORS);
		}
		if (is & INT_TRANS_DONE) {
			return 0;
		}
		if (i >= 100 && (reading ? RX_LVL(fs) >= want_rx : (fs & FIFO_TX_EMPTY) != 0) &&
		    (rd(TRANS_STATUS) & MASTER_BUSY) == 0) {
			return 0;
		}
		delay(10);
	}
	return -1;
}

/* n bytes from register reg of the chip at slave: the register's number written, then a repeated start and the read */
static int
read_regs(uint8_t slave, uint8_t reg, uint8_t *b, unsigned n)
{
	uint32_t ctl = (rd(CTL) & ~(CTL_RXCHON | CTL_TXCHON)) | CTL_MASTER | CTL_FUNC_I2C;
	int e;

	if (!wait_for(TRANS_STATUS, MASTER_BUSY, 0, 5000)) {
		return -2;
	}
	for (unsigned i = 0; i < 64 && !(rd(FIFO_STAT) & FIFO_RX_EMPTY); i++) {
		(void)rd(RX_DATA);
	}
	wr(INT_STAT, rd(INT_STAT));
	wr(ADDR, ((uint32_t)slave & 0x3ff) << 10);
	wr(FIFO_CTL, FIFO_RX_EN | FIFO_TX_EN | (1u << 4) | (1u << 16));

	wr(CTL, ctl | CTL_TXCHON);
	wr(AUTO_CONF, 1);
	wr(TX_DATA, reg);
	wr(AUTO_CONF, 1 | AUTO_RUN);
	if ((e = transfer_done(false, 0)) != 0) {
		return e;
	}

	wr(INT_STAT, rd(INT_STAT));
	wr(CTL, ctl | CTL_RXCHON);
	wr(AUTO_CONF, n | AUTO_READ | AUTO_STOP);
	wr(AUTO_CONF, n | AUTO_READ | AUTO_STOP | AUTO_RUN);
	if ((e = transfer_done(true, n)) != 0) {
		return e;
	}
	if (RX_LVL(rd(FIFO_STAT)) < n) {
		return -3;
	}
	for (unsigned i = 0; i < n; i++) {
		b[i] = (uint8_t)rd(RX_DATA);
	}
	reads++;
	return 0;
}

/* one byte written to an 8-bit register of a chip on the bus: reg and the value, with stop */
static int
write_reg(uint8_t slave, uint8_t reg, uint8_t value)
{
	uint32_t ctl = (rd(CTL) & ~(CTL_RXCHON | CTL_TXCHON)) | CTL_MASTER | CTL_FUNC_I2C;

	if (!wait_for(TRANS_STATUS, MASTER_BUSY, 0, 5000)) {
		return -2;
	}
	wr(INT_STAT, rd(INT_STAT));
	wr(ADDR, ((uint32_t)slave & 0x3ff) << 10);
	wr(FIFO_CTL, FIFO_RX_EN | FIFO_TX_EN | (1u << 4) | (1u << 16));
	wr(CTL, ctl | CTL_TXCHON);
	wr(AUTO_CONF, 2 | AUTO_STOP);
	wr(TX_DATA, reg);
	wr(TX_DATA, value);
	wr(AUTO_CONF, 2 | AUTO_STOP | AUTO_RUN);
	return transfer_done(false, 0);
}

static int
gauge_get(uint8_t reg, uint16_t *out)
{
	uint8_t b[2];
	int e;

	lck_mtx_lock(&batt_lock);
	e = read_regs(GAUGE, reg, b, 2);
	if (e != 0) {
		failures++;
		bus_reset();
		e = read_regs(GAUGE, reg, b, 2);
		if (e != 0) {
			failures++;
			bus_reset();
		}
	}
	lck_mtx_unlock(&batt_lock);
	if (e == 0) {
		*out = (uint16_t)(b[0] | (b[1] << 8));
	}
	return e;
}

static int
charger_read(uint8_t reg, uint8_t *v)
{
	int e;

	lck_mtx_lock(&batt_lock);
	e = read_regs(CHARGER, reg, v, 1);
	if (e != 0) {
		bus_reset();
		e = read_regs(CHARGER, reg, v, 1);
		if (e != 0) {
			bus_reset();
		}
	}
	lck_mtx_unlock(&batt_lock);
	return e;
}

static int
charger_write(uint8_t reg, uint8_t v)
{
	int e;

	lck_mtx_lock(&batt_lock);
	e = write_reg(CHARGER, reg, v);
	if (e != 0) {
		bus_reset();
	}
	lck_mtx_unlock(&batt_lock);
	return e;
}

static int
tcpc_read(uint8_t reg, uint8_t *b, unsigned n)
{
	int e;

	lck_mtx_lock(&batt_lock);
	e = read_regs(TCPC, reg, b, n);
	if (e != 0) {
		bus_reset();
		e = read_regs(TCPC, reg, b, n);
		if (e != 0) {
			bus_reset();
		}
	}
	lck_mtx_unlock(&batt_lock);
	return e;
}

static int
tcpc_write(uint8_t reg, uint8_t v)
{
	int e;

	lck_mtx_lock(&batt_lock);
	e = write_reg(TCPC, reg, v);
	if (e != 0) {
		bus_reset();
	}
	lck_mtx_unlock(&batt_lock);
	return e;
}

/*
 * The charge current's thermal limit (Android's fcc cooling device, from hakios.akita_dvfs.c's controllers): asked for
 * from any thread, written by this driver's own thread on its next look (the I2C is its). 0 asks for the charger's own
 * value again. kern.hakios.charge_limit_ma (0: none).
 */
static volatile int32_t cc_wanted_ua;           /* 0 none */
static int32_t cc_applied_ua;                   /* what is in the charger (0: its own) */
static int charge_limit_ma;

SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, charge_limit_ma, CTLFLAG_RD | CTLFLAG_LOCKED, &charge_limit_ma, 0,
    "the charge current's thermal limit, in mA (0: none)");

void akita_charger_limit_ua(int32_t ua);
void
akita_charger_limit_ua(int32_t ua)
{
	cc_wanted_ua = ua > 0 ? ua : 0;
}

/* CHGCC code for a current in uA: 100 mA + 50 mA a step from 2 (caiman's MAX77779 charger) */
static uint8_t
chgcc_code(int32_t ua)
{
	int32_t ma = ua / 1000;

	if (ma <= 100) {
		return 0x02;
	}
	if (ma >= 3150) {
		return 0x3f;
	}
	return (uint8_t)(2 + (ma - 100) / 50);
}

/*
 * Charging by what the cable offers. The MAX77779's port controller (TCPCI, slave 0x25, product 0x7779) says what the
 * source advertises on CC (CC_STATUS 0x1d, as a sink: 1 default USB, 2 1.5 A, 3 3.0 A) and whether VBUS is there
 * (POWER_STATUS 0x1e bit 2). The input limit follows the advertisement (CHG_CNFG_09 0xc5 CHGIN_ILIM [6:0], 100 mA +
 * 25 mA a step from 3: 0x13 500 mA, 0x3b 1.5 A, 0x77 3.0 A); the battery's charge current (CHG_CNFG_02 0xbe CHGCC,
 * 100 mA + 50 mA a step from 2) goes to 2 A only between 10 and 40 C, else back to the bootloader's 0x1d (1.45 A).
 * No USB PD: 5 V only. Boot-arg zcharge=0: left alone.
 */
static uint8_t zc_ilim_set, zc_cc_set;
static int32_t zc_vbus_last = -1;               /* 1 on, 0 off, -1 unknown */

static int
charge_policy(int32_t temp_hundredths)
{
	static int enabled = -1;
	uint8_t st[2] = {}, ilim, cc, now_ilim = 0, now_cc = 0;
	int e, adv;

	if (enabled < 0) {
		uint32_t on = 1;

		PE_parse_boot_argn("zcharge", &on, sizeof(on));
		enabled = on != 0;
	}
	e = tcpc_read(TCPC_CC_STATUS, st, 2);
	if (e != 0) {
		snprintf(charge_state, sizeof(charge_state), "port controller did not answer (%d)", e);
		return -1;
	}
	/* as a sink (ConnectResult bit 4 = Rd), the CC line that is connected says the source's current */
	adv = (st[0] & 3) > ((st[0] >> 2) & 3) ? (st[0] & 3) : ((st[0] >> 2) & 3);
	if (!(st[0] & 0x10) || !(st[1] & 0x04)) {
		adv = 0;
	}
	ilim = adv == 3 ? 0x77 : adv == 2 ? 0x3b : 0x13;
	/*
	 * 2 A between 10 and 40 C, 1 A to 43 C, 0.5 A to 45 C, then 0.1 A (heat: the cell's warm range, charged slower, not
	 * stopped -- caiman: 0.1 A from 43 C, with the phone itself drawing 0.5-1 A, was a battery emptying on the charger);
	 * below 10 C the bootloader's 1.45 A
	 */
	cc = temp_hundredths > 4500 ? 0x02 : temp_hundredths > 4300 ? 0x0a : temp_hundredths > 4000 ? 0x14 :
	    temp_hundredths >= 1000 ? 0x28 : 0x1d;
	/* the thermal limit from dvfs caps the charge current, never raises it above the policy's */
	if (cc_wanted_ua > 0) {
		uint8_t lim = chgcc_code(cc_wanted_ua);

		if (lim < cc) {
			cc = lim;
		}
	}
	(void)charger_read(CHG_CNFG_09, &now_ilim);
	(void)charger_read(CHG_CNFG_02, &now_cc);
	if (enabled && adv != 0) {
		if ((now_ilim & 0x7f) != ilim) {
			(void)charger_write(CHG_CNFG_09, (uint8_t)((now_ilim & 0x80) | ilim));
			printf("akita battery: source advertises %s: input limit %#x -> %#x\n",
			    adv == 3 ? "3.0 A" : adv == 2 ? "1.5 A" : "default USB", now_ilim & 0x7f, ilim);
		}
		if (now_cc != cc) {
			(void)charger_write(CHG_CNFG_02, cc);
			printf("akita battery: battery %d.%02d C: charge current %#x -> %#x\n", temp_hundredths / 100,
			    (temp_hundredths % 100 < 0 ? -temp_hundredths : temp_hundredths) % 100, now_cc, cc);
		}
		zc_ilim_set = ilim;
		zc_cc_set = cc;
		cc_applied_ua = cc_wanted_ua;
		charge_limit_ma = cc_wanted_ua / 1000;
	}
	snprintf(charge_state, sizeof(charge_state), "CC_STATUS %#x POWER_STATUS %#x: %s, VBUS %s; input limit %#x, "
	    "charge current %#x%s", st[0], st[1], adv == 3 ? "3.0 A source" : adv == 2 ? "1.5 A source" :
	    adv == 1 ? "default USB source" : "no source", (st[1] & 4) ? "on" : "off", ilim, cc,
	    enabled ? "" : " (zcharge=0: not applied)");
	/*
	 * A cable swapped between two looks leaves VBUS on at both, and the host saw no device until a reboot (caiman,
	 * 12-14). The port controller latches a change of its power status (TCPCI ALERT 0x10, bit 1, cleared by writing
	 * it): a change with VBUS on now is the cable back, however briefly it was out.
	 */
	{
		uint8_t alert[2] = {};
		bool changed = false;

		if (tcpc_read(TCPC_ALERT, alert, 2) == 0 && (alert[0] & 0x02)) {
			changed = true;
			(void)tcpc_write(TCPC_ALERT, 0x02);
		}
		if (changed && zc_vbus_last == 1 && (st[1] & 4)) {
			printf("akita battery: the cable was out and back between two looks: USB started again\n");
			akita_usb_reconnect();
		}
	}
	if (zc_vbus_last == 0 && (st[1] & 4)) {
		akita_usb_reconnect();          /* the cable back: the USB side starts again */
	}
	zc_vbus_last = (st[1] & 4) ? 1 : 0;
	return (st[1] & 4) ? 1 : 0;
}

/* charge=0 (a boot argument for power tests on the cable): the charger's mode (CHG_CNFG_00 bits 3:0) to 0 -- the phone
 * then runs from its battery with the cable in, and the gauge's current is the phone's draw, as off the cable. */
static void
charge_off_for_tests(void)
{
	uint32_t charge = 1;
	uint8_t mode = 0, now = 0;

	if (!PE_parse_boot_argn("charge", &charge, sizeof(charge)) || charge != 0) {
		return;
	}
	if (charger_read(CHG_CNFG_00, &mode) != 0) {
		printf("akita battery: charge=0: CHG_CNFG_00 not read\n");
		return;
	}
	bool ok = charger_write(CHG_CNFG_00, (uint8_t)(mode & 0xf0)) == 0;
	(void)charger_read(CHG_CNFG_00, &now);
	printf("akita battery: charge=0: the charger and its buck off for this boot (CHG_CNFG_00 %#x -> %#x, %s): the phone "
	    "runs from the battery with the cable in\n", mode, now, ok ? "written" : "NOT written");
}

static bool
battery_read(struct hakios_battery_state *s)
{
	uint16_t soc = 0, temp = 0, vcell = 0, cur = 0, avg = 0, full = 0, design = 0, mix = 0, av = 0;
	uint8_t int_ok = 0, details = 0, cc = 0, power = 0;
	int e;

	if ((e = gauge_get(0x06, &soc)) != 0 || (e = gauge_get(0x1a, &vcell)) != 0 ||
	    (e = gauge_get(0x1c, &cur)) != 0 || (e = gauge_get(0x1d, &avg)) != 0 ||
	    (e = gauge_get(0x1b, &temp)) != 0 || (e = gauge_get(0x0d, &mix)) != 0 ||
	    (e = gauge_get(0x0e, &av)) != 0 || (e = gauge_get(0x10, &full)) != 0 ||
	    (e = gauge_get(0x18, &design)) != 0) {
		snprintf(last, sizeof(last), "read failed (%d: -1 timeout, -2 busy, -3 short, else INT bits) INT %#x TRANS %#x "
		    "FIFO %#x; %llu reads %llu failures", e, rd(INT_STAT), rd(TRANS_STATUS), rd(FIFO_STAT), reads, failures);
		return false;
	}
	(void)charger_read(CHG_INT_OK, &int_ok);
	(void)charger_read(CHG_DETAILS_01, &details);
	(void)tcpc_read(TCPC_CC_STATUS, &cc, 1);
	(void)tcpc_read(TCPC_POWER_STATUS, &power, 1);

	bzero(s, sizeof(*s));
	s->size = sizeof(*s);
	{
		/*
		 * AvSOC (0x0e), not RepSOC (0x06): side by side with the bootloader's fg-soc (12.94 %), RepSOC read 0.92 %,
		 * MixSOC 13.51 %, AvSOC 11.56 %. AvSOC is the filtered one (no jumps with load), and errs low.
		 *
		 * What iOS is shown follows AvSOC, but steadily: on the battery it never goes up, on the charger never down,
		 * and it moves at most what the measured current can account for in 10 s (at least 0.02 %), so a gauge step
		 * or a load's sag is spread out instead of shown as several 1 % ticks in a row. Boot-arg zsmooth=0: AvSOC as
		 * it is.
		 */
		static int32_t shown = -1;
		static int smooth = -1;
		int32_t current_ua = (int32_t)(int16_t)cur * 1562 / RSENSE_MOHM;
		int32_t target = (int32_t)av * 100 / 256;
		int32_t step, vb = zc_vbus_last;

		if (smooth < 0 && !PE_parse_boot_argn("zsmooth", &smooth, sizeof(smooth))) {
			smooth = 1;
		}
		if (!smooth || shown < 0 || full == 0) {
			shown = target;
		} else {
			int32_t full_uah = (int32_t)full * 5000 / RSENSE_MOHM;
			int64_t ua = current_ua < 0 ? -(int64_t)current_ua : current_ua;

			/* hundredths of a percent the current moves in 10 s: uA * 10 s / 3600 / full uAh * 10000, twice over */
			step = (int32_t)(ua * 2 * 10 * 10000 / 3600 / (full_uah > 0 ? full_uah : 4500000));
			if (step < 2) {
				step = 2;
			}
			if (target < shown && vb != 1) {
				shown -= (shown - target) < step ? (shown - target) : step;
			} else if (target > shown && (vb == 1 || current_ua > 20000)) {
				shown += (target - shown) < step ? (target - shown) : step;
			}
		}
		s->percent_hundredths = shown;
		s->voltage_uv = (int32_t)((uint32_t)vcell * 78125u / 1000u);
		s->current_ua = current_ua;
		s->temperature_hundredths = (int32_t)(int16_t)temp * 100 / 256;
		s->present = 1;                                 /* (caiman: the gauge is read only when the battery is there) */
		s->external = (int_ok & 0x40) != 0 || current_ua > 20000;
		if (!s->external) {
			s->status = 2;                          /* POWER_SUPPLY_STATUS_DISCHARGING */
		} else {
			switch (details & 0x0f) {
			case 0: case 1: case 2: case 3:
				s->status = 1;                  /* charging */
				break;
			case 4:
				s->status = 4;                  /* full */
				break;
			default:
				s->status = 3;                  /* on a charger, not charging */
				break;
			}
		}
		s->full_uah = (int32_t)full * 5000 / RSENSE_MOHM;
		s->design_uah = (int32_t)design * 5000 / RSENSE_MOHM;
		s->charge_uah = (int32_t)((int64_t)s->full_uah * av / 25600);
		s->minutes_to_empty = s->minutes_to_full = -1;
		(void)avg;
		(void)mix;
		/*
		 * What is on the cable (the TCPC, TCPCI's standard registers): CC_STATUS says, when the phone is the sink
		 * (bit 4), what the other end advertises on the CC line that is connected -- 1 USB's default current, 2
		 * 1.5 A, 3 3.0 A. Advertising 1.5 or 3 A makes it a USB-C source; else a computer that configured the
		 * phone's USB is a computer's port (Android's "SDP"); else not known. 5 V either way: nothing here asks
		 * for Power Delivery.
		 */
		s->usb_type = 0;                                /* Darwin's "USB, unknown" */
		if (s->external && (cc & 0x10)) {
			unsigned level = (cc & 0x03) ? (cc & 0x03) : ((cc >> 2) & 0x03);

			s->usb_voltage_uv = 5000000;
			s->usb_current_ua = level == 3 ? 3000000 : level == 2 ? 1500000 : 500000;
			if (level >= 2) {
				s->usb_type = 5;                /* USB-C: kIOPSFamilyCodeUSBCTypeC */
			} else if (akita_usb_host_configured()) {
				s->usb_type = 1;                /* SDP, a computer's port: kIOPSFamilyCodeUSBHost */
			}
		}
	}
	snprintf(last, sizeof(last), "%d.%02d%% %d mV %d mA %d.%02d C charge %d/%d mAh design %d mAh (raw rep %#x mix %#x "
	    "av %#x v %#x i %#x avg %#x t %#x) %llu reads %llu failures %llu resets",
	    s->percent_hundredths / 100, s->percent_hundredths % 100, s->voltage_uv / 1000, s->current_ua / 1000,
	    s->temperature_hundredths / 100, (s->temperature_hundredths < 0 ? -s->temperature_hundredths :
	    s->temperature_hundredths) % 100, s->charge_uah / 1000, s->full_uah / 1000, s->design_uah / 1000,
	    soc, mix, av, vcell, cur, avg, temp, reads, failures, resets);
	return true;
}

static void
battery_thread(__unused void *parameter, __unused wait_result_t result)
{
	bool was_external = false;

	delay_for_interval(30000, NSEC_PER_MSEC);
	i2c = ml_io_map(HSI2C_PHYS, 0x1000);
	if (i2c == 0) {
		snprintf(last, sizeof(last), "hsi2c_6 could not be mapped");
		return;
	}
	saved_conf = rd(CONF) & ~CONF_AUTO;
	for (unsigned i = 0; i < 7; i++) {
		saved_timing[i] = rd(TIMING_HS1 + 4 * i);
	}
	saved_trailing = rd(USI_OPTION);
	snprintf(first, sizeof(first), "CTL %#x FIFO_CTL %#x CONF %#x TRANS %#x INT %#x FS1-3 %#x %#x %#x SLA %#x "
	    "USI_CON %#x OPT %#x", rd(CTL), rd(FIFO_CTL), rd(CONF), rd(TRANS_STATUS), rd(INT_STAT), saved_timing[3],
	    saved_timing[4], saved_timing[5], saved_timing[6], rd(USI_CON), rd(USI_OPTION));
	printf("akita battery: hsi2c_6 as the bootloader left it: %s\n", first);
	if (rd(USI_CON) & 1) {
		wr(USI_CON, rd(USI_CON) & ~1u);         /* out of the USI's reset */
	}
	bus_reset();
	{
		size_t at = 0;

		for (unsigned r = 0; r < 0x100 && at + 8 < sizeof(dump); r++) {
			uint16_t v = 0;

			if ((r & 15) == 0) {
				at += (size_t)snprintf(dump + at, sizeof(dump) - at, "%s%02x:", r ? "\n" : "", r);
			}
			if (gauge_get((uint8_t)r, &v) == 0) {
				at += (size_t)snprintf(dump + at, sizeof(dump) - at, " %04x", v);
			} else {
				at += (size_t)snprintf(dump + at, sizeof(dump) - at, " ----");
			}
		}
	}

	for (unsigned tick = 0;; tick++) {
		struct hakios_battery_state s;
		int vbus;

		if (battery_read(&s)) {
			if (reads == 1) {
				charge_off_for_tests();
			}
			vbus = charge_policy(s.temperature_hundredths);
			if (vbus >= 0) {
				s.external = vbus;
				if (!vbus) {
					s.status = 2;
				}
			}
			hakios_battery_report(&s);
			if (s.external && !was_external) {
				printf("akita battery: the cable is in\n");
			} else if (!s.external && was_external) {
				printf("akita battery: the cable went\n");
			}
			was_external = s.external;
			if (tick % 6 == 0) {
				printf("akita battery: %s\n", last);
			}
		} else if (tick % 6 == 0) {
			printf("akita battery: %s\n", last);
		}
		delay_for_interval(10000, NSEC_PER_MSEC);
	}
}

static void
akita_battery_start(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	thread_t thread;

	if (kernel_thread_start(battery_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		printf("akita battery: no thread\n");
	}
}

/* ---- sysctls for a look from a shell ---- */

static int
zbatt_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char out[512];
	int n = snprintf(out, sizeof(out), "%s\n%s\n%s", last, charge_state, first);

	return SYSCTL_OUT(req, out, (size_t)n + 1);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, zbatt, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    zbatt_sysctl, "A", "the MAX77779 fuel gauge on hsi2c_6: the last reading, the cable and the controller as left");

static int
zbatt_dump_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	return SYSCTL_OUT(req, dump, strlen(dump) + 1);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, zbatt_dump, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    zbatt_dump_sysctl, "A", "the fuel gauge's registers 0x00..0xff, read once at the start");

static int
zcharge_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	return SYSCTL_OUT(req, charge_state, strlen(charge_state) + 1);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, zcharge, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    zcharge_sysctl, "A", "what the cable offers and the charger's limits");

static int
zchg_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char out[512];
	int n = 0;

	for (unsigned r = 0xb0; r <= 0xcd; r++) {
		uint8_t v = 0;
		int e = charger_read((uint8_t)r, &v);

		if (e != 0) {
			n += snprintf(out + n, sizeof(out) - (size_t)n, "%02x:E%d ", r, e);
		} else {
			n += snprintf(out + n, sizeof(out) - (size_t)n, "%02x:%02x ", r, v);
		}
	}
	return SYSCTL_OUT(req, out, (size_t)n + 1);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, zchg, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    zchg_sysctl, "A", "the MAX77779 charger's registers 0xb0..0xcd (reg:value)");

static int
zi_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	if (req->newptr != USER_ADDR_NULL) {
		char in[32] = {};
		const char *p = in;
		unsigned long v[3] = { 0, 0, 1 };
		size_t len = req->newlen < sizeof(in) - 1 ? req->newlen : sizeof(in) - 1;
		uint8_t b[32];
		int e, n = 0;

		if ((e = SYSCTL_IN(req, in, len)) != 0) {
			return e;
		}
		if (proc_suser(current_proc()) != 0) {
			return EPERM;
		}
		for (int i = 0; i < 3 && *p; i++) {
			char *end;
			while (*p == ' ') {
				p++;
			}
			v[i] = strtoul(p, &end, 16);
			p = end;
		}
		if (v[0] > 0x7f || v[1] > 0xff || v[2] == 0 || v[2] > 32 || i2c == 0) {
			return EINVAL;
		}
		lck_mtx_lock(&batt_lock);
		e = read_regs((uint8_t)v[0], (uint8_t)v[1], b, (unsigned)v[2]);
		if (e != 0) {
			bus_reset();
		}
		lck_mtx_unlock(&batt_lock);
		n = snprintf(i2c_last, sizeof(i2c_last), "%02lx@%02lx:", v[0], v[1]);
		if (e != 0) {
			snprintf(i2c_last + n, sizeof(i2c_last) - (size_t)n, " error %d", e);
		} else {
			for (unsigned long i = 0; i < v[2] && n < (int)sizeof(i2c_last) - 4; i++) {
				n += snprintf(i2c_last + n, sizeof(i2c_last) - (size_t)n, " %02x", b[i]);
			}
		}
		return 0;
	}
	return SYSCTL_OUT(req, i2c_last, strlen(i2c_last) + 1);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, zi2c, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    zi_sysctl, "A", "root: \"SLAVE REG N\" reads N bytes of a chip on hsi2c_6");

static int
zc_write_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = 0, error = sysctl_handle_int(oidp, &value, 0, req);
	uint8_t reg, v, back = 0;
	int e;

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (proc_suser(current_proc()) != 0) {
		return EPERM;
	}
	reg = (uint8_t)(value >> 8);
	v = (uint8_t)value;
	if (reg < 0xb0 || reg > 0xcd) {
		return EINVAL;
	}
	e = charger_write(reg, v);
	(void)charger_read(reg, &back);
	printf("akita battery: charger 0x%02x <- 0x%02x: %d, reads 0x%02x\n", reg, v, e, back);
	return e == 0 ? 0 : EIO;
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, zchg_write, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    zc_write_sysctl, "I", "root: write the charger's register, (reg << 8) | value");

__startup_func
static void
akita_battery_init(void)
{
	uint32_t enabled = 0;
	uint64_t deadline;
	static thread_call_t start;

	if (!PE_parse_boot_argn("fuelgauge", &enabled, sizeof(enabled)) || !enabled) {
		if (!PE_parse_boot_argn("zbatt", &enabled, sizeof(enabled)) || !enabled) {
			return;
		}
	}
	/* a thread of its own once the kernel is up (IOKit for the power source): started from a thread call, 5 s from now */
	start = thread_call_allocate(akita_battery_start, NULL);
	clock_interval_to_deadline(5, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(start, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, akita_battery_init);
