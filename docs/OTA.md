# Firmware update over the air (OTA)

The device boots through MCUboot and updates itself from LLSS. This page is
the operating manual: how it works, how to ship a release, how to pull one
back, and what changes for bench debugging.

## How it works

```
LLSS                                   device (llss thread, between polls)
----                                   -----------------------------------
GET /devices/{id}/firmware?current=X   check (boot, then every 6 h)
  -> {update, version, size, sha256}
GET .../firmware/{v}/data?offset&length download into slot1, 16 KiB a request,
                                       ~2 s per loop iteration (UI stays live)
                                       verify SHA-256 of slot1
                                       wait for 01:00-05:00 local, USB power,
                                       2 min without a button
                                       boot_request_upgrade(TEST)
                                       "Atualizando dispositivo..." -> reboot
                          MCUboot      checks the signature, swaps slot1<->slot0
                                       new image boots unconfirmed
GET .../firmware?current=NEW           up 2 min + one successful check
                                       -> boot_write_img_confirmed()
```

If the new image resets for any reason before it confirms (crash, assert,
power cut), MCUboot swaps the old one back. The old image notices that the
version it asked for is not the one running, and reports
`?reverted=NEW` on its next check. LLSS then never offers that version to that
device again, until an admin clears it.

Rules the code keeps (`src/llss_ota.c`):

1. **No download while unconfirmed.** After a test swap, slot1 holds the
   previous image, which is the rollback target.
2. **One version string.** LLSS sees `APP_VERSION_STRING`, built from
   `VERSION`, which is also what imgtool writes into the image header. LLSS
   refuses images whose header has a build number, because the device does
   not report it.
3. **The network being down never causes a reboot.** An unconfirmed image
   with no network just keeps running.
4. **At most 2 test boots per version** (`CONFIG_LLSS_OTA_MAX_ATTEMPTS`),
   whatever the server says.

Downloads run at any hour, but only start on external power. Only the reboot
waits for the nightly window (`CONFIG_LLSS_OTA_WINDOW_*`), and it also needs
external power (`llss_ota_power_ok()` = `SYS_FLAG_EXT_POWER`, see
POWER.md).

slot1 is marked for the test boot only at that reboot, never at the end of
the download. A device that reboots for another reason in between (power
cut, crash, a USB reflash on the bench) boots its old image, and the next
check downloads the update again. Until 0.3.1 the mark was set right after
the download: such a reboot installed the update at once, outside the
window, and a USB reflash in that state looked like a rollback (reported to
LLSS, which then blocked that version for the device).

## What protects the data

The flash table in `boards/custom/eink_llss_esp32/eink_llss_esp32-partitions.dtsi`
puts `storage_partition` (NVS: device credentials, WiFi, TLS cache, alarm) at
0xF00000, outside both slots. MCUboot only ever writes slot0 and slot1, so an
update cannot touch it.

**That table is frozen once units ship.** MCUboot and the table are fixed at
the factory, and an OTA image cannot change them. Read the file header before
editing it.

## Shipping a release

1. Bump `VERSION`. Use `PATCHLEVEL`/`VERSION_MINOR`, never `VERSION_TWEAK`.
2. **Pristine** build. The image version is a Kconfig default captured at
   configure time:
   `rm -rf build && bash /workspace/scripts/zephyr-project.sh build`
3. Optional: test it on a bench unit first (see below).
4. Upload `build/hello_eink/zephyr/zephyr.signed.bin` (not `zephyr.bin`):
   ```
   curl -u moritz -F channel=beta -F file=@zephyr.signed.bin \
        https://eink.tutu.eng.br/api/admin/firmware
   ```
   LLSS reads the version from the header, refuses an unsigned image or a
   duplicate version, and stores the image.
5. Roll it out by channel. Devices have `update_channel` set to `stable`,
   `beta` or `none`. A `beta` device takes the newest active beta or stable
   release; a `stable` device takes only stable releases. Promote a release
   with:
   `PATCH /api/admin/firmware/{version} {"channel": "stable"}`.

New devices register as `stable`. Devices that existed before OTA were
migrated to `none` (bench units) and have to be opted in:
`POST /api/admin/devices/{id}/update-channel {"channel": "beta"}`.

## Pulling a bad release

`PATCH /api/admin/firmware/{version} {"is_active": false}`. Devices stop being
offered it, and their next check offers the previous active release. Devices
already running the bad version get that older version as an ordinary update,
so a rollback is just another OTA. Downloads of an inactive release return
404, and devices abort any download in progress.

Devices that reverted out of a version show it in `ota_reverted_version`
(`GET /api/admin/devices/{id}`). Clear it with
`POST /api/admin/devices/{id}/clear-ota-revert`.

## The signing key

`keys/mcuboot-ecdsa-p256.pem` is not in git. The backup is Guilherme's personal
KeePass, entry **"Key firmware LLSS"**. On a new machine, restore it from
there and never generate a new one (see `keys/README.md`). Without this key,
no shipped unit can be updated again. Anyone who has it can sign firmware the
units will boot.

## Bench / debugging changes

- `zephyr-project.sh flash` writes MCUboot plus the signed app at slot0, and
  erases both slots' MCUboot trailers. A USB-flashed image is therefore never
  swapped out or reverted by leftover OTA state. Never write this project at
  0x0 by hand.
- OpenOCD `appimage_offset` is 0x20000, and `reset halt` stops in MCUboot
  first. After an OTA, slot0 holds the OTA image: debug with *that* build's ELF.
- Put bench units on `update_channel=none`, or LLSS will "update" your
  USB-flashed build.
- `ota-test.conf` shrinks every wait (60 s checks, any hour, 45 s confirm) for
  testing a full cycle on the bench:
  `west build --sysbuild -d build-ota -b eink_llss_esp32/esp32s3/procpu . -- -DBOARD_ROOT=$PWD "-DEXTRA_CONF_FILE=debug.conf;ota-test.conf"`
- MCUboot logs on the console (`I: Swap type: test`, `I: Image version`).
  It is the first place to look when a unit didn't come back.

## Server side

LLSS owns releases, channels and revert tracking. Its docs are the
reference for operating OTA:

- `eink_llss/docs/firmware-ota.md`: admin API, channels, runbooks (ship,
  pull, revert), troubleshooting;
- `eink_llss/docs/deployment.md`: deploying LLSS itself (migrate before
  switching, pinned dependencies, the firmware volume, backups).

## On-screen message

Right before the install reboot, the device shows the server-status screen
with the title **"Atualizando dispositivo. Aguarde e não desconecte do
carregador..."** and `Firmware <version>` as the body. E-paper keeps that
image on screen through the swap. The title is used for the message because
its font (`chicago_18`) has the accented glyphs; the body font (`geneva_14`)
has none, so keep the body ASCII.

## Verified on hardware (2026-12-08, production LLSS)

Bench board `dev_7380c1e5ca58`, images built with `ota-test.conf`:

- 0.2.0 → 0.2.1: download in about 1.5 min, SHA-256 OK, test swap, confirmed
  at 47 s;
- 0.2.1 → 0.2.2, then a hard reset during the test boot: MCUboot reverted to
  0.2.1, the firmware reported `reverted=0.2.2`, and LLSS blocked it;
- credentials, WiFi and settings survived every swap.

Not yet exercised: the real 01:00–05:00 window and the 2-attempt cap.

## Migrating a unit from the pre-MCUboot layout (USB, one time)

Units flashed before OTA boot the app straight from 0x0 and keep their
settings (device credentials, WiFi) in a 192 KiB NVS partition at
**0x3B0000**. The MCUboot layout keeps settings at **0xF00000**. NVS is
position-independent, so copying the old partition across keeps the unit's
identity: no re-registration, no re-authorization in LLSS, and no WiFi
re-provisioning.

```bash
E="esptool --port /dev/ttyACM0 --chip esp32s3 --baud 921600"
$E flash-id                                   # must say 16MB
$E read-flash 0 0x400000 backup_4MB.bin       # keep it; holds WiFi password + device secret
dd if=backup_4MB.bin of=old_storage.bin bs=4096 skip=$((0x3b0000/4096)) count=48
grep -c dev_ old_storage.bin                  # the device_id must be in there
$E erase-flash
$E write-flash -u --flash-size detect 0x0 mcuboot.bin \
    0x20000 zephyr.signed.bin 0xF00000 old_storage.bin
```

`mcuboot.bin` is `build/mcuboot/zephyr/zephyr.bin`, and `zephyr.signed.bin`
is `build/hello_eink/zephyr/zephyr.signed.bin`. On the boot log, check for
`I: Image version: v…`, then
`LLSS storage loaded from NVS. device_id=dev_…`, then `Token refreshed`.
Store the backup with mode 600.

Done for the main board (2026-12-08, 0.1.0) and Kit2 on pcut
(`dev_b3fa62b2e213`, 2026-12-08, 0.3.0). Kit2's first boot after the
migration missed its WiFi once and fell into the provisioning AP; the next
boot connected normally.

That was the old WiFi boot fallback: one failed association put the device
in setup mode for good. Fixed in 0.3.1: the device keeps retrying and opens
setup mode only after 15 minutes, then keeps checking. See `docs/WIFI.md`.
