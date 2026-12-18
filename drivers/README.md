# The zuma drivers, carried to the Pixel 9a

Every file here is the Pixel 8 port's (3kierz/hackios-devices-shiba, 2026-11-23), unchanged except the touch driver and
the battery driver: `hakios.akita_touch.c` also carries the Pixel 9a's Synaptics TCM (boot-arg `touchscreen=2`,
2026-12-16), and `hakios.akita_battery.c` is the Pixel 9 Pro's (caiman) MAX77779 driver, ported from
appmeloncreator/iTensor (branch `kernel`, `drivers/board/zuma_usb_net.c`; 2026-12-18). These are the
zuma family's drivers (`hakios.akita_*`, the name the base kernel knows them by). Their comments record where their
numbers came from on the Pixel 8 and 8a, and say so; the rest have not been rewritten for the Pixel 9a, so that each
change for it is a change of its own, made when that part is tried on the phone.

What the Pixel 9a (Tensor G4, zumapro) shares with them, from its own device tree (2026-12-15):

| Driver | Pixel 9a | In `configs/tegu.config` |
|---|---|---|
| keys | power gpa4-0, volume down gpa4-1, volume up gpa6-2: the same pins and banks | built (`buttons=1`) |
| usb, usbmux, ptp | DWC3 0x11210000, eUSB2 PHY 0x11110000 as zuma; TI TUSB2E11 repeater | built (`usbmux=1`) |
| acpm, thermal, dvfs, mct, rtc, power | ACPM at 0x15110000/0x15700000, S2MPG14/15 PMICs as zuma; other CPU clusters (A520/A720/X4) | built, off |
| gpu (Mali) | Mali-G715 at 0x1F000000, the same CSF firmware r54p2 | built (`mali=N`) |
| display | DECON0 0x19470000 as zuma; panel google-tg4a (no commands for it) | built (`display_probe=1` only) |
| wifi, bluetooth | Broadcom **BCM4383** a3 (the 8a's chip) on pcie@13120000, BT on serial@155D0000 | built (`pcie=5`, `wifi=N`, `bt=N`) |
| aoc, trusty | the same GSA and AoC blocks; board id 0x60b02 (the driver has the Pixel 8's 0x40302) | built, off |
| modem | Exynos 5300 on PCIe 0 | built, off |
| touch | **Synaptics TCM** (`synaptics,tcm-spi`), not Goodix | built (`touchscreen=2`): the Pixel 9a's S3908, TouchComm v1; taps and swipes read (2026-12-16) |
| battery | **MAX77779** on hsi2c6 0x108d0000, not MAX77759 | built (`fuelgauge=1`): the Pixel 9 Pro's (caiman) driver, ported; not yet run on a Pixel 9a |
| amp | **TI TAS2572** x2 on hsi2c19 0x111f0000, not CS35L41 on SPI | left out |
| haptic | the same CS40L26A, on hsi2c9 0x10c90000 (driver: 0x10c80000) | left out until moved |
| torch | the same LM3644, on hsi2c4 0x108b0000 (driver: hsi2c14) | left out until moved |
| camera, gnss | other sensors; Kepler in the modem | left out |

A driver that programs a USI's clocks writes zuma's CMU offsets (Google's zuma cmucal); zumapro's are to be checked
before haptic or torch are moved to their Pixel 9a buses.
