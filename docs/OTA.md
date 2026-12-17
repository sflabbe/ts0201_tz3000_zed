# OTA - native update, Tuya migration and rollback (F08.0)

Audit only. No image was generated, packaged, uploaded or installed, and no
firmware version was changed.

## Two images, one payload

Board `0x15` produces two OTA files per build (`makefile:215-218`), and they are
not interchangeable:

| Family | Manufacturer | Image type | File version | Purpose |
|---|---|---|---|---|
| **Native update** | `0x6565` (`SLACKY_MANUF_CODE`) | `0x0215` | `0x10103001` = `FILE_VERSION` | the only image a node already running this firmware accepts |
| **Tuya migration** | `0x1141` (`TELINK_MANUF_CODE`, Tuya) | `0xD3A3` | `0x1111114b`, forced | exists so the *factory* Tuya firmware accepts the first conversion; not a valid subsequent update |

- `IMAGE_TYPE = (CHIP_TYPE << 8) | IMAGE_TYPE_APP` with `CHIP_TYPE = 0x02` and
  `IMAGE_TYPE_APP = BOARD | (IMAGE_TYPE_BOOT_FLAG << 7) = 0x15`
  (`src/common/comm_cfg.h:75-83`, `version_cfg.h:112-122`), hence `0x0215`.
- `FILE_VERSION = (APP_RELEASE << 24) | (APP_BUILD << 16) | (STACK_RELEASE << 8) | STACK_BUILD`,
  currently `0x10 / 0x10 / 0x30 / 0x01` = v1.0.10 = `0x10103001`.
- Both files for v1.0.10 are 154,546 bytes and carry the same 154,484-byte
  payload: only the three header fields differ (`docs/BASELINE.md`).
- The firmware advertises the native identity at runtime:
  `app_otaInfo = { FILE_VERSION, IMAGE_TYPE, MANUFACTURER_CODE_TELINK }`
  (`src/app_main.c:28-31`), and `ota_init(OTA_TYPE_CLIENT, ...)` runs on endpoint 1
  (`src/app_main.c:163`), which is why the converter declares `ota: true`.

**Never serve the `0x1141`/`0xD3A3` image to a converted node.** Its forced
version `0x1111114b` and its Tuya identity target the factory stack only.

## Firmware image format - verified by parsing the published file

`bin/ts0201_tz3000_0x15_zed_last_version.bin` (154,484 bytes), the layout the
boot logic reads:

| Offset | Size | Value | Meaning |
|---|---|---|---|
| `0x00` | 2 | `58 80` | image CRC16 (not checked by this audit) |
| `0x02` | 4 | `0x10103001` | file version, little endian |
| `0x06` | 2 | `5d 02` | `OTA_MAGIC` written by `tl_check_fw.py` |
| `0x08` | 4 | `4b 4e 4c 54` (`TLNK`) | start-up flag, `FLASH_TLNK_FLAG_OFFSET = 8` |
| `0x12` | 2 | `0x6565` | manufacturer code |
| `0x14` | 2 | `0x0215` | image type |
| `0x18` | 4 | `154,484` | total length **including** the trailing CRC |
| `0x1C` | - | payload | |
| last 4 | 4 | `0xf63d9331` | CRC32 of everything before it, XOR `0xFFFFFFFF` - recomputed and matched |

The build patches this header after `objcopy`
(`makefile:212` calls `tools/tl_check_fw.py`), so the raw `.bin` is a complete
flash image for address `0x0`. `tools/tl_check_fw2.exe` is the same operation in
binary form.

## ZCL OTA container - verified by parsing the published `.zigbee`

`6565-0215-10103001-ts0201_tz3000_0x15_zed.zigbee`, 154,546 bytes:

| Field | Value |
|---|---|
| OTA upgrade file ID | `0x0BEEF11E` |
| Header version / length | `0x0100` / 56 |
| Extension header | 0 |
| Manufacturer / image type | `0x6565` / `0x0215` |
| File version / stack version | `0x10103001` / 2 |
| Header string | `Slacky-DIY OTA` |
| Total image size | 154,546 |
| Sub-element tag / length | 0 (upgrade image) / 154,484 |

`154,484 + 56 + 6 = 154,546`, and the file is exactly that: the container adds
headers, it never pads the payload. `tools/zigbee_ota.py` is what the makefile
uses; `tools/make_ota.py` is an equivalent variant; `tools/make_ota_tuya.py`
appends an extra binary ("appendix") and computes the CRC over the combined
image, which is the Tuya migration path.

## What the client accepts - verified in `tl_zigbee_sdk/zigbee/ota/ota.c`

1. **Identity.** A response is acted on only when manufacturer code and image
   type equal the compiled preamble (`:1383-1384`). Anything else is ignored
   silently.
2. **Version equality.** `fileVer == preamble.fileVer` returns immediately
   (`:1406`): the image is **silently ignored**, with no status and no error.
3. **Size.** `imageSize > FLASH_OTA_IMAGE_MAX_SIZE` (`0x34000` = 212,992 bytes)
   is refused (`:1410`).
4. **Downgrades.** A *lower* version is accepted. The only guard is ZCL WWAH's
   `disableOtaDowngrades`, and that block is compiled out: `ZCL_WWAH` is defined
   only when `ZCL_WWAH_SUPPORT` is set (`zcl_config.h:229-231`), and this project
   never sets it. So version ordering is enforced by the *coordinator*, not by
   the device.
5. **Validation and slot swap.** After download the image is checked (TLNK flag +
   CRC32 over `fw_size - 4` bytes, `ota_newImageValid()`), then
   `ota_mcuReboot()` writes the start flag of the new slot, clears the flag of the
   running slot, and resets (`:196-246`).
6. **Two slots.** `0x0` and `0x40000` alternate; the running image's flag is only
   cleared *after* the new one is valid, so an interrupted download or a failed
   validation leaves the node on the image it came from.
7. **MAC, calibration and NV are not in the OTA payload.** An OTA cannot damage
   the IEEE address or the factory trim; only a SWire erase can.

## Slots and module capacity

The module is a Tuya **ZTU** with **1 MiB** of flash (datasheet; see
`docs/HARDWARE.md`), while the firmware is compiled for `TLSR_8258_512K`. That
mismatch is harmless here and must **not** be "fixed" by switching the chip type:

| Item | Behaviour | Source |
|---|---|---|
| OTA target | `0x40000` on both layouts, unchanged | [SRC] `drv_nv.h` |
| OTA size limit | compile-time: `0x34000` (208 KB) in this build, `0x40000` (256 KB) with `TLSR_8258_1M` | [SRC] |
| NV base | compile-time: `0x34000` in this build, `0x80000` with `TLSR_8258_1M` | [SRC] |
| MAC / calibration | **runtime**, from the JEDEC MID: `0xFF000` / `0xFE000` on a 1 MiB part | [SRC] `drv_hw.c:92-126` |
| Running slot | `0x0` or `0x40000`, chosen by the `TLNK` flag; slot `0x0` wins when both are valid | [SRC] `ota.c:129-149` |

Consequences for this phase:

- **The published firmware is not required to sit at address 0.** A node that was
  updated by OTA runs from `0x40000`, and the image at `0x0` may be an older one
  or erased. Identify a slot by its `TLNK` flag and version, never by address,
  and dump both (`docs/HARDWARE.md` section 6).
- A 1 MiB part is read as 1 MiB, or the identity block at `0xFF000` is missed.
  The dump size comes from the JEDEC ID, not from the build.
- Switching the build to `TLSR_8258_1M` would make `internalFlashSizeCheck()`
  spin forever on a 512 KiB part. The current 512 KiB build runs on both; the
  cost is unused flash, not behaviour.

## Consequence for an experimental image

Because of rule 2, **an image built from this tree with the unchanged
`FILE_VERSION` cannot be installed over v1.0.10 by OTA at all.** It is not an
error the coordinator reports; the node simply never starts the download.

Two ways forward, both currently **not authorised**:

- bump `APP_BUILD` in `src/include/version_cfg.h` (a firmware version change), or
- keep the compiled version and pass a higher version to the packager
  (`tools/zigbee_ota.py -v 0x10104001 ...`).

The second one has a trap: the device compares against its *compiled* version
forever, so its own idea of the installed version does not change. That is
harmless for one experiment, but it must be written in the lab log, and it
interacts with rollback (below).

## Rollback to v1.0.10

Four paths, in decreasing order of reliability:

| # | Path | Works when | Limits |
|---|---|---|---|
| **R1** | **SWire restore** of the archived dump (`TlsrPgm.py we 0 dump.bin`, at the JEDEC-confirmed size) | the intended fallback for any state, **but unproven on this board until R4** | needs P2.4 (SWS, identified by continuity) and a working programmer; overwrites NV, so the node must be re-paired; the dump is **confidential** - it carries the network key, the IEEE address and the factory trim |
| R2 | OTA of a **rebuild of the v1.0.10 tree repackaged with a higher version** (`zigbee_ota.py -v 0x7f000001`) | an experimental image is installed and the coordinator serves the file | the device then advertises its compiled `0x10103001`, not `0x7f000001`; must be recorded |
| R3 | OTA of the **published** `0x6565-0215-10103001` image | the installed firmware was compiled with a *higher* version (so `0x10103001` is lower and a downgrade) | refused while the experimental build kept version `0x10103001` (rule 2); Z2M must actually serve a lower version |
| R4 | OTA of the `0x1141`/`0xD3A3` migration image | never on a converted node | wrong identity; it exists only for the factory firmware |

**Verified**: R3's first limit is arithmetic, not opinion - the v1.0.10 image and
an unbumped experimental image both carry `0x10103001`, and equality is skipped.

**Assumed, needs the bench**: whether Zigbee2MQTT serves a file that is not
newer than the installed version when it is supplied as a local file. The
documented rule is that Z2M requests the device's manufacturer code, image type
and installed version before serving, and that downgrades use a separate index;
what happens with a directly supplied local file is not verifiable here. Treat
R2 as the primary OTA rollback and R1 as the last resort - it is the only path
that works from a dead node, but it is **not** claimed to work on this board
until R4 passes.

Rolling back also reverses the F06 percentage scale: the reported percentage
rises by up to 11.5 points at the same voltage (`docs/BATTERY_ESTIMATION.md`
section 9.2). Record it in the lab log, and do not compare the two eras on one
graph.

**Why the node must re-pair after conversion** - an inference, not a
measurement. The factory firmware targets a 1 MiB map with NV at `0x80000`; this
build places NV at `0x34000` and finds it empty, so the node comes up factory-new
and the coordinator has to admit it again. The factory NV at `0x80000` is not
read or erased by this build, but it is also not migrated. Treat it as dead data:
do not "repair" a converted node by copying old NV.

## Delivering a local image through Zigbee2MQTT

Documented upstream, not exercised here:

- Z2M requests manufacturer code, image type and installed version from the
  device, then serves a matching image; custom images can be supplied **as a
  local file or through a custom index** (absolute or relative local path, or a
  URL), and `config/zigbee2mqtt/ota` is the documented folder.
- Chunk size defaults to 50 bytes (minimum 10, maximum 100). A 154 KB image is
  therefore about 3,000 blocks; the radio session is long, and the node must stay
  awake for it.
- The repository's own procedure (`README.md`, "How to update") uses the
  windfront device page, *Firmware version* -> cloud icon -> *Custom firmware* ->
  file, then a button press to wake the node.

The open question is the one above: whether that path serves a file whose version
is not newer than the installed one. The bench check is one `ota_update` request
with the coordinator log open, before any experimental image is considered.

## What F08.0 did not do

- no experimental image was built or packaged;
- no version field was changed;
- nothing was uploaded to a coordinator, flashed or installed;
- the published `bin/` artifacts were not touched.
