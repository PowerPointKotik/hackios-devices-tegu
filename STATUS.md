# Pixel 9a (tegu): status

HakiOS (the iOS 27.2 user space of the iPhone 11, 24B119, n104ap, arm64e, on XNU) on the Google Pixel 9a (Tensor G4
"zumapro", Mali-G715). Last update: 2026-12-19.

**iOS 27.2 runs on the Pixel 9a from its own flash** (2026-12-15/16: xnu-12377, launchd, SpringBoard, USB through
usbmux; the entries below). The first boot was XNU on one core from RAM, running `hello` as process 1 (2026-12-15:
`fastboot boot` of `mk-first-boot.sh`'s image with `cpus=1`). This repository is the Pixel 8 port (which boots iOS from
its own flash, with display, touch, GPU, sound, Wi-Fi, Bluetooth and USB working) moved to the Pixel 9a with every board
fact read from a Pixel 9a's own Android.

## Component status (2026-12-19)

Checked on the Pixel 9a:

| Component / state | Notes |
|---|---|
| Boot from the phone's flash / works | xnu-12377, launchd, SpringBoard (2026-12-15/16) |
| iOS 27.2 user space / works | iPhone 11 (n104ap), 24B119 |
| Storage (UFS) / works | U-Boot reads LUN 0 and its GPT; writes only inside `darwin` (2026-12-15) |
| USB / works | `usbmux=1`: usbmux and the console on port 1; 300 s without a bus reset (2026-12-15) |
| Display / works | U-Boot draws the splash; backboardd draws 1080 x 2340 surfaces (2026-12-15) |
| Touch / works | `touchscreen=2`: taps and swipes read (2026-12-16) |
| CPU cores 0-3 / works | `cpus=4` |
| CPU cores 4-7 (A720, X4) / does not work | do not come up after PSCI CPU_ON |

Ported or built, not yet run on a Pixel 9a:

| Component / state | Notes |
|---|---|
| Battery (MAX77779) / not yet run | ported from the Pixel 9 Pro (caiman) on 2026-12-18; `fuelgauge=1` |
| Touch power through ACPM / not yet run | the fallback to turn LDO4M and LDO25M on (2026-12-18); U-Boot powers them for now |
| Buttons / not yet run | built in (`CONFIG_HAKIOS_AKITA_KEYS`, not `buttons=1`) |
| GPU (Mali-G715) / not yet run | built; `mali=1` |
| Wi-Fi (BCM4383) / not yet run | built; `pcie=5`, then `wifi=N` |
| Bluetooth / not yet run | built; `bt=1` |
| Thermal / not yet run | built; `thermal=1` |

Not supported: sound (TAS2572), haptics, flashlight, cameras, GNSS, NFC, sensors, fingerprint, cellular, brightness and 60/120 Hz panel commands, USB Power Delivery (see "Not ported yet" below).

## First boot (2026-12-15)

- U-Boot draws on the splash (DECON0 unmasked as on zuma); the watchdogs, the touch power and the panel name read as
  expected (cl0 found with WTDAT 65455, cl1 with 32768; both stopped, cl0 re-armed as the net).
- The loader runs at EL2, picks `platform tegu` (`google,zumapro`), loads the kernel at 0x883004000.
- **One difference from the Pixel 8**: the 9a's firmware leaves CNTHCTL_EL2 at 0x379b7, with FEAT_ECV's EL1TVCT set,
  so XNU's first `mrs CNTVCT_EL0` trapped to EL2 (ESR 0x6234f941). `xnuloader/zumapro.patch` clears the ECV trap
  bits (12..17) wherever the loader sets EL1's timer access; with that, XNU 22.5 boots, prints its message buffer and
  runs `hello`.
- **The flash, read only, from U-Boot** (`hakios_ufs=1`, now the default): zuma's UFS bring-up and calibration work
  unchanged on zumapro. Link up on 2/2 lanes, HS-G4 rate B, LUN 0 block 0 read in 2.4 ms with the same CRC as in
  PWM-G1, four LUNs seen (LUN 0: 31147008 x 4 KB, the GPT Android reports), and `part list scsi 0` reads LUN 0's GPT.

## Read from the Pixel 9a (2026-12-15, bootloader tegu-17.0-16433847, Android 17 CP4A.261205.008.B2, SKU G3Y12, MP1.0)

- The device tree (`/sys/firmware/fdt`): eight cores cpu@0..cpu@700 with PSCI over SMC; the GIC at 0x10400000 /
  0x10440000 (0x200000); the arch timer at 24,576,000 Hz; four 2 GiB banks of RAM where the Pixel 8 has them; every fixed-address
  reserved region in DRAM (34), all in `u-boot/.../zumapro-tegu.dts` and checked against the tree one by one.
- The SoC's blocks at zuma's addresses (`soc/zumapro.addrs`): chip id, GSA, pin controllers, CMU, PMU, Mali, TPU,
  DECON0, DSIM0, the PCIe SysMMU, UFS (with zuma's PHY isolation offset 0x3ec0 and IO coherency 0x710).
- The boot image: header v4, LZ4 kernel, no ramdisk; vendor_boot v4 with no tree; boot_b 0x4000000 bytes -- as the
  Pixel 8, so `u-boot/boot-image` is unchanged in substance.
- The storage: Samsung KLUDG4UHGC-B0E1; LUN 0's GPT header (LBA 1) read: 34 entries at LBA 2, usable 6..31147002, the
  backup header at 31147007; userdata sda34 from LBA 2449894 to the end. `tests/install-tools-test.py` on those blocks:
  all passed (32 GiB: userdata 2449894..22757887, darwin 22757888..31147002). Nothing was written.
- The panel (`exynos_drm.panel_name=google-tg4a.2e008006`; DRM modes 1080x2424 at 60 and 120 Hz), the touch controller
  (synaptics,tcm-spi: reset gpp1-1, interrupt gpn0-0, AVDD LDO4M 3.3 V, VDD LDO25M 1.8 V), and /vendor/firmware
  (BCM4383 a3 Wi-Fi, CS40L26 haptics, TAS2572 tunings, aoc.bin, mali_csffw-r54p2, synaptics.img).

## Expected to work as on the Pixel 8 (same blocks, same addresses)

| | |
|---|---|
| Boot path | **runs** with one core; eight cores (`cpus=8`) not tried yet |
| Watchdogs | the same two cluster watchdogs, stopped and the net armed by U-Boot |
| Buttons | the same three always-on pins |
| Framebuffer | the splash at 0xfac00000, 1080 x 2424, if zumapro's bootloader leaves DECON0 as zuma's does |

## Built, to be tried one at a time

USB (`usbmux=1`), the Mali (`mali=N`), the display pipeline read (`display_probe=1`), Wi-Fi's PCIe link (`pcie=5`: the
BCM4383, the chip the Pixel 8a's driver steps were written for), Bluetooth (`bt=1`), thermal (`thermal=1`), the AoC
(`aoc=1`, with the Pixel 8's board id). 

## 2026-12-18: the Pixel 9 Pro (caiman) port's battery and touch power

- **Battery**: `hakios.akita_battery.c` is now the Pixel 9 Pro's (caiman) MAX77779 driver, ported from
  [appmeloncreator/iTensor](https://github.com/appmeloncreator/iTensor) (branch `kernel`, `drivers/board/zuma_usb_net.c`):
  the fuel gauge, charger and USB-C port controller on hsi2c6 (0x108d0000), the cable's input limit and the charge
  current by temperature, and the thermal limit from `hakios.akita_dvfs.c`. `fuelgauge=1` to try; not yet run on a
  Pixel 9a.
- **Touch**: already built (`touchscreen=2`, 2026-12-16: taps and swipes read). The Synaptics path now also reads
  LDO4M and LDO25M through ACPM and turns either on if it is off, as caiman's `zuma_touch.c` does (the same
  `hakios.akita_acpm.c` client). U-Boot's zuma touch already powers them, so this is a fallback.
- **Reference**: [plusminusios/hakios-komodo](https://github.com/plusminusios/hakios-komodo) (Pixel 9 Pro XL) was
  checked for the shared zumapro blocks (display, Synaptics S3908TG touch, USB, UFS).

## Not ported yet

- **Speakers**: two TI TAS2572s on I2C (the Pixel 8 has CS35L41s on SPI).
- **Haptics and flashlight**: the same chips on other buses (hsi2c9, hsi2c4); the drivers' bus addresses and USI clock
  offsets are to be moved and checked against zumapro's.
- **Panel commands** for google-tg4a (brightness, 60/120 Hz).
- **Cameras, GNSS, NFC (ST54L), fingerprint, sensors, cellular**.

## Next

1. ~~`FIRST_ARGS="cpus=1" mk-first-boot.sh`, `fastboot boot`: U-Boot's screen, the loader, `hello`.~~ Done.
2. `cpus=8`; then each built driver above, one per run, its log back with `pull-log.sh`.
3. ~~`hakios_ufs=1`~~ Done: U-Boot reads LUN 0 on zumapro. The install plan can go on.
4. ~~The partition~~ Done 2026-12-15, **keeping Android's data**: /data's f2fs shrunk online by Android's own kernel
   (`tools/f2fs-shrink`, F2FS_IOC_RESIZE_FS: 21.6 GiB moved out of the tail in 3 minutes), then the table written in the
   same session (`tools/carve.py --keep-data`): userdata sda34 LBA 2449894..22758394 (77.47 GiB, the f2fs exactly),
   **darwin sda35 LBA 22758400..31147002 (32.000 GiB)**. Both copies read back identical; after the restart Android
   booted with every app and file as before and `/dev/block/by-name/darwin` present.
5. iOS 27.2 (n104ap) unpacked on the computer (9.1 GB root, 5.8 GB shared cache): the user space built and written
   into darwin (INSTALL-PLAN.md, phase 4).

## 2026-12-15, evening: iOS 27's root from the flash, stopped at the shared cache

- The kernel built from source (xnu-8796, Darwin 22.5) with `ufs_hvc`: the prebuilt one only waits for the loader on another
  core and the 9a runs it on core 0 -- `mount /dev/ufs_darwin: Input/output error`, "no answer from the loader". Built here:
  `xnu-deps/setup.sh` (theos's toolchain at the END of PATH: first, its Mach-O ld breaks the host gcc), `dsymutil` from
  LLVM 18 linked into xnu-deps/host/bin; the UFS driver's IOMedia/IOStorage calls (12377 only) given empty weak defaults,
  hfs.h's `IOMallocDataShareable` mapped to 8796's data heap; AoC off in configs/tegu.config (its amp driver is off).
- With it: Apple's root volume from darwin, the OS and App cryptexes from behind it, `vfs_switch_root` done; /sbin/launchd
  starts and dies -- "Library not loaded: /usr/lib/libSystem.B.dylib ... no dyld cache": iOS 27's shared cache does not map
  ("more than 1 non-zero slide value", map failed kr=0x4). xnu-12377 (xnu-12377/ in the kernel tree) carries the fix
  ("shared region 0x1C0000000 long"); the Pixel 7a's 27.2 port (qkuz/hackios-lynx-27.2, same 24B119 iPhone12,1) runs on it.
  Next: the kernel on xnu-12377.
- The user space is compiled, not prebuilt (prebuilt/userland is the POCO's: stage0 mounts /hakios, runs /redwood/sbin/init);
  its static programs (stage0, init) arm64 (`STATIC_ARCH`: arm64e is refused, errno 86), the rest with clang 20's
  `-fptrauth-intrinsics`.
- The loader prints up to the last 256 KB of the returned log on tegu (16 KB held only the kernel's buffer, not init's).

## 2026-12-15, 17:14: iOS 27.2 up on the Pixel 9a (xnu-12377)

- The kernel on xnu-12377.121.6 (the kernel tree's xnu-12377/): the shared cache maps, Apple's launchd runs, 330 and more
  processes in 150 s; SpringBoard started (51 s, libhakios.sb.dylib in it), backboardd turned the display on and draws
  (1080x2340 surfaces), usbmux published with the computer on the cable. Restarting: installd, airplayd, cryptexd.
  Four little cores (cpus=4); the log returned whole (1.4 MB) after loader_return_after=150, watchdog reset, pull-log.sh.
- How it was built (kernel tree, Linux): `bash xnu-deps/compat-12377/fetch.sh`, `bash xnu-12377/apply.sh`,
  `xnu/sync-drivers.sh` and `tools/hakios-config.py kernel` with `--tree xnu-src/xnu-12377.121.6`; the macOS 26.1 SDK's
  Kernel.framework into xnu-deps/MacOSX26.1.sdk (joseluisq/macosx-sdks 26.1) for the DriverKit headers; clang 20 (12377
  uses __builtin_clzg/ctzg, clang 19 and later): xnu-clang takes XNU_CLANG_BIN or xnu-deps/host/clang-bin (some sub-makes
  run without the caller's environment); then
  `XNU_SRC=.../xnu-12377.121.6 XNU_COMPAT_INC=xnu-deps/compat-12377/include RC_DARWIN_KERNEL_VERSION=12377.121.6
  XNU_IIG_SDK=MacOSX26.1.sdk XNU_IIG_OVERRIDE=xnu-deps/compat-12377/iig ./xnu-build.sh -k -j4` (exporthdrs first); the
  kext symbol-set checks fail as on 8796 and the kernel links regardless. Two passes on 3 GB of WSL memory, about 25 min.
- Next: look at the screen in a run left going (loader_return_after=0), the big cores, the restarting daemons.

## 2026-12-15, 18:08: the USB link stays up

- Windows' Apple driver asks Apple's GET_MODE (vendor request 0xc0 0x45) every 5 s; drivers/usb/hakios.akita_usb.c stalled
  it and Windows reset the bus 5 s after each refusal, so usbmux dropped every few seconds and nothing over it lasted
  (lockdownd, the console on usbmux port 1). Answered now (mode 1; SET_MODE 0x52 taken, nothing changed): a 300 s run
  without one bus reset.
- An early panic seen twice (thread_max > 16 at sys_ulock.c:257; kmem_alloc of 16 GB) and not again with the same image:
  random, not the command line's length as first thought. Android reserves nothing in the kernel's window
  (0x880000000..0x9fc000000) and the loader cleans the cache over the kernel; not understood yet.
- iOS stays at the Apple logo with the progress bar at 15% (seen on the screen); what it waits for is the next question.
- 18:28-18:33, cpus=1: no early panic, and nothing is lost -- with cpus=4 the other three cores never joined anyway (PC=0,
  "1 of 4 processors are running"); a half-started core writing over memory is the suspect for the random early panic
  (thread_max read as 975175680 at physical 0x883c1d000, the start of a page). cpus=1 from now on until that is understood.
- USB: GET_MODE answered 4 (answered 1, Windows chose configuration 1, PTP alone, and never started usbmux); usbmux is
  listed in Windows' usbmuxd and the console on usbmux port 1 streams (launchd's whole narration).
- The data volume (ufs_write=1 var_hfs=ufs_darwin_data): found and opened, its journal header write failed (EIO) -> the
  memory filesystem. Not the loader's policy (darwin identified, writes allowed from 4194304): U-Boot's UFS writes fail on
  the 9a -- the loader's own writes into klog come back 0x8000000000000007 (EFI_DEVICE_ERROR). Reads work. Without
  /private/var on the flash installd dies ("Failed to get installd daemon container") and the boot stays at the logo.

- 18:40 U-Boot writes fixed (hakios_zuma_ufs.c): WRITE(10)/(16) with FUA allowed only on LUN 0 inside darwin from block
  4194304 (26952704..31147002 on this phone), everything else still refused. The HFS+ data volume now mounts on
  /private/var ("kept between boots"); the run made 24328 writes (2.8 GB, init filling the new volume), none failed.
  Still refused, as meant: the loader's own log writes into klog, and one read U-Boot sent marked host-to-device.
  The live console stopped ~2 s after launchd started on that run, so whether installd now gets past its container is not
  seen yet.
- 18:49-19:16, with the data volume on the flash: installd's and installcoordinationd's "daemon container" errors are
  gone. com.apple.datamigrator starts (pid ~101), calls AppleKeyStore selectors 0x5d (1 scalar + 18 bytes in) and 0x22
  (2 scalars in, 1 out) that MiniAppleKeyStore lacks, and is gone by 150-196 s (ustacks=com.apple.datamigrator: no such
  process). ustacks=top over the first 106 s: the processor 53% busy, launchd 13.6%, lsd 5.3%, backboardd 4.1%,
  SpringBoard 2.3% -- no migration going on; the logo's bar waits on something rather than working. The panic the screen
  shows at the end of each run is the planned return_panic. launchd's lines in the live console sometimes stop ~5 s in
  while the kernel's go on. Next: ustacks=SpringBoard (and backboardd) to see what the boot UI waits for.
- 19:20 ustacks=SpringBoard at 195 s (named with tools/a2s_lite.py: the iOS 27 cache is too big for qemu/symstack.py's
  table in this machine's memory): the main thread waits in a synchronous XPC call (LaunchServices / CoreServices ->
  Foundation -> xpc_connection_send_message_with_reply_sync); two FrontBoard work threads wait on a LaunchServices lock
  (CoreServices -> __ulock_wait2); one waits on a synchronous BoardServices call from ChronoServices. So SpringBoard sits
  waiting for lsd -- the second busiest process (5.3%), the one logging "denied attempt to escape CPU monitor" over and over.
  Next: ustacks=lsd.
- 19:47 ustacks=lsd at 162 s: lsd works, it is not deadlocked -- one thread running in CoreServicesStore
  (_CSStoreEnumerateUnits, walking the LaunchServices database), one waiting on the database's lock, the rest idle in
  dispatch / container manager calls. A first-boot rebuild of the app database, which SpringBoard waits for; the "escape
  CPU monitor" lines are lsd asking for PRIV_PROC_CPUMON_OVERRIDE (1015) and keeping the default limit, harmless.
  Next: one long run (loader_return_after=900) to see whether the rebuild ends and the logo gives way.
- 19:54-20:10, the long run (loader_return_after=900, uptime ~1000 s at the return): ustacks=top -- first 400 s 72% busy,
  lsd 24.4%; the next 240 s 96% busy, lsd 25%, kernel_task 16.5%, and new work started (com.apple.migrationpluginwrapper,
  assetsd, homed, installcoordinationd). The screen: 2-4 frames per 5 s the whole run, until 993-998 s: 139 frames in
  5 s (27 a second) -- something began to move just before the planned return_panic ended the run. No other panic.
  Next: a longer run (1800 s) -- the work done so far is kept on the data volume.
- 20:19-20:50, the 30-minute run: no panic but the planned one. lsd no longer near the top (the database built on the run
  before is kept on the data volume). Screen: bursts up to 306 frames in 5 s (60 a second) from early on, then mostly
  5-75 frames per 5 s -- the still logo was 2-4. Services of a booted phone running: ScreenTimeSettings, healthd,
  fitcored, maild, medialibraryd, momentsd, promotedcontentd. From ~15 min on the processor 97% busy: kernel_task ~44%
  and imagent ~37% every 5 minutes, steadily -- imagent (pid 66) spinning in something the kernel serves. Next:
  ustacks=imagent, and what the screen shows.
- 21:57-23:02, the processor hog: imagent left out (STOCK_DENY, INSTALL-PLAN) and axassetsd took its place with the same
  shape -- the daemon ~40%, kernel_task ~43%. The top listing now splits kernel_task by thread with each blocked
  thread's stack (xnu-12377/files/osfmk/arm64/user_exception_trace.c, the kernel tree): all of it one thread,
  akita_usb_thread. Its busy poll waited with delay(20), which the kernel spins (shorter than the idle latency), so on
  one core it held ~42% whenever the host kept the bus busy. Now it sleeps 50 us (assert_wait_deadline/thread_block).

## 2026-12-16: iOS's own logs, pulled from Android; SpringBoard's abort was HakiOS's

- `tools/pull_ios_data.py` (back in Android, root): iOS's `/private/var` (HFSX, the second half of `darwin`) --
  only the used blocks, ~900 MB in about 2 minutes -- into `~/tegu/iosdata/var.img`, crash reports and the system
  log (`db/diagnostics`) extracted with 7z. `tools/tracev3_strings.py` / `strings` on the .tracev3 files finds what
  a process logged as text (an exception's reason) without the format strings.
- SpringBoard aborted at each launch, about 20 s in, once the data migration was done (no progress bar any more):
  five launches, then launchd's reboot towards recovery. The system log had it: `+[SBAirplaneModeController
  sharedInstance]: unrecognized selector` -- HakiOS's injected `inject_sb.c` (a log line about the status bar's
  cellular items) asked for a class method iOS 27 no longer has. Asked first now.
- iOS's crash reports stopped being written about 00:53 (none for SpringBoard): not yet looked into.
- Not the cause, though answered now: MiniAppleKeyStore selector 0x87 (SpringBoard, 2 scalars in).
