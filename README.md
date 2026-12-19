# Device: Google Pixel 9a (tegu)

A HakiOS device repository for the **Google Pixel 9a** (`tegu`, board "ZUMA PRO TEGU MP on ZUMA PRO"), running the
**iOS 27.2 (24B119) user space of the iPhone 11** (iPhone12,1, `n104ap`, arm64e) on XNU. Ported from the Pixel 8 port
([3kierz/hackios-devices-shiba](https://github.com/3kierz/hackios-devices-shiba)), itself from the Pixel 8a port by
Martin Valba ([Martinvlba/hakios-devices-akita](https://github.com/Martinvlba/hakios-devices-akita)).

> **Status: iOS 27.2 boots on the Pixel 9a from its own flash** (xnu-12377, launchd, SpringBoard, USB through usbmux;
> 2026-12-16). See [STATUS.md](STATUS.md) for the running log and [device.conf](device.conf) for each part. Every
> number here was read from a Pixel 9a's own Android (device tree, partitions, firmware list; 2026-12-15, bootloader
> `tegu-17.0-16433847`, Android 17 `CP4A.261205.008.B2`), or from Google's GPL zumapro trees as the
> [omarchy-mobile](https://github.com/derekross/linux-omarchy-mobile) Pixel 9a port carries them.

| What | Value |
|---|---|
| Board (the tree's `model`) | ZUMA PRO TEGU MP on ZUMA PRO |
| SoC | Google Tensor G4 (zumapro): 4 x Cortex-A520, 3 x Cortex-A720, 1 x Cortex-X4; Mali-G715 |
| Compatible (Android's tree) | `google,ZUMA PRO TEGU`, `google,ZUMA PRO` |
| RAM | 8 GiB: 4 x 2 GiB at 0x80000000, 0x880000000, 0x900000000, 0x980000000 (as the Pixel 8) |
| Storage | UFS, Samsung KLUDG4UHGC-B0E1, LUN 0 31,147,008 blocks of 4 KB, userdata sda34 the last |
| Panel | google-tg4a, 1080 x 2424, 60/120 Hz, DSI command mode |
| iOS | 27.2 (24B119) for iPhone12,1 (n104ap, A13, arm64e): `fetch-ipsw.sh` |
| Base kernel | [Martinvlba/hakios-xnu-kernel](https://github.com/Martinvlba/hakios-xnu-kernel), branch `akita-port` (iOS 27) |

## Component status

Checked on a Pixel 9a (2026-12-15/16):

| Component / state | Notes |
|---|---|
| Boot from the phone's flash / works | xnu-12377, launchd, SpringBoard |
| iOS 27.2 user space / works | iPhone 11 (n104ap), 24B119 |
| Storage (UFS) / works | U-Boot reads LUN 0 and its GPT; writes only inside `darwin` |
| USB / works | `usbmux=1`: usbmux and the console on port 1 |
| Display / works | U-Boot draws the splash; backboardd draws 1080 x 2340 surfaces |
| Touch / works | `touchscreen=2`: taps and swipes read |
| CPU cores 0-3 / works | `cpus=4` |
| CPU cores 4-7 (A720, X4) / does not work | do not come up after PSCI CPU_ON (see [STATUS.md](STATUS.md)) |

Ported or built, not yet run on a Pixel 9a:

| Component / state | Notes |
|---|---|
| Battery (MAX77779) / not yet run | ported from the Pixel 9 Pro (caiman); `fuelgauge=1` |
| Touch power through ACPM / not yet run | the fallback to turn LDO4M and LDO25M on; U-Boot powers them for now |
| Buttons / not yet run | built in (`CONFIG_HAKIOS_AKITA_KEYS`) |
| GPU (Mali-G715) / not yet run | built; `mali=1` |
| Wi-Fi (BCM4383) / not yet run | built; `pcie=5`, then `wifi=N` |
| Bluetooth / not yet run | built; `bt=1` |
| Thermal / not yet run | built; `thermal=1` |

Not supported: sound (TAS2572), haptics, flashlight, cameras, GNSS, NFC, sensors, fingerprint, cellular, brightness and 60/120 Hz panel commands, USB Power Delivery. See [device.conf](device.conf).

## Pixel 9a vs Pixel 8: what was changed

The SoC is a new generation (Tensor G4 against G3), but Google kept zuma's address map: the GIC (0x10400000 /
0x10440000), the cluster watchdogs (0x10060000, 0x10070000), UFS (0x13200000 and its PHY), the Wi-Fi PCIe controller
(0x13120000), DECON0 (0x19470000), ACPM (0x15110000, SRAM 0x15700000), the PMU (0x15460000), the Mali (0x1F000000), the
chip id, the always-on pins (gpa4, gpa6 at the same offsets) and the timer (24.576 MHz) are all where zuma has them
([soc/zumapro.addrs](soc/zumapro.addrs)). The board is another:

| Part | Pixel 8 (shiba) | Pixel 9a (tegu) | In this port |
|---|---|---|---|
| CPU | 9 cores (zuma) | **8 cores**, cpu@0..cpu@700 | `CONFIG_CPUS=8`; [xnuloader/zumapro.patch](xnuloader/zumapro.patch): the loader's `platform tegu`; mk-first-boot.sh caps `cpus=` at 8 |
| Reserved memory | zuma's | pkvm_guest_firmware **0xb5000000** (0xb0000), tpu_fw **0x92e00000** (0x1200000), seclog 0x80000 | `zumapro-tegu.dts`, every fixed region checked against the phone's |
| Panel | google-bigsurf / shoreline, 1080 x 2400 | **google-tg4a**, 1080 x 2424 | U-Boot's framebuffer 1080 x 2424 at 0xfac00000; no panel commands in the kernel for tg4a yet |
| Touch | Goodix Berlin-D | **Synaptics TCM** on the same HSI0 USI2 SPI; reset **gpp1-1**, interrupt gpn0-0; the same LDO4M 3.3 V / LDO25M 1.8 V | U-Boot's `zuma touch` powers it with the Pixel 9a's reset pin; `hakios.akita_touch.c` with `touchscreen=2` (TouchComm v1; taps and swipes read, 2026-12-16) |
| Buttons | gpa4-0, gpa4-1, gpa6-2 | the same | unchanged (`buttons=1`) |
| Speaker amps | 2 x CS35L41 on SPI | **2 x TI TAS2572** on hsi2c19 (0x48, 0x49) | left out |
| Haptics | CS40L26A, 11 V, on hsi2c@10C80000 | the same chip, **10 V, f0 162 Hz**, on **hsi2c9 (0x10c90000)** | left out until the driver's bus is moved |
| Flashlight | LM3644 on hsi2c14 | the same chip, on **hsi2c4 (0x108b0000)**, enable gpp24-1 | left out until moved |
| Battery | MAX77759 | **MAX77779** (fuel gauge, charger, TCPC) on hsi2c6 | ported from the Pixel 9 Pro (caiman) port: `hakios.akita_battery.c`, `fuelgauge=1`; not yet run |
| Wi-Fi / BT | BCM4398 | **BCM4383 a3** -- the Pixel 8a's chip, the driver's own | built; `pcie=5`, then `wifi=N` without `wifi_4398` |
| Modem | Exynos 5300 | Exynos 5300 (g5300t) | unchanged, off |
| GNSS | BCM4775 | Kepler inside the modem (as the 8a) | left out |
| Storage | KLUDG4UHGC-B0E1, 31,196,160 blocks | the same part, **31,147,008** blocks; userdata sda34 from LBA 2449894 | `tools/tegu_install.py`; `tests/install-tools-test.py` passes on this phone's own GPT |

### Other Tensor G4 ports used here

The Pixel 9a shares the Tensor G4 (`zumapro`) with the Pixel 9, 9 Pro and 9 Pro XL, so their ports are the reference for
the parts that differ from the Pixel 8:

- **Pixel 9 Pro (`caiman`)**: [appmeloncreator/iTensor](https://github.com/appmeloncreator/iTensor), branch `kernel`
  (iOS 27, boots from flash). Its `drivers/board/zuma_usb_net.c` carries the MAX77779 battery driver (hsi2c6
  0x108d0000) and its `drivers/board/zuma_touch.c` powers the Synaptics touch supplies through ACPM; both are ported
  here (2026-12-18).
- **Pixel 9 Pro XL (`komodo`)**: [plusminusios/hakios-komodo](https://github.com/plusminusios/hakios-komodo) (iOS 16.5
  to SpringBoard over a USB root, live display and Synaptics S3908TG touch). Its hardware map and status notes were
  used to check the shared zumapro blocks.
- **Pixel 9a (`tegu`)**: [LeR33/ios-tegu](https://github.com/LeR33/ios-tegu) (iOS 16 userland, earlier port).

### Why the drivers are still called `akita_*`

The base kernel knows the zuma drivers by name (`HAKIOS_AKITA_*`, `hakios.akita_*.c`). The Pixel 9a uses the same
names; everything that belongs to the device is named `tegu`. See [drivers/README.md](drivers/README.md) for which
driver fits the Pixel 9a as it is.

## Before the first boot

1. **The bootloader unlocked** (done on this phone). Android's `ro.boot.flash.locked` may still read 1 under KernelSU's
   prop hiding; `fastboot getvar unlocked` is what counts.
2. **This phone's own facts** (Android with root):
   ```sh
   devices/tegu/pull-boot-info.sh      # boot-info/: fdt.dtb, the boot headers, props, iomem (kept out of git)
   cp devices/tegu/boot-info/fdt.dtb devices/tegu/prebuilt/device-tree.dtb
   devices/tegu/soc/zumapro-addrs.py devices/tegu/boot-info/fdt.dtb     # compare with soc/zumapro.addrs
   ```
3. **Firmware** (never committed): `devices/tegu/pull-firmware.sh` copies the GPU, haptic, amplifier, AoC, Wi-Fi/BT
   (BCM4383 a3) and touch files into the kernel tree's `fw-*`.

## First boot

The kernel tree: `Martinvlba/hakios-xnu-kernel` at `akita-port`, with this repository as `devices/tegu`, and `uefi/`
with oosexgang/hakios-uefi pull request 2 (as for the Pixel 8; its README has the toolchain notes: clang, lld, lz4, an
AArch64 GCC for U-Boot, theos for `make kernel`).

```sh
git clone -b akita-port https://github.com/Martinvlba/hakios-xnu-kernel && cd hakios-xnu-kernel
git clone https://github.com/PowerPointKotik/hackios-devices-tegu devices/tegu
make kernel                                             # or: make DEVICE=tegu tegu_defconfig first
FIRST_ARGS="cpus=1" devices/tegu/mk-first-boot.sh      # build/tegu/hakios-tegu.img (applies xnuloader/zumapro.patch)
adb reboot bootloader
fastboot boot build/tegu/hakios-tegu.img                # Windows' platform-tools: WSL2 does not see the phone
```

`fastboot boot` runs the image from RAM only. Nothing is flashed, and a restart returns the phone to Android.

| Seen | Not seen: look at |
|---|---|
| U-Boot's banner on the screen | nothing: the framebuffer (0xfac00000, 1080 x 2424, `zumapro-tegu.dts`), the boot image (`u-boot/boot-image`) |
| `display: DECON0 trigger unmasked` | `TRIG_CON is not 0x3070`: note the value it prints; zumapro's bootloader may leave another (`hakios-tegu.env`) |
| `[oosexgang] watchdog 0x10060000: ... stopped`, `kept as a net` | a restart about two minutes in |
| `panel: google-tg4a.2e008006` | the bootloader's command line (`zuma panel`) |
| `touch: powered, out of reset` | `ACPM failed`: zumapro's ACPM channel for the PMIC |
| `== XNULOADER v3 ==`, `platform tegu` (`platform akita` without the patch) | `platform qemu-virt`: U-Boot's tree did not reach the loader |
| `jumping to ...`, the kernel's lines, `Hello from user space on Darwin!` | the log in the bootloader's buffer: `devices/tegu/pull-log.sh` in Android |

Then the parts one at a time: `buttons=1`, `display_probe=1`, `pcie=5` (it should say `chip 0x4383`), `usbmux=1`,
`mali=1`, `thermal=1`, `touchscreen=2`; and in U-Boot, `UBOOT_ENV="hakios_ufs=1"` for the storage (zuma's PHY
calibration on zumapro). `cpus=4` for now: cores 4-7 (the A720s and the X4) do not come up yet (STATUS.md).

## iOS 27.2 from the iPhone 11

```sh
devices/tegu/fetch-ipsw.sh               # Apple's iPhone12,1_27.2_24B119_Restore.ipsw, SHA-256 checked; patches sysimage/unpack.sh
sysimage/unpack.sh ~/ipsw/iPhone12,1_27.2_24B119_Restore.ipsw
xnuloader/mkidentity.sh ~/ipsw/iPhone12,1_27.2_24B119_Restore.ipsw      # n104ap: launchd's hardware target
```

Then [INSTALL-PLAN.md](INSTALL-PLAN.md): the `darwin` partition, the volumes written, and iOS from the phone's flash.

## Configuration

```
configs/tegu_defconfig        #include common_defconfig / zumapro.config / tegu.config
configs/tegu.config           CONFIG_DEVICE="tegu", CONFIG_CPUS=8, the zuma drivers that fit, nothing on by default
soc/                          the zumapro layer: soc.conf, configs/zumapro.config, zumapro.addrs
u-boot/                       HakiOS's U-Boot for the 9a: zumapro-tegu.dts, hakios-tegu.env, the zuma board code
xnuloader/zumapro.patch       the loader's platform tegu (eight cores), applied by mk-first-boot.sh
sysimage/ios27.2-n104ap.patch sysimage/unpack.sh knows iOS 27.2 24B119 for the iPhone 11, applied by fetch-ipsw.sh
```

`tools/hakios-device.py check tegu` passes (2026-12-15).
