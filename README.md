# OpenFullhan

Sensor libraries for Fullhan IP camera SoCs, built from source, laid out like
[OpenHisilicon](https://github.com/OpenIPC/openhisilicon). Used by
[OpenIPC](https://openipc.org/) firmware, which otherwise ships the SDK's
prebuilt `lib<sensor>_mipi.so` files.

## Supported hardware

| SoC family | Chips | Kernel | SDK the sources come from |
|------------|-------|--------|---------------------------|
| `fh8852v100` | FH8852, FH8856 (V100) | 3.0.8 | `FH8856_IPC_V1.2.0_20200324` |
| `fh8852v200` | FH8852V200/V210, FH8856V200/V210, FH8858V200/V210 | 4.9.129 | `FH885XV200_IPC_V1.1.0_20210716` + `FH885XV200_IPC_V1.1.0.FP13_20211202` |

The family names are OpenIPC's `OPENIPC_SOC_FAMILY`.

## Layout

```
libraries/
  include/<family>/        ISP, DSP and MIPI headers the drivers build against
  sensor/<family>/
    common/                the SDK's sensor_common (I2C, clock and register helpers)
    <vendor>_<sensor>/     one driver per directory
    sdk/                   the SDK's own sensor-build scripts, as shipped
```

## Provenance

The first commit is the sensor sources Fullhan ships in its SDKs'
`media_support/tools/sensor-build`, byte for byte; only their location
changed. Each source still carries its `BUILD VERSION: <SDK> @ <hash>` line.
The FH885xV200 base release ships the headers and build scripts, and its FP13
patch the `isp/libs/sensor` tree, so `fh8852v200` is the base with FP13 over
it, as the SDK intends.

| SDK path (under `media_support/tools/sensor-build/`) | Here (under `libraries/`) |
|---|---|
| `isp/include/*`, `dsp/include/*` | `include/<family>/` |
| `dsp/drivers/fh_std/include/*` (V200) | `include/fh8852v200/fh_std/` |
| `isp/drivers/include/version.h` | `include/<family>/version.h` |
| `isp/libs/mipi/mipi_ctrl.h` | `include/<family>/mipi/mipi_ctrl.h` |
| `isp/libs/sensor/{Makefile,Sensor.make,*.py}` | `sensor/<family>/` |
| `isp/libs/sensor/sensor_common/` | `sensor/<family>/common/` |
| `isp/libs/sensor/jxf22_mipi/` | `sensor/<family>/soi_jxf22/` |
| `isp/libs/sensor/ovos05_mipi/` | `sensor/<family>/omnivision_os05a/` |
| `README.txt`, `build.sh`, `setup_env.sh`, `isp/{Makefile,Rules.mk}` | `sensor/<family>/sdk/` |

The SDKs ship sensor sources for these two sensors only. Every other sensor
library in them is a prebuilt `.so`; drivers for other sensors are added here
as source.

## Sensors written here

| Family | Directory | Sensor | Sources of its register values |
|---|---|---|---|
| `fh8852v100` | `galaxycore_gc4653` | GalaxyCore GC4653, 2560x1440 at 15-30 fps, MIPI 2-lane RAW10 | GalaxyCore's datasheet (V1.0), and for the PLL/analog start-up and gain steps the datasheet omits, [sophgo/SensorSupportList](https://github.com/sophgo/SensorSupportList) (BSD-2-Clause, notice kept in `gc4653_mipi.h`) |
| `fh8852v100` | `soi_jxk05` | SOI JX-K05, 2560x1944 at 12.5-25 fps, MIPI 4-lane RAW10 | The JX-K05 driver in a Herospeed firmware for the Ginzzu HK-4xxW add-on cameras (see below) |
| `fh8852v200` | `imagedesign_mis4001` | MIS4001, 2560x1440 at 15, 20 and 25 fps, MIPI 2-lane RAW10 | The library in the Tuya F1602-D2's stock firmware (see below) |

Its ISP defaults are the SDK's JX-F22 tables. Its three `.hex` tunings are the
PB1's own, from the GC4653 tables in its stock firmware (`/usr/app/sensor`), as
tried and measured by a PB1 owner (OpenIPC/firmware#3418):

| File | For | md5 of the stock file |
|---|---|---|
| `gc4653_mipi_attr.hex` | day | `aa12acbccda726aaded3bd019f4ccf67` |
| `gc4653_mipi_night_attr.hex` | a grey night, under the IR lamp | `92c3fecd455f02815d61e0ac63e5c9e5` |
| `gc4653_mipi_whitelight_attr.hex` | a night in colour, under the white lamp | `6ff3af76baade04d04f22468942eb902` |

Each has these changes, the owner's:

- the first four bytes are `00 00 01 00`, the version `libisp` V1.2.0 expects;
- `0x2c`-`0x87`, the exposure record and the start of white balance's, come
  from the SDK's GC4633 file, which was the tuning here before. With the stock
  exposure the night picture came out dark. In that range the 16-bit word at
  `0x78` is `0x0100`, as in every day tuning in the SDK, and offset `0x6e` is
  `0x00`, not GC4633's `0x02`: bit 1 there tells `libispcore` that the sensor
  applies white balance itself, through the driver's `get_awb_gain`. The GC4653
  driver does not, so the ISP is left with zero gains and the white-balance
  loop divides by zero (SIGFPE in `SetWbGain`);
- in the night and white lamp files the longest exposure, the 16-bit word at
  `0x38`, is 2968 lines and not the GC4633 file's 1495. The driver starts at a
  full frame and the AE leaves that alone in the dark, so with 1495 a camera
  started in the dark ran at 2968 lines at 15 fps, and one started in daylight
  stayed at 1495 all night. 2968 is the longest that fits the 3000-line frame of 15 fps:
  the sensor needs 32 lines after it. At a higher rate `libispcore` stops at 5
  lines less than a frame, so the sensor makes the frame 27 lines longer, 1.2 %
  at 20 fps and 1.8 % at 30. The day file keeps 1495.

What the owner measured against the GC4633 file, same scene, 15 fps:

| | GC4633 file | This file | Stock firmware |
|---|---|---|---|
| IR lamp, noise in a snapshot | 16.3 | 6.4 | |
| White lamp, noise in video | 20.2 | 6.1 | 5.8 |
| Day, mean saturation | 68 | 109 | 97, another day |
| Day, blown out | 7.6% | 5.0% | 9.2%, another day |

And the night's exposure limit, both after a start in daylight, at 13.3 fps
(measured with 2995, before it was cut to what fits the frame):

| | 1495 lines | 2995 lines |
|---|---|---|
| IR lamp, total gain | 108x to 118x | 50x to 55x |
| IR lamp, brightness / noise in video | 57 to 58 / 4.7 to 5.2 | 70 to 72 / 5.1 to 5.7 |
| White lamp, total gain | 128x, the maximum | 79x to 114x |
| White lamp, brightness / noise in video | 64 to 68 / 7.3 to 9.8 | 104 to 109 / 6.9 to 7.9 |

The night and white lamp files are used only by a streamer that changes files at
night; one that loads a tuning once uses the day file.

The night file has no saturation, so it is for a grey night only. The colours of
the day file are stronger than those of the GC4633 file, which a PB1 owner
had scaled down by 42/50 (OpenIPC/firmware#1610); majestic's `image.saturation`
does the same.

The GC4633 file cannot share a running ISP with these. Bit 6 of `0x4b0` is set
in it, which tells `libispcore` not to write the sharpening curves, so after a
night the day picture kept the night's and was harsher than after a start.

### MIS4001 (`fh8852v200/imagedesign_mis4001`)

Written for the Tuya F1602-D2 (OpenIPC/builder#291), whose stock firmware
(`8.37.200`, application `dgiot`, platform "HC1702") has a MIS4001 library
the SDK does not. `mis4001_mipi.h` holds that library's register lists, picture
attributes, white-balance presets and local-tone-mapping curves, read out of it;
`mis4001_mipi.c` is written here on the SDK's `common/` (the stock library was
built on the same `sensor_common`, down to its version string) and keeps that
library's behaviour, which a harness driving both builds through every
interface slot against a simulated sensor shows register for register, except
in these places:

- **Orientation** (OpenIPC/majestic#416). The stock library wrote the
  orientation register, read it straight back, and moved only one of the two
  readout windows, chosen by what it read. A readback that still showed the
  previous orientation left a stale window and a magenta picture until the
  next switch. Here both windows are written from the orientation asked for,
  to the four states the stock library reached from a fresh start, which were
  checked on the camera. The Bayer table is the one measured there
  (OpenIPC/builder#292).
- `get_flipmirror` reports both bits, as `isp_sensor_if.h` defines them; the
  stock library returned the flip bit alone.
- The gain register is written only when its value changes. The stock
  library compared requests with a byte-wide copy of the last gain, so after a
  gain above 255 a request equal to its low byte was skipped and the sensor
  kept the old gain.
- Before any format, or after a refused one, `get_vi_attr` and
  `set_sns_frame_height` return an error. The stock library read through a
  null table there and crashed.
- **Slow shutter.** Under slow shutter the line is stretched, and the AE is
  told the line rate that results; the stock library went on reporting the
  mode's own. The AE's gain ceiling stays the stock library's `0x7fff`, not
  the sensor's 15.75x: the tuning was made against it, and with the real
  ceiling the AE settled at about 0.76x the gain and a picture about 15 %
  darker, in the dark and in dim day light alike, well short of either limit
  (measured on the F1602-D2, OpenIPC/majestic#416). The gain written to the
  sensor is capped at 15.75x either way.
- `init` sets the sensor clock before it probes, and fails when no MIS4001
  answers or the clock or I2C cannot be set up. The stock library probed
  first and carried on regardless, at `0x60`.

The tuning files came from the F1602-D2 builder profile, where they were made:
the SDK's OVOS05 tuning (the stock MIS4001 tuning could not be recovered),
with these changes measured on that camera.

- **Black level** (`0x2bc`, 12 x u16, one per gain step from 1x to 2048x):
  scaled to 50 %. The OVOS05 values are about 2x too high for this sensor and
  turned shadows green; checked on a ColorChecker shown on a monitor (dark
  greys neutral; 30 % goes magenta). In `mis4001_mipi_attr.hex` the first three
  steps are then 2000: at 1x gain 2074 left blacks short of red and 1870 turned
  them magenta. The last four steps (256x and up) are 10 % below the scaled
  values. Tested in a dark room in colour at about 1022x total gain
  (`isp_again` 255.5x, `isp_dgain` 4x), which is the 1024x step, with white balance held at
  602/537 (red/blue): the scaled value left the walls greener and lost detail
  in the dark parts; the lower one also makes dark parts brighter. The 256x,
  512x and 2048x steps are lowered by the same 10 % and were not tested. The
  other steps are the scaled values.
- **Colour matrices** (`0x238`, 4 x 24 bytes, 3x3 int13 with rows summing to
  512): in `mis4001_mipi_attr.hex`, `[[612, -126, 26], [-89, 721, -120], [5,
  -56, 563]]`, fitted to a second camera looking at the same scene in daylight.
  The night file keeps the earlier `[[561, -76, 27], [-178, 721, -31], [-8,
  -26, 546]]`, under which blue leaned cyan.
- **Saturation by brightness** (`0x65c`, 128 bytes, indexed by about half the
  8-bit luma, and `0x650`, 12 bytes, its weight per gain step; by their place in
  the file, `u08Gain` and `u08GainWeightMap` of `ISP_SAT_CFG`). In
  `mis4001_mipi_attr.hex` the first 18 entries are scaled by 0.4, rising to 1 at
  entry 20, against a blue tint in blacks. The weight is 255 at the first three
  steps; at OVOS05's 128 the table hardly acted. Ending the ramp higher dulled
  dark reds.
- **Gamma** (`0x828`, 160 x u16, 10-bit output; the input steps look like 64 of
  1, 48 of 4 and 48 of 16), in `mis4001_mipi_attr.hex`: deeper blacks and lower
  mid-tones, a little more at the very top. The similar tables at `0x6e8`,
  `0x968` and `0xaa8` changed nothing visible when scaled and are left alone.
- **3D noise reduction** (`0x334`, 12 nibbles, and `0x33c`, 12 bytes, both one
  per gain step; by their place in the file, `u08CoefIdxMap` and `u08MtStrMap`
  of `ISP_NR3D_CFG`). In `mis4001_mipi_attr.hex` the index is 1 at the first
  three steps, as in OVOS05, and 0 above. The strength is `10 10 10` at the
  first three steps, where OVOS05 has `0b 0a 0a`, and OVOS05's above. A higher
  value filters less. In daylight at 1x gain, `0b` left a clear trail behind a
  moving hand and `10` a faint one, while `40` flickered as much as no filter.
  In a dark room, under the infrared lamp and under a room lamp (2.4x to 4.1x
  gain), `10` left no visible trail, but neither did `40 30 18`, which filtered
  about the same there: the choice of `10` rests on the daylight test. The night
  file keeps the earlier values, index 0 and the strength halved, which left a
  clear trail in daylight.

The FH8852V200 streamer does not load `mis4001_mipi_night_attr.hex`. It uses
`mis4001_mipi_attr.hex` at night too, so the older values the night file keeps,
the trail included, are not what a camera shows at night.

### JX-K05 (`fh8852v100/soi_jxk05`)

For the Ginzzu HK-428W/429W/840W/841W add-on Wi-Fi cameras (FH8856V100, PCB
`SENSOR-K05-V1.1`; OpenIPC/firmware#3269). Their owner wrote the first
version of the driver and the tuning and ran both on two of the cameras. The
stock firmware, Herospeed's `FH8856_K05_WIFI_BD_W_21.1.51.1`, carries the
stock JX-K05 driver linked into its `AVServer`; that driver is where the
values below come from.

- **Start-up list.** The stock driver's 2560x1944 list at 25 fps, unchanged
  (`jxk05_mipi.h` describes its five lists).
- **Frame timing.** The stock driver has 2560x1944 at 25 fps (line length
  `0x2d0`) and 20 fps (`0x384`), both with 2000-line frames, and tells the
  ISP a frame of four times the line length by 2000 lines. Here 25 fps is
  the first list, and 20, 15 and 12.5 fps take the 20 fps line length with
  2000, 2666 and 3200 lines. The first version wrote the 25 fps list for every
  format and lengthened its frame from a nominal 2500 lines at 15 fps, so
  the 15 fps majestic asks for came out at 20 fps (19.93 in
  `/proc/driver/isp`), and it reported 4000 pixel clocks a line.
- **MIPI.** The stock driver's: four lanes, the 400-449 Mbit/s band, long
  frame on virtual channel 255.
- **Gain.** At 4x and below, the stock driver sets `0x6a` to `0x3c` and `0x39`
  to `0x41`; above it, the start-up list's `0x4c` and `0x71`. So does this one.
- **Slow shutter.** The frame is the mode's times the multiple the ISP asks
  for, as in the stock driver; the shutter is held 4 lines short of it.
- The gain and shutter registers, the orientation bits and the Bayer order
  (RGGB in every orientation) are the stock driver's, as the first version
  had them. The orientation is kept in the driver and written with every
  `0x12` write (standby, stream on, kick) rather than read back, since a
  failed I2C read gives `0xffff`.

`jxk05_mipi_attr.hex` is the owner's tuning (3268 bytes, md5
`3f82c143be2eac108e055ce348c23da6`): the SDK's OS05A tuning
(`../omnivision_os05a/ovos05_mipi_attr.hex`) with four ranges taken from the
stock firmware's 3076-byte tables, `jxk05_mipi_attr.hex` (day, at `0x276bb`
in the firmware file, md5 `0b8905f6...`) and `jxk05_mipi_night_attr.hex`
(night, at `0x2be3b`, md5 `5426f282...`):

| Range | From |
|---|---|
| `0x0040`-`0x006f` | night |
| `0x0088`-`0x009f` (white balance) | day |
| `0x00e0`-`0x0157` (colour matrices) | day |
| `0x0158`-`0x01bf` | night |

The stock tables carry another header (`0x1906` at offset 2, where the V100
SDK's have `0x0001`) and are 192 bytes shorter, so they cannot be used as they
are: the V100 ISP library always reads 3268 bytes. The stock driver loads the
day table by day and the night one by night (plus low-light and
high-temperature variants). With the spliced file, the crushed shadows, blown
highlights and green cast the OS05A tuning gave went away on the owner's
cameras, by day and with night mode forced. There is no night file yet.

## Kernel modules for Molchip FY01 (`kernel/fy01`)

The low-level media drivers of the MC6630 and MC6830, from the MC6630 SDK
V1.3.0. The first commit is Molchip's source byte for byte; the next ports it
to **Linux 7.3** (written against 7.3.11). It no longer builds on the SDK's 4.9.

| Module | What it drives | Tried on 7.3.11 |
|---|---|---|
| `mmz` | media memory zones, `/dev/mmz_userdev` | same results as Molchip's `mmz.ko` over 1500 allocations and frees |
| `fy_media` | the MPP's device bus, major 218 | loads and unloads |
| `fybase` | module registry, `/proc/umap`, log (`/dev/logfy`), video buffer pools (`/dev/vb`) | same results as Molchip's `fybase.ko`: `/dev/vb` over 6000 random calls, the log, and the functions the other modules call |
| `sys` | start and stop, binding, media clock, memory zones (`/dev/sys`) | same results as Molchip's `sys.ko` over 7500 random binds, unbinds, queries and sends |
| `vou` | video output: HDMI/VGA, CVBS, the GUI layers and write-back (`/dev/vo`) | `libmpi` shows pictures from an application, from the decoder and from bound modules: the same screens as with Molchip's `vou.ko` where both show something. Filling a channel, and layers drawn into one picture (always so for NTSC), use the drawing engine of `vppu` |
| `vppu` | picture scaler and 2D graphics, `vgs` and `tde` (`/dev/vppu`) | `libmpi` scales, crops and converts pictures, takes decoded H.264 and H.265 video from `vdu`, and does `tde` drawing: the same pictures as with Molchip's `vppu.ko`, also over 2100 random calls, except where Molchip's fails or takes RGBA8888 and BGRA8888 for 2 bytes a pixel. Decoder, scaler and display bound together show the same screen as Molchip's three modules |
| `vpu` | video post-processor, `FY_MPI_VPSS_*` (`/dev/vpu`) | `libmpi` scales, crops, converts, masks and overlays pictures from an application and decoded H.264 and H.265 video, and passes them to bound groups and to `vou`: the same pictures as with Molchip's `vpu.ko`, except where Molchip's has bugs. qemu-bench does not model noise reduction, deinterlacing, picture controls, histogram, scaler filters and slice compression: there only the register values were compared |
| `fyfb` | frame buffers for the GUI layers and cursors, `/dev/fb0` to `fb3` | an application draws in ARGB1555, 4444 and 8888, pans, moves and blends the layers over video, with colour key, compression and `tde` scaling: the same screens as with Molchip's `fyfb.ko` where both show something. Molchip's sometimes loses the first picture of a layer. Needs `CONFIG_FB=y` and `CONFIG_FRAMEBUFFER_CONSOLE` off; without `CONFIG_FB` it is not built |
| `bgm` | background model for smart encoding and AVBR (`/dev/bgm`): how much moves, scene changes, when to take a new background, and a map of what moves | with `libmpi`, decoder, scaler, `bgm` and `veu` bound together encode smart H.264 and AVBR H.265, eight channels at once. Same results as Molchip's `bgm.ko` over 6000 pictures for motion, scene changes and new backgrounds, and the same commands for the hardware. The map is made by the CPU with an algorithm of our own, checked with pictures whose moving parts are known; Molchip's map could not be compared, as qemu-bench does not model the block that makes it. The foreground that the map comes from is a simple threshold there, so how good both are for a real scene is not known |
| `bgm_cv` | only the device that `libmpi` opens for the background model (`/dev/bgmcv`) | opens and closes; its calls are refused, as nothing in `libmpi` uses them |
| `jpeg` | JPEG encoder and decoder (`/dev/jpeg`) | `libmpi` encodes and decodes: the same files and pictures as with Molchip's `jpeg.ko`, and the same results over 3500 random calls. When the stream buffer wraps, Molchip's can overwrite a file the user still holds; this one does not |
| `vdu` | Wave5 video decoder (`/dev/vdu`) | `libmpi` decodes H.264 and H.265, one to four channels: the same frames as with Molchip's `vdu.ko`, bit for bit those of a software decoder; streams with B-frames lose some frames with both |
| `veu` | H.264 and H.265 encoder with rate control (`/dev/hhe`), in the place of Molchip's `media_process`, `fh_rc` and `veu` | `libmpi` encodes pictures from an application and from bound modules, seven channels at once: the same commands and parameter sets as with Molchip's modules, apart from the fixes in the commit message, and a software decoder and `vdu` read the streams. The rate control is a new one. Smart encoding also works with `bgm`. The model does not run the block's firmware |
| `viu` | video input (`/dev/vi`) | same results as Molchip's `viu.ko` through `libmpi` and over 2378 random calls, except where Molchip's has bugs or this one checks more. qemu-bench has no video input: a test module wrote the frames and raised the interrupts, so no real picture has gone through it |
| `i2s` | sound: AI, AO, AENC and ADEC (`/dev/i2s-0` to `-3`) | `libmpi` records, plays, encodes and decodes: the same samples as with Molchip's `i2s.ko`, and the same results over 1800 random calls. It programs the sound's channels of the DMA controller itself: Linux 7.3 has no driver for it |
| `acw` | external audio codec NAU88C10 (`/dev/acw`, `project=nau88c10`), or none (`project=none`) | the same register writes as Molchip's `acw.ko` for each call, into a made-up I2C chip of a test module; not tried with a real codec |
| `tp28xx-ad` | TP28xx analogue front end, Molchip's older source: a test call only | loads and unloads |
| `tp2830` | TP28xx analogue front end: finds the formats of the cameras, sends PTZ commands (`/dev/tp2830`) | a test module played the chip: for 17 kinds of chip the same register writes as Molchip's `tp2830.ko` for start-up, for each format and each call, and the same steps while made-up cameras came, went and changed. Not tried with a real chip |
| `vdsp` | loads and starts the vision DSP, passes requests (`/dev/mc_vdsp`, sysfs) | same results as Molchip's `vdsp.ko` for its files, calls and `mmap`, except that a wrong `mmap` fails with another error. No DSP program has run: qemu-bench only answers the requests |

All of this was in qemu-bench's `fy01` machine only, not on hardware.

`mmz` and `fy_media` came without source too, but are builds of HiSilicon's GPL
`mmz` and `himedia`, so these are ported from OpenIPC/openhisilicon (1e125ad,
`hi3521a`). `mmz` keeps the ioctls of Molchip's, which the SDK's `libmpi` uses.

The goal is Molchip's MPP interface, so that `libmpi` runs unchanged. `fybase`,
`sys` and `vpu` are new code with the same interface as Molchip's, which came
without source; the scaler filters and default settings of `vpu` are from
Molchip's GPL `vpu.ko`. `libmpi` decodes video with `mmz`, `fy_media`, `fybase`,
`sys` and `vdu`, scales it and draws with `vppu` and `vpu`, shows it with `vou`,
does JPEG with `jpeg`, sets up and reads video input with `viu`, and records and
plays sound with `i2s`. `fyfb` gives applications frame buffers on top of the
video, `tp2830` finds the formats of the cameras. `veu` encodes, and `bgm` tells
it what moves. `bgm` and `bgm_cv` were written from a description of the
interface and behaviour of Molchip's modules, without Molchip's code. `bgm`
needs a device tree node, which is in `kernel/fy01/bgm/bgm_hw.c`.

`veu` needs the firmware of the encoder block, `fullhan/fy01-veu.bin`. It is not
in this repository; `kernel/fy01/veu/extract-firmware.sh` takes it from the
`veu.ko` of the SDK and checks its hash.

```sh
make -C <linux 7.3 build> M=$PWD/kernel/fy01 ARCH=arm CROSS_COMPILE=arm-linux- modules
```

## Building

Each sensor directory has a self-contained `Makefile`; pass the toolchain:

```sh
make -C libraries/sensor/fh8852v100/galaxycore_gc4653 CC=arm-openipc-linux-musleabi-gcc
make -C libraries/sensor/fh8852v100/soi_jxk05 CC=arm-openipc-linux-musleabi-gcc
make -C libraries/sensor/fh8852v200/imagedesign_mis4001 CC=arm-openipc-linux-musleabi-gcc
```

## Licence

GPL-3.0 (`LICENSE`) for the code written here. The SDK files keep their
origin (see Provenance); the GC4653 register tables carry Sophgo's BSD-2-Clause
notice.
