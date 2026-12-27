# Sony Xperia 1 VIII (pdx267)

LineageOS device tree for the Sony Xperia 1 VIII, built for the EEA model
XQ-GE54. OTAs assert the device name `XQ-GE`, not the model, so they also
install on the other variants (XQ-GE44 and XQ-GE74). Those were not tested,
and need their own firmware images (see [Firmware](#firmware)).

| | |
| --- | --- |
| SoC | Qualcomm SM8850 ("canoe"), Sony platform "chikugo" |
| Kernel | Linux 6.12 GKI (android16-6.12), built with Kleaf |
| Display | 1080 x 2340, 400 dpi |
| Stock base | 73.1.A.2.100, Android 17, security patch 2026-11-01 |
| Vendor API | 202504, first API level 36 |

All device data comes from the full OTA of XQ-GE54_EEA 73.1.A.2.100:
partition sizes, fstab, init scripts, module load lists, AVB layout,
properties, overlays and the blob list.

## Status

**The tree builds and boots LineageOS 24.0** on an XQ-GE54 with the
73.1.A.2.100 firmware. Touch, the setup wizard, Wi-Fi, the Wi-Fi hotspot, and
fingerprint enrolment and unlock work. In the boot log, these also start
without errors: the display (stock display HAL) and LiveDisplay, Bluetooth,
NFC, the modem (the radio turns on), the five cameras, the sensors, GNSS, and
the vibrator, thermal and audio HALs.

The stock camera app takes photos and records videos with every camera, and the
videos play with the right colors. They open and close smoothly and with the
same colors. AI camera, object tracking, automatic framing, 48 MP photos, bokeh
photos and videos, slow motion and 4K video at 120 fps work, and the latter
plays without stutter. Photos also work with a locked bootloader. Other camera
apps can take night photos (tested with Open Camera's X-Night). Battery cycle
count, capacity and first use date are reported, and the cycle count increases.
The phone charges wirelessly, and charges other phones with Battery Share, also
after they have been lifted off and put back. The charging limit works, and
Miracast shows the screen on a TV. So does an HDMI adapter on the USB port, with
sound, as a copy or as a second desktop, which needs a mouse.

With a SIM, LTE data and 5G work. VoLTE calls work in both directions, on the
earpiece, the speaker and a Bluetooth headset, and so do mute, hold and mobile
data during a call. SMS work as well. Calls over Wi-Fi work if the Wi-Fi has
IPv4. The call volume has stock's 8 steps. GPS finds the position. The compass
has to be calibrated once, by using it for a while and turning the phone in all
directions, away from metal. The sensor firmware then keeps the calibration over
a reboot. A microSD card mounts, a USB keyboard and mouse work, and NFC reads
tags.

Audio runs on stock's vendor stack (see below): both speakers play with the
right channel orientation, and the 3.5 mm jack, USB audio, Bluetooth audio and
the microphone work. Bluetooth headphones get LDAC or aptX Adaptive, also with
the settings for aptX Lossless and with low latency for games (tested with the
Bose QuietComfort Ultra, 2nd generation). Sony's Quality settings are in
Settings > Sound. The Dolby Sound switch, modes and equalizer, 360 Upmix and,
not confirmed on the phone yet, DSEE Ultimate change the sound during playback
(see below). The vibrator works too.

OTAs carry stock's firmware (see [Firmware](#firmware)). They install with
LineageOS' Updater and from recovery, and the phone boots from the slot they
were installed to. An incremental OTA worked with the Updater as well. The
tree's own boot control HAL switches the slots, `tzxflattest` included. Signed
with a custom AVB key, LineageOS also boots with a locked bootloader (see
[Notes](#notes)).

The kernel was built in a LineageOS `kernel-6.12` workspace with the targets
and flags that `kernel.mk` and Soong use (see [Kernel](#kernel)).

### Not tested yet

- NFC with a payment terminal and eSIM.
- USB drives.
- Satellite messaging.
- Whether the SIM is unlocked again after the phone restarted unexpectedly (see
  SELinux below). The PIN is saved.
- An OTA with newer firmware. Only a build that already has the tree's own boot
  control HAL may install one, and only with the Updater: recovery has its own
  copy of the HAL, which has not switched slots yet (see [below](#firmware)).
- The other variants, XQ-GE44 and XQ-GE74.

### Does not work properly yet

- HDCP on displays over USB-C: its keys fail their check in the TEE
  (`hdcp1_verify failed`). The cause is not known. The TEE lacks other keys as
  well (see [Notes](#notes)).

### What has been checked

- The kernel: its modules cover the stock module lists, depmod resolves all
  of them, and its `dtb.img` and `dtbo.img` hold the stock device trees. See
  [What the kernel build was checked for](#what-the-kernel-build-was-checked-for).
- `extract-files.py` was run against the extracted 73.1.A.2.100 OTA with
  LineageOS `extract-utils`:
  - all 2822 entries were found;
  - the fixups of all 74 fixed-up blobs applied, and the NEEDED entries and
    config edits they produce were checked.
- The generated vendor makefiles have:
  - 1669 modules and no duplicate module names;
  - no clash with `device.mk` packages or copied files, and no blob installs
    where a source module of the product (with its required modules) does.
- No module that reaches a blob uses two versions of one AIDL interface, the
  check Soong's `aidl_interface` build runs. This was evaluated from the
  Android.bp files, not with Soong.
- The VINTF fragments declare no HAL instance twice, and every HAL they
  declare is in a framework compatibility matrix and fits it (202504, or
  the device matrices; Dolby DMS is in `vintf/device_framework_matrix.xml`, as
  in stock's).
- The product name properties were generated with LineageOS'
  `gen_build_prop.py` and checked with its `post_process_props.py`. Loaded in
  init's order, they give the names in [Notes](#notes), and Dolby's device
  check passes; with the previous names it failed, as on the phone.
- The SELinux policy (24.0 platform, `device/qcom/sepolicy`, `sepolicy_vndr`,
  `hardware/sony`, `device/lineage/sepolicy` and this tree) compiles with
  `checkpolicy` 3.9, and all neverallow rules pass.
- Every vendor-specific shared library the blobs link against is either a
  blob here, or left to source exactly as in LineageOS' SM8850 OnePlus and
  Sony trees (for example `vendor.semc.hardware.aidldisplay-V2-ndk` from
  `hardware/sony`). This was not checked with a full Soong build.
- Blobs that are loaded with `dlopen` (CamX platform settings, LIPE/OFE
  drivers, face detection, SNPE runtimes, Adreno `kbc` files, WLAN daemons) were
  found by scanning the extracted blobs for file names they reference.
- XML, JSON, Python and blueprint files parse. Every path in `device.mk` and
  `BoardConfig.mk` exists.
- The `lxs_ts` sysfs nodes used by the Lineage touch HAL were checked against
  Sony's kernel source for this phone.
- The boot control HAL (see [Firmware](#firmware)): LineageOS' unchanged code
  with this tree's partition list was run on simulated disks that have the
  phone's partition names. Slot switches in both directions gave exactly the
  expected partition tables, also when the HAL before it had left `tzxflattest`
  behind. Cutting the power at every single write of a switch never left a disk
  without a valid partition table. Stock's HAL library, run on the same disks in
  an emulator, switches the same partitions the same way, and also
  `pvmfw_signed` and `qtvm_dtbo`, which no OTA writes.

### What works and what it needed

These parts work on the phone. The notes say what they needed, and for some how
the log shows that they work.

- Kernel: the modules are built from Sony's 73.1.A.2.74 sources, while the
  device trees and blobs are from 73.1.A.2.100. The display, touch, cameras,
  sensors, WLAN, Bluetooth, NFC, audio, the modem and charging work with them.
- StrongBox: as on stock, the SPU KeyMint 4 blob serves `IKeyMintDevice/strongbox`.
  Its init script starts it when `ro.vendor.board.family` is `f-canoe` and
  `ro.vendor.qti.soc_name` is `canoe`. The eSE StrongBox in the stock vendor
  image only runs on other SoCs, and stock declares no Weaver HAL. At boot,
  `keystore2` logs KeyMint version 400 for `STRONGBOX`.
- Codec2: the video service is relinked from `media.c2` V1 to V2, as on
  OnePlus SM8850. The Dolby and MPEG-H stores stay on V1, the version
  LineageOS' `libcodec2_aidl` implements.
- Audio: the vendor audio stack comes from stock (see
  [Extracting proprietary files](#extracting-proprietary-files)). With the
  source-built AGM, PAL plugins and HAL service, nothing played, although the
  stream reached the DSP, and the source effect HAL's classes clashed with
  stock's. With stock's stack, startup file and SELinux rules, the speakers,
  3.5 mm jack, USB and Bluetooth audio and the microphone work. The speaker
  calibration that PAL looks up in MiscTA is not on this phone (see
  [Notes](#notes)); the amplifiers still report their calibration as
  applied. The earpiece and the speaker work in calls.
- Volume steps: stock sets 8 call volume steps (default 7) and 30 media
  steps (`ro.config.vc_call_vol_steps`, `ro.config.vc_call_vol_default`,
  `ro.config.media_vol_steps`), and so does the tree. PAL maps the call volume
  onto the ACDB's voice volume levels (`maxVolIndex` 8 in
  `resourcemanager_canoe_qrd.xml`), so with Android's 5 call steps the keys
  skipped levels, the top step went from level 2 straight to the loudest, 0,
  and the speaker crackled there. Android 17 shows the call volume on
  Bluetooth SCO's scale (1 to 15), but the keys still moved in 5 steps.
  Stock's 8 steps fixed the call volume. With 30 media steps, the volume index
  that ExtendedAudioService hands to the Dolby processing and the overlay's
  safe headphone volume index (16) are on stock's scale.
- Speaker tuning: in stock's DSP tuning (`QRD_acdb_cal.acdb`), the compressor
  for music on the speakers ends with a limiter whose threshold is above full
  scale, by 2.5 dB on the left and 0.5 dB on the right. The equalizer before it
  raises the level, and the limiter at the end of the graph only works while
  several streams play. So from about 7/8 of the volume on, the DSP cut off the
  peaks of loud music, which crackled in the treble. The other 40 compressors in
  the file stay below full scale. `extract-files.py` gives this one the limiter
  that stock uses for low latency sound on the same speakers (-1 dB, 8 ms of
  look-ahead). In a simulation of the graph with Qualcomm's published limiter
  and four loud songs, no sample was cut off any more. Up to 7/8 of the volume
  the level hardly changes (0.3 dB at most), at full volume loud music gets 1 to
  2 dB quieter. This is not confirmed on the phone yet.
- Dolby: the DAP effect runs fully only if 3 of
  `ro.product.vendor_dlkm.model` (`Pdx267`), `ro.product.vendor_dlkm.name`
  (`pdx267`), `ro.product.brand` and `ro.product.manufacturer` (`Sony`) match;
  the game DAP and spatializer effects contain the same check. With
  LineageOS' names only the last two did, and the log showed
  `Dolby Security Check is FAIL`: the effect then switches off its
  equalizers, virtualizer, dialogue enhancer, volume leveler and bass
  enhancer, and ignores setting changes. The names are now as on stock (see
  [Notes](#notes)), and `logcat -s DlbGenClass2` shows `PASS`.
  AudioFlinger also pauses the effects on the output mix while a stream has an
  effect of its own, and here every media stream has one, Dolby's volume
  listener. So once switched off during playback, Dolby stayed off until the
  playback stopped. Stock's AudioFlinger exempts the Dolby, DSEE and 360 Upmix
  effects. LineageOS' exempts only Dolby's, by a type that this blob does not
  report, so `extract-files.py` gives all three blobs that type. DSEE uses one
  ID as both its type and its UUID, so the effects config, DseeService and
  Sony's sound library get the new ID too. Sony's 360 library opened Upmix by
  its type and now uses its UUID. All three now start and stop with their
  settings during playback.
- DSEE Ultimate: on stock, the effect only holds the setting, and AudioFlinger
  does the processing with Sony's `libsonydseeaudioresampler.so`. Three neural
  networks correct the level of 36 frequency bands below 12 kHz by up to 0.6 dB,
  rebuild the treble that a lossy codec cut off, and add frequencies above 24
  kHz. A list says which codec and bitrate each app uses, for example AAC with
  256 kbit/s for YouTube Music. LineageOS' AudioFlinger has none of this, so
  `libdsee_ultimate`, in `dsee`, calls the first two networks from the effect.
  `extract-files.py` connects it to Sony's effect. The third one is left out,
  because the music runs with 48 kHz here.
  An effect gets the music of all apps together and after the volume control. So
  instead of using the list, it measures where the treble ends, and it raises
  the level for the networks. After about 3 seconds of music that ends below
  19.6 kHz, as with AAC or MP3 up to about 192 kbit/s, it rebuilds the rest up
  to 24 kHz. It leaves other music alone, such as lossless files and Opus, which
  goes up to 20 kHz. With the setting on, all sound of this output is 75 ms
  later, also with videos.
  Stock only reads a quarter of the file for the first network, because it takes
  the number of values for the number of bytes. Here, it is read completely.
  In the emulator, the treble (13 to 20 kHz) of eight songs in AAC with 128
  kbit/s differed from the original by 4.3 dB on average before, and by 1.9 dB
  after it.
  `adb logcat -d -s dsee_ultimate` shows what it does.
- aptX Adaptive (Snapdragon Sound): LineageOS' Bluetooth stack does not know
  this codec, so headphones with it got AAC. The stack can take codecs from the
  audio HAL, but only if the Bluetooth chip has version 1.04 of Android's HCI
  requirements. This one has version 1.03, and the stack has no room for the
  codec's descriptions either. Two adapters in `bluetooth` translate. One offers
  the codec in place of stock's Bluetooth audio HAL. The other one shortens the
  descriptions on their way through the Bluetooth HAL, and starts the codec with
  stock's commands. `extract-files.py` connects them to the two HALs. The stack
  only asks the audio HAL for a codec with the flag
  `a2dp_offload_user_codec_selection`, which `bluetooth/release` sets for this
  phone. The stack does not tell the audio HAL the codec's settings either, so
  the first adapter keeps them in a property. When a game starts or ends, the
  stack restarts the connection, so that the audio HAL can choose other
  settings. It cannot compare those of a codec that it does not know, so it also
  did that if nothing changed. Android saw no reason to start the sound again
  then, and music that was playing left the headphones silent until they were
  connected again. So the first adapter only tells the stack of a game if the
  settings change (see low latency below). As on stock, headphones that also
  have LDAC use that. Settings show the wrong name, for example "HD audio: AAC":
  they name the best codec that the stack could choose, and this version of
  Android files the codecs of the audio HAL under those for receiving audio.
  That is corrected in Android 17 QPR2. Until then,
  `adb logcat -d -s bluetooth_hci_adapter` shows what is used ("Starting aptX
  Adaptive"). To turn it off, set
  `persist.vendor.bluetooth.aptx_adaptive.enabled` to `false` as root, and then
  Bluetooth off and on.
- aptX Lossless is a part of aptX Adaptive. With headphones that have it, the
  codec runs at 44.1 kHz instead of 48 kHz, as on stock. The encoder on the DSP
  changes between lossless and compressed audio on its own, depending on the
  connection, and does not report which one it uses. Lossless audio needs
  Qualcomm's fast radio mode (QHS), which the Bluetooth chip uses on its own if
  both sides have it. The log of `bluetooth_hci_adapter` shows when it does. As
  in stock's stack, the property
  `persist.vendor.qcom.bluetooth.qhs_support` decides instead of the chip if it
  is set: 1 allows the mode, 0 forbids it.
- Low latency for games: while a game plays, headphones with aptX Lossless
  change to 48 kHz and to the codec's mode with low latency, as on stock. The
  encoder for lossless audio has no such mode. Both devices have to agree on
  this, which interrupts the sound for about half a second. So it happens as
  soon as a game has played sound for a second, which is mostly before its menu
  is there. The way back waits until nothing plays any more and the last game
  was 30 seconds ago. Music that goes on after a game has no interruption, but
  it gets lossless audio back only after the next pause. A game is whatever an
  app marks as such (`USAGE_GAME`). Stock has an app for this, aptxals, which
  looks at whether the app in the foreground uses Android's fast audio path. It
  also switches headphones that only have 48 kHz, which stay with high quality
  here.

  Left to Android, the interruption took one and a half seconds, and stock's
  code does the same. When Android hears of another sample rate, it mutes the
  sound, asks the audio HAL to restart it, and stays silent for another 0.7
  seconds after that. So the adapter keeps this to itself, and the developer
  options go on showing 44.1 kHz. It asks the audio HAL for the restart on its
  own. `extract-files.py` also removes a wait of 0.2 seconds from that restart
  (`libar-pal`). It is there for the rest of the old sound, which cannot reach
  the headphones any more at that point.

  `adb logcat -d -s bluetooth_audio_adapter bluetooth_hci_adapter` shows the
  changes. To turn it off, set
  `persist.vendor.bluetooth.aptx_adaptive.low_latency` to `false` as root and
  connect the headphones again.
- 5G: the modem reports NR, but telephony left it out. Without
  `ro.telephony.default_network`, Android's default network mode is
  WCDMA-preferred, and telephony also derives the carrier's allowed network
  types from it: 2G/3G only. So Settings showed no 5G modes and a new SIM
  started on 3G. It is now `26,26` (NR/LTE/GSM/WCDMA on both slots), as on
  stock. A SIM that was already set up keeps its stored mode: choose 5G under
  Preferred network type once. 5G then works.
- Satellite: telephony binds QTI's NtnSatApp
  (`config_satellite_service_package`, as on stock). While it was missing,
  telephony retried the bind forever; now `logcat -s SatelliteModemInterface`
  shows no `Error binding`. QTI's transmit power service app (TxPwrAdmin) was
  missing as well. Satellite messaging itself is untested.
- SELinux: the policy comes from `sepolicy_vndr` and `hardware/sony` plus the
  rules here: the vibrator, Sony key provisioning (`keyprovd`) and
  `charge_service` (both as in the stock ODM policy), the camera and thermal
  properties, and wakeup and flash LED sysfs nodes. The denials left in the
  first boot log are not allowed by the stock policy either. From the stock
  vendor and ODM policy: the audio HAL's MiscTA, secd, GPU, 360 Reality Audio
  and settings UI version rules, Dolby DMS, and MiscTA for the vibrator and the
  SPC service. ThreeSixtyRASystem runs in its own domain, `threesixtyra_app`, as
  on stock. SoundEnhancement targets SDK 35, so LineageOS runs it as
  `platform_app_36`, which gets the audio property and Dolby DMS rules of
  `platform_app`, as on stock. The SPC service also needs secd and a folder of
  its own. It keeps the SIM PIN encrypted, so that the SIM is unlocked again
  after the phone restarted unexpectedly. With an unlocked bootloader, it
  switches itself off.
- Camera: the Sony camera stack runs as stock blobs on top of CamX. Opening a
  camera needs `keyprovd` to set `vendor.sdm.wakeup`: before that, secd reports
  its key service as not ready, Sony's OpenCL kernels (`libsomc_chokoball*`)
  cannot be prepared and the open never returns. Photos are processed on the
  DSP through QNN: without the HTP V81 libraries (`libQnnHtpV81*`) the
  snapshot fails and the provider aborts to restart the camera.
- Video playback: the QTI hardware decoders run Sony's VPP filter, which asks
  `vppservice` for Sony's video effect HAL (`IAidlSwiqi`). `vppservice`
  registers that HAL itself, which needs its VINTF fragment
  (`vendor.somc.hardware.videoeffect.xml`); without it every decoder start
  waits 5 s and MediaCodec gives up first. Videos play now.
- Video colors: while a video opens or closes, the GPU composes it instead of
  the display hardware. For that, the display HAL gives SurfaceFlinger Sony's
  color table for the video, which is more vivid than the plain conversion in
  the Standard color mode. The table is made for Qualcomm's changes to stock's
  SurfaceFlinger: red changes fastest, and it takes and returns gamma-encoded
  values. AOSP's follows the composer3 interface, where blue changes fastest and
  values are linear, so the videos showed red and blue swapped. With the tables
  switched off (`vendor.display.disable_query_luts=1`), the colors were right,
  but changed once the animation was over. `libcomposer_luts_shim`, in
  `composer-shim`, translates each table into a chain that SurfaceFlinger
  applies step by step: two curves, or three for HDR, that turn a value into its
  position in the table, and the table in the right order with linear values.

  Its first version did not cut off values outside of the valid range, as
  stock's shader does. Videos have them in saturated areas, and AOSP's shader
  reads a wrong entry of the table for them: blue turned dark, and red got green
  and blue pixels. With Sony's tables and the formulas of both shaders, the
  colors of the current version differ from stock's by less than 0.4 (delta E)
  on average for SDR and HLG videos, and they look right on the phone.

  SurfaceFlinger dropped frames while videos opened and closed, because the GPU
  clock was too low (see the performance service below). The first time that it
  needs another combination of tables and animation, it also compiles a program
  for the GPU, which took 86 to 181 ms. It keeps these programs across reboots.
  In Creator mode, the table for SDR videos is the plain conversion, which
  SurfaceFlinger does without one.
- Battery health: Sony's battery driver reports only the cycle count, learned
  capacity and battery dates that `charge_service` stores in it (from MiscTA
  and `battchg_ext`), so the stock daemon runs here as well. The first use
  date is recorded in MiscTA once by Sony's `BatteryFirstUsageChecker`, when
  network time is known and no valid date is stored. There is no source for a
  battery serial number or part status, on stock either. The first use date
  shows, and the cycle count increased after a full discharge and charge.
- Battery Share: the charger's `wireless_boost_en` switch turns it on, and
  another phone then charged with 2.5 to 3 W. The charger firmware confirms a
  change at once but makes it about 0.1 s later. LineageOS' default PowerShare
  HAL returns before that, so its tile showed the state from before the tap. The
  HAL in `powershare` waits for the change, as Sony's tile does. It also ends
  sharing when Sony's app would: at 30% battery, after 5 minutes without a
  device, 1 minute after the device is gone, after 3 hours (the app's default
  limits), when a USB charger is connected, and when the charger reports a
  reason to stop, such as a full battery or too much heat. When the device is
  lifted off, the firmware also reports an error, for which Sony's app would end
  sharing at once. The HAL switches the charger off and on again instead, so
  that it looks for a device until the minute is over. The first tap, the 5
  minutes, the USB charger, and lifting the device off with and without putting
  it back were tested. Unlike Sony's app, it does not end sharing when the
  camera opens. The tile and its notification only change when the quick
  settings are opened the next time.
- Charging control: two switches of Sony's battery driver set the charging
  current to 0. `smart_charging_interruption`, which LineageOS' other Sony trees
  use, makes the driver report that the battery still charges, so the limit
  seemed to have no effect, although the battery current was 0. It also lets the
  battery charge again after 30 minutes if nobody repeats the request. The tree
  uses `lrc_charge_disable`, which does neither. The phone then runs from the
  charger, so a battery above the limit keeps its level until it is unplugged.
  In a test at 93%, the current dropped to 0 and the battery did not count as
  charging. It charged again as soon as the limit was switched off.
- Miracast: stock ships Qualcomm's stack for it, but switches the feature off
  (`config_enableWifiDisplay`) and hides its menu entry. The tree switches it
  on. It has to be enabled in the menu of the Cast settings first. With a TV,
  Qualcomm's services negotiated 720p at 30 fps. Stock has no HDCP service for
  it, so protected videos cannot be cast.
- Thermal: `thermal-engine` waits 1 s for its QMI servers and adds no modem
  cooling devices whose server comes up after that. Started with class main as
  on stock, it missed the modem's by 20 to 110 ms on three of four logged
  boots, and Sony's device monitor then logged `Not found modem_lte_dsc` (and
  the other modem devices) every second. It now starts once the peripheral
  manager reports the modem online (`vendor.peripheral.modem.state=ONLINE`,
  0.2 to 0.3 s before the modem's server), or at boot completion if that never
  happens. On the first boot with this, it started 66 ms after the modem and
  logged no `Not found`.
- Refresh rate: the panel has seven modes, from 120 Hz down to 15 Hz, and
  SurfaceFlinger uses stock's timers (250 ms idle, 200 ms touch). With no
  minimum refresh rate set, Android idles at 15 Hz, and every scroll and zoom
  began with a hitch: the first frame came 75 to 92 ms after the touch, and
  frames that SurfaceFlinger composed around the switch back to 120 Hz still
  carried presentation times from the 15 Hz timeline, which the display driver
  waited for, up to 60 ms. Stock never idles that low: its DisplayBooster sets
  a minimum of 30 Hz. XperiaDisplay sets 60 Hz, which was smooth in testing,
  and the display driver (sm8850-modules) no longer waits for an expected
  present time more than two frames away. The work durations per refresh rate
  that Qualcomm's composer extension gives stock's SurfaceFlinger (table 6 of
  `advanced_sf_offsets.xml`, and three quarters of a frame below 60 Hz) are
  set through LineageOS's `debug.sf.*.duration.<fps>` properties; LineageOS's
  SurfaceFlinger has no hook for the extension itself. Gestures now start
  smoothly, and the always-on display, which the panel enters from its 60 Hz
  mode, works.
- Performance service: Qualcomm's `perf2-hal` has different clocks for each
  refresh rate. When the display HAL tells it that the GPU has to compose
  frames, it keeps the CPU above 500 MHz at 60 Hz. At 120 Hz, it keeps the CPU
  above 1.5 GHz and the GPU at level 5 (826 MHz on the test phone) or higher. It
  only asks the display HAL for the rate when it starts, 0.3 to 0.6 s too early
  on three logged boots, and assumes 60 Hz then. On stock, the composer
  extension in SurfaceFlinger tells it about each new rate with the hint
  `0x1094`. LineageOS' SurfaceFlinger does not, so the phone always ran with the
  clocks for 60 Hz. When a video opened at 120 Hz, the GPU was at 160 to 190 MHz
  and took 17 to 22 ms for a frame. `composer-shim/refresh_rate.cpp` now sends
  the hint as soon as SurfaceFlinger asks the display HAL for another mode. The
  service follows a higher rate at once and a lower one after 10 s, and keeps
  the current one in `/data/vendor/perfd/current_fps`. Videos have opened and
  closed smoothly since then. After scrolling, the service logs
  `Failed to reset optimization [15, 29]` to `[15, 32]`, although it did restore
  these four thresholds: its function returns the wrong result.
- LiveDisplay: its service connects to the display composer (`display.qservice`)
  when it starts and aborts if the composer has not registered it yet. Started
  with class late_start, it came too early on two logged boots and only worked
  once init restarted it 5 s later. `init.sony.rc` now starts it when LineageOS
  first asks for it, which it does when the boot completes. When the composer
  restarted, it kept its old connection, and its calls failed. LineageOS crashed
  on that every time it started, until the phone was rebooted. `init.sony.rc`
  now stops it then, so that LineageOS starts it again. Restarting the composer
  by hand no longer ends in that loop.
- Night mode in other camera apps: Sony's extension library asked for an
  uncompressed picture, but the camera service only merges several frames for a
  JPEG. The library also made the camera restart for every photo, and the
  default settings of the app could switch the night mode off again. With the
  patch, a photo consists of eight merged frames, as in Sony's camera app.
- Wi-Fi calling: in a Wi-Fi with IPv4, the modem registers within 3 s and
  carries calls (tested in flight mode). It does not register in a Wi-Fi that
  only has IPv6, even with NAT64 and DNS64. The modem only asks for the IPv4
  address of the carrier's gateway, also when it is told that there is none.
  Whether it prefers IPv4 or IPv6 is part of the carrier's setting in the modem
  firmware. Qualcomm's CneApp also gave the modem the phone's last IPv6 address,
  which can belong to an old prefix that the router still announces. The DNS
  server did not answer that address. `blob-patches/CneApp.patch` makes the app
  take a current one.
- XperiaDisplay (see [below](#xperiadisplay)): its settings page, the minimum
  refresh rate, the sunlight boost and auto creator mode work.
  `logcat -s XperiaDisplay` shows the HAL connection and when a camera app
  switches Creator mode on and off.
- Firmware (see [below](#firmware)): OTAs carry stock's 38 firmware images.
  In a built OTA, all of them have the sizes and SHA-256 hashes of the stock
  OTA's payload manifest. Before the first OTA, they also matched the slot the
  test phone ran, while 37 differed in the other slot, which that OTA then
  wrote and the phone booted from.
- GPS data from Qualcomm: stock's `xtra-daemon` downloads satellite data and the
  time from `xtracloud.net`. Its requests contain the phone's model and a fixed
  ID of the phone. LineageOS switches it with "Use assisted GPS" in the location
  settings, which is off by default. Stock's start rule does not know that
  switch, so `extract-files.py` changes the rule. While the switch is off, the
  first position takes longer.
- QCC, Qualcomm's data collection: the tree leaves out the collector
  (`qcc-vendor`) and the app that uploads to Qualcomm. Android skipped that app
  before as well, because its manifest asks for a property that this phone does
  not set. Stock's GPS and audio libraries link QCC's client libraries, and the
  common compatibility matrix asks for its system service, so these stay.

## Kernel

### Sources

[sonyxperiadev/kernel](https://github.com/sonyxperiadev/kernel) cannot be
used. It is the old AOSP "Open Devices" kernel. Its newest branch,
`aosp/LA.UM.9.16.r1`, has no SM8850 support and no 6.12 GKI.

Sony publishes the GPL source for this phone in
[sonyxperiadev/kernel-copyleft](https://github.com/sonyxperiadev/kernel-copyleft),
branch `73.0.A.2.xxx`. That branch holds only the Qualcomm "soc-repo" Kleaf
platform. The techpacks (audio, display, camera, video, WLAN, ...) are only in
Sony's full source archive for the release, and the techpack device trees are
not published at all.

The kernel is built from three repositories, made from exstrim401's import of
Sony's 73.1.A.2.74 archive
([platform](https://github.com/exstrim401/android_kernel_sony_sm8850-platform),
[modules](https://github.com/exstrim401/android_kernel_sony_pdx267-modules),
[devicetrees](https://github.com/exstrim401/android_kernel_sony_pdx267-devicetrees))
with LineageOS' Kleaf changes for SM8850 on top:

| Workspace path | Repository | Contents |
| --- | --- | --- |
| `kernel/platform/kernel-6.12/vendor/sony/sm8850` | `android_kernel_sony_sm8850` | soc-repo platform, kleaf-scripts, in-tree SoC and Sony drivers |
| `kernel/platform/kernel-6.12/vendor/sony/sm8850-modules` | `android_kernel_sony_sm8850-modules` | techpacks, Sony (semc) modules, NXP NFC, wonder |
| `kernel/platform/kernel-6.12/vendor/sony/sm8850-devicetrees` | `android_kernel_sony_sm8850-devicetrees` | Qualcomm/Sony device trees, and the phone's own device trees from its firmware |

The rest of `kernel/platform/kernel-6.12` (`common`, `build/kernel`,
toolchains) comes from LineageOS' `kernel-6.12` manifest snippet, which
`lineage.dependencies` pulls in. AOSP `build/kernel` is used unchanged.

Each repository's README lists its changes. In short:

- the LineageOS platform commits (package-relative paths, unsafe DDK headers,
  GKI and techpack module packaging, techpack UAPI headers, `pkg_install`
  dists) are cherry-picked;
- `kleaf-scripts/techpack_modules.bzl` lists the Sony and techpack modules;
- the techpacks no longer depend on Qualcomm's modified Kleaf, and the camera
  techpack gets its Canoe config again;
- FELS and the MMC error logger are built again, as in Sony's release;
- the device trees come from the firmware (see below).

### Build integration

`BoardConfig.mk` uses Lineage's standard Kleaf integration, set up like
LineageOS' SM8850 OnePlus tree:

```make
TARGET_KERNEL_PLATFORM_TARGET := canoe_perf
TARGET_KERNEL_SOURCE := vendor/sony/sm8850
TARGET_KERNEL_UNSAFE_DDK_HEADERS := true
TARGET_KERNEL_VERSION := 6.12
TARGET_KERNEL_BAZEL_FLAGS := --define=CONFIG_WONDER_SUPPORT=y
```

`kernel.mk` runs `//vendor/sony/sm8850:canoe_perf_dist`, and
`generated_kernel_includes` runs `//vendor/sony/sm8850:canoe_perf_uapi_headers_dist`
for the UAPI headers that `hardware/qcom-caf` builds against. A prebuilt
kernel is not an option for that reason. The Bazel flag makes qcacld-3.0
build the wondertap interface that `wonder.ko` needs, as stock does.

### Device trees

Sony's source release has the SoC and reference board device trees, but none
of the techpack device trees (display panels, cameras, audio, WLAN, ...). The
firmware's overlays merge those into Qualcomm's board overlays, and that is
where Sony's hardware is described. So `sm8850-devicetrees/pdx267/` holds the
20 device trees of `vendor_boot.img` and the 73 overlays of `dtbo.img` from
73.1.A.2.100, decompiled by its `extract.py` so that each one compiles back
to the same tree. The `canoe` platform target builds them into the dist's
`dtb.img` and `dtbo.img`, which `kernel.mk` puts into `vendor_boot` and
`dtbo` (`BOARD_INCLUDE_DTB_IN_BOOTIMG`, `BOARD_KERNEL_SEPARATED_DTBO`). After
a firmware update, regenerate them as described in that directory's README.

### What the kernel build was checked for

The three repositories were built in a LineageOS `kernel-6.12` workspace
(AOSP `build/kernel`, `common` android16-6.12 at 6.12.81). The Bazel
invocations were those of `kernel.mk`, including `--config=stamp`, the repo
manifest and `TARGET_KERNEL_BAZEL_FLAGS`, and of `generated_kernel_includes`
(own output root, no extra flags):

- `canoe_perf_dist` builds `Image`, `dtb.img`, `dtbo.img` and 528 modules,
  all with the same vermagic.
- All 418 modules of the stock `vendor_dlkm` and `vendor_boot` are built under
  the same names. Every entry of `modules.load` (302),
  `modules.load.vendor_boot` (117) and `modules.load.recovery` (319) has a
  module, and none of them is a GKI module.
- depmod resolves every symbol of the 528 modules against the built
  `System.map`.
- 417 of the 418 vendor modules have exactly the direct dependencies of their
  stock counterparts. `msm_drm` lacks stock's dependency on `fels`, because
  the display source in Sony's archive has no FELS hooks.
- `dtb.img` and `dtbo.img` hold the same 20 device trees and 73 overlays as
  the firmware: the same nodes, and the same bytes in every property.
  `dtbo.img` also has the stock page size. `extract.py compare` checks this.
- `canoe_perf_uapi_headers_dist` produces `kernel-uapi-headers.tar.gz` with
  1024 headers under `usr/include`. Its audio, display, IPA and SMMU-proxy
  headers are the same files that LineageOS' SM8850 platform ships, so
  `hardware/qcom-caf` finds the headers it expects.

The Android build runs the same targets, and the phone boots the result (see
[Status](#status)).

### Local manifest

This tree needs a lineage-24.0 checkout. SM8850 support (`device/qcom/sepolicy_vndr/sm8850`,
`hardware/qcom-caf/sm8850`) starts with 24.0, and lineage-23.2's `kernel.mk`
passes neither `TARGET_KERNEL_BAZEL_FLAGS` nor the unsafe DDK headers flag to
Kleaf.

Put this tree and the three kernel repositories in a local manifest, all on
branch `lineage-24.0`, as `.repo/local_manifests/pdx267.xml`:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<manifest>
  <remote name="pdx267" fetch="https://github.com/Rajala1404" />
  <project path="device/sony/pdx267"
           name="android_device_sony_pdx267" remote="pdx267" revision="lineage-24.0" />
  <project path="kernel/platform/kernel-6.12/vendor/sony/sm8850"
           name="android_kernel_sony_sm8850" remote="pdx267" revision="lineage-24.0" />
  <project path="kernel/platform/kernel-6.12/vendor/sony/sm8850-modules"
           name="android_kernel_sony_sm8850-modules" remote="pdx267" revision="lineage-24.0" />
  <project path="kernel/platform/kernel-6.12/vendor/sony/sm8850-devicetrees"
           name="android_kernel_sony_sm8850-devicetrees" remote="pdx267" revision="lineage-24.0" />
</manifest>
```

Both entries matter:

- `breakfast` fetches what `lineage.dependencies` lists (`hardware/sony` and
  the `kernel-6.12` snippet) only for a device tree that a local manifest lists
  as `android_device_*_pdx267`. A device tree that is only unpacked into
  `device/sony/pdx267` gets no dependencies.
- `kernel.mk` hands Kleaf only the repositories that repo knows about under
  `kernel/platform/kernel-6.12`, so the kernel repositories must be repo
  projects too, not plain clones.

The repositories can also stay on your machine. Put bare repositories into a
directory and use `fetch="file:///path/to/that/directory"` as the remote.

### Module lists

The module lists in this tree are the stock lists from 73.1.A.2.100, with one
addition. `modules.load.recovery` also lists `hdcp_qseecom_dlkm.ko`, which
`msm_drm` needs. Stock's vendor_boot ramdisk carries that module without
listing it. This build puts only listed modules into the ramdisk, so depmod
would fail without the entry.

| File | Source | Modules |
| --- | --- | --- |
| `modules.load` | `vendor_dlkm` | 302 |
| `modules.load.vendor_boot` | `vendor_boot` first stage | 117 |
| `modules.load.recovery` | recovery | 319 |
| `modules.blocklist` | `vendor_dlkm` and `vendor_boot`, where it is the same | 59 |
| `system_dlkm.modules.blocklist` | `vendor_dlkm` | 7 |

Stock `system_dlkm` ships 103 GKI modules and an empty `modules.load`. Those
modules are loaded only as dependencies of vendor modules. Lineage builds the
`system_dlkm` set from the kernel dist's `system_dlkm.modules.load`.

Where the dist differs from stock, the modules that get loaded stay the same:

- Its `system_dlkm.modules.load` has 80 of the 103 stock modules, plus 8 that
  the newer GKI builds as modules: `aes-neon-blk`, `efivarfs`, `pstore_blk`,
  `pstore_zone`, `snd-hda-codec-hdmi`, `snd-soc-audio-graph-card`,
  `snd-soc-simple-card-utils` and `xhci-pci-renesas`. No vendor module
  depends on those 8.
- The other 23 are `zram`, `zsmalloc` and 21 KUnit test modules. The msm
  tree rebuilds them, so `kernel.mk` installs them to `vendor_dlkm`. Stock
  has `zram` and `zsmalloc` in `vendor_dlkm` too, and `modules.load` loads
  them from there. No list loads the KUnit modules.
- `vendor_dlkm` also gets `gpi.ko`, which stock does not have. No list loads
  it.

## XperiaDisplay

Stock's DisplayBooster cannot run on LineageOS. It calls Sony's framework
(`DisplayManager.setConstantFrameRate()`), is signed with Sony's platform key
and needs other Sony apps. XperiaDisplay does the parts of it that LineageOS
allows. It runs in XperiaParts' SELinux domain and talks to Sony's display
HAL through the `vendor.semc.hardware.aidldisplay` library of
`hardware/sony`. Like DisplayBooster, it neither sets the HAL up nor
registers a callback; XperiaParts does both for Creator mode and forwards the
white balance to LiveDisplay. The HAL sends its sunlight tone mapping,
backlight boost and color matrix commands to the composer's post-processing
socket (`/dev/socket/pps`), which LineageOS' policy for it did not allow; the
tree adds stock's rule.

- Refresh rate: a minimum of 60 Hz for each user who has none (stock: 30 Hz).
  Its page, Settings > Display > Image quality settings, has High refresh rate
  and Minimum refresh rate, as LineageOS' Settings shows neither here.
- Sunlight: passes the HAL the ambient light (Sony's combined light sensor,
  filtered as `/vendor/etc/adaptive_color_config.xml` says), whether
  auto-brightness is on and Android's high brightness state. The HAL uses them
  for tone mapping in sunlight and its backlight boost. Off in battery saver,
  as on stock in STAMINA mode.
- Real-time HDR drive (the HAL's dynamic tone mapping): on by default, as on
  stock, with a switch. It stays on in battery saver.
- Adaptive color: its switch is shown off and disabled, and the HAL is told
  to keep it off. The HAL does not apply the color matrix it computes, but
  hands it, like the white balance matrix, to a registered callback. On
  stock, Sony's system server registers it and sends both matrices to Sony's
  SurfaceFlinger (binder transaction 30001). LineageOS' SurfaceFlinger has no
  such transaction, its other color matrix levels can only be set inside
  system server, and LiveDisplay only takes RGB gains, which `hardware/sony`'s
  LiveDisplay HAL does not implement. XperiaParts registers a callback only
  while Creator mode is on, for the white balance. Turned on, adaptive color
  changed nothing, and the HAL logged
  `update_color_matrix_acm: registerCallback failed`.
  `DisplayBooster.ADAPTIVE_COLOR_AVAILABLE` turns it back on.
- Auto creator mode: Creator mode while one of Sony's camera apps is in
  front, then the color mode from before. If Creator mode was on before, it
  stays on.
- After three hours of manual brightness at or above Sony's normal maximum
  (0.5333), the screen is dimmed until it is touched, as DisplayBooster's
  DeboostController does.

The page uses Sony's names and descriptions from stock's color gamut settings,
with Sony's translations, and LineageOS Settings' translations of Minimum
refresh rate. While XperiaParts' Creator mode is on, auto creator mode shows
Sony's note that Creator mode disables it.

XperiaParts' Creator mode sets LineageOS' Natural color mode, again at every
boot while it is on, and Standard mode sets Adaptive. The Colors page lists
Natural, Boosted and Adaptive; the vendor modes 256 to 265 that stock also
declares are only used by DisplayBooster and have no names in LineageOS.

Not possible without Sony's framework or apps: Game enhancer's refresh rate
requests and frame skipping, STAMINA's own refresh rate levels, X-Reality for
mobile (Sony's SWIQI service), auto Creator mode for apps chosen in Sony's
settings, and the VR headset and DisplayPort modes (Sony's
`IFramerateController`, which LineageOS does not define).

## Sound settings

Sony's audio settings app (SoundEnhancement) adds its pages to Settings >
Sound itself, as `MANUFACTURER_APPLICATION_SETTING` entries, which LineageOS'
Settings also loads: Playback quality (Dolby Sound, DSEE Ultimate, 360 Upmix)
and Recording quality, with Sony's own translations. Which pages it shows
depends on `ro.vendor.audio.setting_ui_version`, 3 as on stock, and on Dolby
being present. The property is labeled so that platform apps can read it but
the audio HAL cannot, as on stock.

On stock, these pages sit under a Quality header that Sony's Settings
extension (SemcSettings) adds. XperiaAudio adds the same header in the same
way, at the top of the page: an entry without a target, which Settings shows
as a category. It uses Sony's name and translations. LineageOS' AudioFX is
left out (`TARGET_EXCLUDES_AUDIOFX`), as Sony's and Dolby's effects take its
place.

The apps are signed with the LineageOS platform key, as stock signs them with
its own.
SoundEnhancement reports usage through Sony's IDD library; as for the camera
app, `hardware/sony`'s dummy library takes its place, so nothing is collected.

## Extracting proprietary files

```sh
cd device/sony/pdx267
./extract-files.py /path/to/ota.full-73.1.A.2.100.zip
```

The list was generated against 73.1.A.2.100 and pins nothing. It holds 2822
entries. `extract-files.py` also copies the firmware images that
`proprietary-firmware.txt` lists (see [Firmware](#firmware)). It patches three
of Sony's Java files and Qualcomm's CneApp (`blob-patches/`) with apktool and
temporary git commits, so git needs a `user.name` and `user.email`.

These parts run as stock blobs:

- the Sony camera stack, using the `vendor.somc.hardware.camera.provider` HAL;
- the Sony camera app (`SomcCameraApp-Chikugo`, with `CameraCommon`,
  `CameraPanorama-Chikugo` and their permission packages). It replaces
  Aperture (`PRODUCT_NO_CAMERA`). Its two stock "soft skin off" overlays are
  rebuilt from source as `SomcCameraAppResTarget_Product`;
- Sony's camera extension library (`com.sonymobile.camera.extensions_impl`).
  Other camera apps can use Sony's Night mode through it, by way of CameraX or
  Camera2 extensions. It offers no other mode.
  `blob-patches/CameraExtensions.patch` corrects three mistakes in it, without
  which the app only gets one unprocessed frame. Its JPEG encoder
  (`libencoderjpeg_jni`) is built from source;
- the CS40L26 vibrator HAL. As on stock, Settings offers three intensity
  levels, so it shows sliders instead of switches (`SettingsResTarget_Product`);
- the RBS fingerprint HAL;
- display: the QTI display HAL (composer, allocator, mapper, SDM core) and
  the Sony display HAL. The qcom-caf sm8850 SDM core is newer than this
  Android 16 vendor partition, and the stock `libsdm-color` crashes in it;
- Trim Area (`tad`, `miscta`, `taimport`);
- `charge_service` and `BatteryFirstUsageChecker` (battery cycle count,
  learned capacity and first use date);
- VPP (`vppservice`, with Sony's video effect HAL);
- secd and SPC;
- KeyMint: the TEE KeyMint and the SPU StrongBox KeyMint;
- audio, all of the vendor stack: the HAL service with its core, effect and
  sound trigger HALs, PAL with its devices, sessions and streams, AGM and its
  plugins, the graph services (ACDB, GSL, GPR), the effects (AOSP's,
  Qualcomm's, Sony's and Dolby's), the sound trigger plugins and the DSP RPC
  daemon. The HAL libraries that LineageOS' SM8850 trees also take from stock
  have `DISABLE_DEPS`, as there. `libar-pal`, `libaudioplatformconverter.qti`
  and the effects that replace a source module have it too, so that their
  Android 16 AIDL versions do not reach the source modules, which Soong still
  evaluates: a replaced module depends on its replacement. Stock's builds of
  `libaudio_aidl_conversion_common_ndk` and `libaudioaidlcommon`, renamed
  `-v36`, keep the effects on the AIDL types they were compiled against;
- Dolby: DMS, the Dolby Codec2 store (AC-4 and Dolby Digital Plus), daxService
  and DolbySound;
- 360 Reality Audio: ThreeSixtyRASystem, ThreeSixtyRASettings and the Sony
  Codec2 store (MPEG-H). The Dolby and MPEG-H decoders keep stock's
  `libcodec2_soft_common` and `libsfplugin_ccodec_utils`, renamed `-v36`,
  whose classes they derive from;
- Sony's sound settings: SoundEnhancement, DseeService, ExtendedAudioService
  and AudioModeProvider, and the library and networks of DSEE Ultimate, which
  are in the system and product partitions on stock;
- the QTI RIL, IMS, satellite service (NtnSatApp), transmit power service
  (TxPwrAdmin), GNSS, sensors, Codec2 and WFD.

Where a stock library has the same name as a source module, the stock library
replaces it. Soong still writes install rules for the init scripts and VINTF
fragments that such source modules declare, so the stock copies of these
files keep their contents under a `-stock` name.

These parts are built from source:

- audio: the Bluetooth audio provider, the HAL adapter extension
  (`qtiaudiohalvendorextn`) and the AOSP libraries the stock HAL links, such
  as tinyalsa;
- health, power, thermal, USB, boot control and memtrack;
- NFC (`android.hardware.nfc2-service.nxp`);
- Lineage health (charging control through `battchg_ext`);
- Battery Share: a PowerShare HAL in this tree (`powershare`). LineageOS' Quick
  Settings tile for it, Wireless PowerShare, has to be added to the panel first;
- touch: high polling rate through `lxs_ts_input/frame_rate_np`;
- a shim for stock's display HAL, in this tree (`composer-shim`), for the video
  colors;
- two adapters for aptX Adaptive and Lossless, in this tree (`bluetooth`);
- LiveDisplay: sunlight enhancement through `dsi_panel_driver/hbm_mode`;
- XperiaDisplay, in this tree (see [XperiaDisplay](#xperiadisplay));
- XperiaAudio, in this tree (see [Sound settings](#sound-settings)).

## Firmware

`proprietary-firmware.txt` lists the 38 partitions that stock's OTA writes
besides the 15 that LineageOS builds: the boot chain (`xbl`, `xbl_config`,
`abl`, `uefi`), TrustZone and its apps, the AOP, CPUCP, SoCCP, PDP and TME
firmware, the modem, the DSPs, Bluetooth and the VM images (`vm-bootsys`).
`extract-files.py` copies them unchanged from the OTA to
`vendor/sony/pdx267/radio`. The build stops if an image's SHA-1 differs from
the one recorded at extraction, and adds the partitions to
`AB_OTA_PARTITIONS`. So, as with stock's OTA, an OTA writes them to the slot
it installs to; without them, that slot keeps whatever firmware it had.
Flashing partitions with fastboot does not touch them.

The firmware and the vendor blobs come from the same OTA: to move to a newer
stock version, extract everything from that version's OTA. Never extract from
an OTA older than the firmware on the phone: older bootloader and TrustZone
images can fail Qualcomm's rollback protection. Recovery only checks that an
OTA names its `ro.product.device`, `XQ-GE` (`TARGET_OTA_ASSERT_DEVICE`), which
every XQ-GE variant reports, so extract from your own variant's OTA.

These parts follow the extracted version by themselves: the security patch
levels of the boot and vendor images, the versions of Dolby, the perf HAL and
Sony's sound settings, the dEQP levels of the GPU driver, and the configs that
stock's audio libraries read. `extract-files.py` writes the values to the
generated makefiles. It takes them from stock's `build.prop` files and, for
`boot`, from the AVB properties of stock's boot image.

The patch levels of the images are independent of each other, even while stock
has the same date in all of them. `boot` and `vendor` get the level of the same
image on stock. `init_boot` gets LineageOS' own level, because it belongs to
the system. The build stops if the level of `boot` or `vendor` is missing: the
TEE ties the keys of the encrypted data to them.

The extraction stops if the stock OTA writes a partition that is neither in
`AB_OTA_PARTITIONS` in `BoardConfig.mk` nor in `proprietary-firmware.txt`.
LineageOS' OTAs would leave it out, and the new slot would boot with a mix of
old and new firmware. Before adding such a partition to the list, make sure
that the boot control HAL switches it and that `update_engine` may write it
(both described below).

These parts were made for 73.1.A.2.100 by hand and need a look for a newer
version: the module lists, which have to match the kernel, the device trees
(see [Device trees](#device-trees)), `vintf/manifest_canoe.xml`, the init
scripts, the properties, the overlays, and the fixups and patches that
`extract-files.py` applies.

Before installing an OTA for the first time, compare the firmware the phone
runs with the OTA's. From the top of the source tree, in bash, with avbroot,
on a userdebug build:

```sh
OTA=out/target/product/pdx267/lineage_pdx267-ota.zip
FW=$(grep -o '^[^#;]*\.img' device/sony/pdx267/proprietary-firmware.txt | sed 's/\.img$//')

# 53 partitions: the 38 firmware partitions and the 15 LineageOS builds
avbroot ota list --input "$OTA" | wc -l

avbroot ota extract --input "$OTA" --directory fwcheck/ota \
    $(for p in $FW; do echo --partition $p; done)

# The same number of bytes from the slot the phone runs; an OTA writes no more
adb root && adb wait-for-device
slot=$(adb shell getprop ro.boot.slot_suffix | tr -d '\r')
mkdir -p fwcheck/phone$slot
for p in $FW; do
    n=$(wc -c < fwcheck/ota/$p.img)
    adb exec-out "head -c $n /dev/block/bootdevice/by-name/$p$slot" \
        > fwcheck/phone$slot/$p.img
done

for p in $FW; do
    cmp -s fwcheck/ota/$p.img fwcheck/phone$slot/$p.img \
        && echo "same      $p" || echo "DIFFERENT $p"
done
```

Install the OTA only if all 38 lines say `same`. Run the loops again with the
other slot's suffix to see what that slot holds.

`update_engine` writes the partitions under the policy of the build that runs
it, so that build has to label all 38 as writable: from the Android system for
the Updater, from recovery for a sideload. Stock labels `tzxflattest` and
`pvmfw_signed` in its ODM policy, which this tree does not ship; the tree
labels them itself since `1fdf92d`. An OTA from an older build stops at
`tzxflattest`, before it switches slots.

At the end, the boot control HAL switches slots. Every partition in the boot
LUNs (`sdb` for slot a, `sdc` for slot b), such as `xbl` and the TME images,
switches with the boot LUN, whatever its name. Outside them, the bootloaders
load each image from the partition that carries its type GUID, and the HAL
moves the GUIDs of the partitions on its list to the new slot. The list of
LineageOS' QTI `bootctrl` lacks `tzxflattest` (on `sda`), which stock's has. So
`bootctrl/` builds LineageOS' HAL with that name added, for Android and for
recovery. Names that LineageOS adds later are picked up, or the build stops
with a message, also if LineageOS adds `tzxflattest` itself.

The HAL that does the switch is the one of the running system, or of the
recovery for a sideload. The OTA that brings this HAL is therefore still
switched by LineageOS' own, and `tzxflattest` follows from the next OTA on.
That does no harm while the OTAs carry the firmware the phone runs, because
both slots then hold the same images. Before installing an OTA with newer
firmware, check that it works. The command only reads the partition table.
After that next OTA, `tzxflattest` and `vbmeta_system` must both be active in
the slot the phone runs. Before it, the check proves nothing: a mark that stayed
behind is on the right slot every other time. The result only counts for the way
the OTA was installed. On the test phone it was right twice in a row with the
Updater; a sideload has not been checked. So install the OTA with newer firmware
with the Updater, or check a sideload with the same firmware first:

```sh
adb root && adb wait-for-device
adb shell getprop ro.boot.slot_suffix
adb exec-out 'dd if=/dev/block/sda bs=4096 count=6 2>/dev/null' | python3 -c '
import sys
d = sys.stdin.buffer.read()
for i in range(8192, len(d) - 127, 128):
    n = d[i+56:i+128].decode("utf-16le").rstrip("\0")
    if n[:-2] in ("tzxflattest", "vbmeta_system"): print(n, "active" if d[i+54] & 4 else "-")'
```

On the test phone, stock's OTA does not write five of the A/B partitions:
`imagefv`, `multiimgqti`, `pvmfw_signed`, `qtvm_dtbo` and `qweslicstore`.
Stock's HAL switches them all, LineageOS' all but `pvmfw_signed` and
`qtvm_dtbo`. `multiimgqti`, `pvmfw_signed` and `qtvm_dtbo` match on both slots.
`imagefv_b` is empty, and it is not a second copy of ImageFv. `imagefv_a`, a
Sony-signed image, holds nine bitmaps for UEFI's charging and thermal screens.
Of UEFI's 200 modules only DisplayDxe uses them: it mounts ImageFv only if
`EnableDisplayImageFv` is 1, which `xbl_config` sets to 0, and only logs a
failed mount. DisplayDxe also writes its own debug files, such as
`display_regs.txt`, to the partition named `imagefv_b`, so nothing should be
copied there. Before the first OTA, slot b's partitions had never been marked as
booted successfully, so slot b was most likely as it left the factory, which is
also how stock's first OTA finds it; the phone booted from it with `imagefv_b`
empty. `qweslicstore` holds data that TrustZone's licence service writes, so the
slots drift apart; no bootloader loads it.

## Building

Extract the proprietary files first. `breakfast` reads the makefiles under
`vendor/sony/pdx267` and fails without them.

```sh
source build/envsetup.sh
breakfast pdx267
brunch pdx267
```

The first `breakfast` also syncs `hardware/sony` and the `kernel-6.12`
snippet from `lineage.dependencies`. It does this only after the product and
board config load, because this device is not in LineageOS's device list. To
sync them without `breakfast`, run this from the top of the tree:

```sh
vendor/lineage/build/tools/roomservice.py lineage_pdx267 true
```

`brunch` builds the kernel with Kleaf as part of the Android build.

## Notes

- AVB uses the stock chain layout. `boot` is chained at rollback index
  location 3, `recovery` at 1 and `vbmeta_system` at 2. `vbmeta_system` covers
  `init_boot`, `pvmfw`, `product`, `system` and `system_ext`. As on stock, the
  rollback indexes are the security patch date. `vbmeta` and the chained
  images are signed with the build's `AVB_CUSTOM_KEY_PATH`, or with AOSP's
  public test key if it is not set. Unless `WITH_AVB` is `true`, `vbmeta`
  has the flags set that turn verification off; a locked bootloader needs
  both a custom key and `WITH_AVB`.
- A factory reset from the settings switches "OEM unlocking" in the developer
  options off, because Android then clears the `frp` partition. Turn it on again
  right after the reset. A locked bootloader cannot be unlocked without it, and
  unlocking is the last resort if the phone no longer starts.
- On the test phone, the TEE gets no attestation keys and Widevine L1 cannot be
  provisioned, with the bootloader unlocked or locked with a custom key.
  KeyMint fails to create the request for the keys, which come from Google's
  server (`RpcGenerateCertificateV2Request failed`), and Widevine reports
  `ERROR_DRM_GENERIC_OEM`. The cause is not known, nor whether stock has the
  same problem once the bootloader has been unlocked. StrongBox does get its
  keys, and its attestation works. Apps that need TEE attestation or Widevine
  L1 may refuse to run, or play videos in SD only.
- Super is 24696061952 bytes, group `somc_dynamic_partitions`. Virtual A/B
  uses lz4 compression and COW version 3, as stock does.
- WLAN: `init.qcom.early_boot.sh` writes
  `/mnt/vendor/persist/wifi/peach_v2/WCNSS_qcom_cfg.ini` from
  `/vendor/etc/wifi/peach_v2`. `/vendor/firmware/wlan/qca_cld/peach_v2` links
  to that file.
- USB uses Sony's VID `0FCE` and its compositions, including NCM. They are
  installed as `/odm/etc/usb_compositions.conf`. The QTI gadget HAL reads that
  file after QTI's `/vendor` copy, so Sony's entries win.
- Product names: as on stock, the partitions other than system carry Sony's
  platform names (device `pdx267`, model `Pdx267`, name `pdx267`). The product
  partition, which init loads last, sets the names users and apps see
  (`XQ-GE`, `XQ-GE54`, `XQ-GE54_EEA`). As on stock, it leaves out the name of
  `system_ext` and all names of `vendor_dlkm`, which Dolby's effects check.
  `ro.product.product.*` keeps the platform names, because the build does not
  let a partition set its own names twice.
- Sample rates: as on stock, `ro.mediacodec.max_sample_rate` lets audio
  decoders report sample rates up to 2.8224 MHz (DSD64) instead of Android's
  192 kHz. The QTI DSD decoder's codec config allows up to 22.5792 MHz.
- Trim Area: this phone has no MiscTA units for the speaker amplifier
  calibration (4700 to 4714), the vibrator calibration (4730) or two camera
  values (2581 and 4892), so their reads fail with `error 5`. `tad` answers 5
  for a unit it does not have: Sony's `wait4tad` probes it with such a unit
  and accepts 5. The reads fail the same way when the HALs are restarted after
  boot, and other units (2804, 2805, 10030) read and write normally. All the
  Trim Area parts here are stock's, so stock reads the same.
