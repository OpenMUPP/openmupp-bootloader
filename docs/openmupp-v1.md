# OpenMUPP v1 (CH32V307)

This document describes the DFU bootloader of the OpenMUPP v1 probe.
The [README](../README.md#build-the-bootloader) tells how to build it.

## Write the application

The bootloader is a USB DFU 1.1 device. Use `dfu-util`:

```sh
dfu-util -d 1209:0001 -D openmupp-app-8k.bin
```

- USB ID: `1209:0001`, product "OpenMUPP Bootloader". The serial number
  is the chip UID, as in the firmware.
- One alternate setting, "Application". Block n is at
  `0x08002000 + n x 1024`. The host cannot select an address, so it
  cannot write the bootloader area or the settings page of the firmware.
- Before the first erase, the bootloader checks the image header in
  block 0 (no CRC). With a header that is not valid, it reports
  `errTARGET`, erases nothing and stays in DFU mode. The old application
  stays in the flash. For example, it refuses an image for the
  STM32F1 or an image without a header (`standalone`).
- After a download, the bootloader checks the image header and the CRC.
  With a valid image, it starts the application. With an image that is
  not valid, it reports `errVERIFY` and stays in DFU mode.
- `dfu-util -U` reads the application area.
- USBHS runs at full speed. The bootloader polls EP0. It has no other
  endpoint and no interrupt.
- Windows binds WinUSB through MS OS 2.0 descriptors.
- The bootloader erases 4 KB sectors. Each sector erase takes about
  9 ms (8.64 ms, measured on OpenMUPP v1).

On Linux, the user needs access to the device, for example with this
udev rule:

```text
SUBSYSTEM=="usb", ATTRS{idVendor}=="1209", ATTRS{idProduct}=="0001", ATTRS{product}=="OpenMUPP Bootloader", MODE="0660", TAG+="uaccess"
```

## Start the bootloader

The application starts the bootloader with the boot request: `0xB007` in
`BKP_DATAR1`, then a system reset (see
[Start the bootloader from the application](boot-request.md)).

The key of OpenMUPP v1 is on BOOT0. A key that is down at a reset starts
the ROM ISP bootloader of WCH (`4348:55e0`, `wchisp`), not this
bootloader. Thus the ROM bootloader is the recovery path when this
bootloader is damaged. The ROM bootloader cannot write the bootloader
area while it is write-protected: remove the protection first, see
[With the ROM bootloader](#with-the-rom-bootloader).

## Memory layout and application link

| Area | Address | Size |
|---|---|---|
| Bootloader | `0x08000000` | 8 KB (the image is 6.1 KB), write-protected |
| Application | `0x08002000` | To the end of the zero-wait flash: 248 KB with the default user option `CODE-256KB + RAM-64KB` |

Link the application at `0x00002000`, the flash alias of `0x08002000`,
with the reset jump (`j _start`) at offset 0. The bootloader jumps to the
alias. The startup code loads `gp` and `sp` relative to the PC, so an
image that is linked at `0x08002000` gets wrong pointers. The stamp tool
refuses such an image (see [Stamp tool](image-header.md#stamp-tool)).

## Flash protection

The bootloader area is always write-protected. At each start in
bootloader mode, the bootloader reads `FLASH_WPR`. One bit protects one
sector of 4 KB, so sectors 0 and 1 hold the bootloader. If one of these
bits is not set, the bootloader updates the option bytes and resets the
MCU. This occurs one time after a debug probe writes the bootloader. If
the update fails, the bootloader continues without the protection and
tries again at the next start. `BKP_DATAR3` holds the marker of this
try, as `BKP->DR3` on the STM32F1.

The update erases the option bytes and writes them again
(CH32FV2x_V3xRM section 32.6):

- RDPR (read protection) is always `0xA5`: no read protection.
- The USER byte and the two data bytes keep their values. USER sets the
  split of the zero-wait flash and the RAM, so the application area does
  not change.
- The WRP bits of the bootloader area are set. The WRP bits of the
  application area keep their values.

The protection has no effect on DFU downloads: the application area
starts at sector 2.

The bootloader does not change the option bytes when read protection is
active, or when the option bytes hold a read protection for the next
reset. On the CH32V307, a write of RDPR `0xA5` on a read-protected chip
erases the flash, also the bootloader. With read protection, the chip
write-protects the first 4 KB itself.

A power loss during the update can leave the option bytes erased. An
erased RDPR is read protection. The bootloader still runs, but the
write protection is removed. A debug probe or the ROM bootloader
(`wchisp config unprotect`) can then remove the read protection, and
this erases the flash. Write the bootloader and the application again.

## Remove the write protection

To write a new bootloader, remove the write protection first. The steps
are in CH32FV2x_V3xRM section 32.6.5:

1. Erase the option bytes.
2. Write RDPR `0xA5` and the other option bytes, without the WRP bits
   of sectors 0 and 1.
3. Reset the MCU. The reset loads the new option bytes.

The old bootloader must not run between step 3 and the write of the new
image. In bootloader mode, it protects its area again some milliseconds
after the reset. Thus halt the core at the reset (debug probe), or keep
the key down (ROM bootloader). At its first start, the new bootloader
sets the protection again.

Keep the USER byte. USER sets the split of the zero-wait flash and the
RAM, thus the size of the application area. Do not use these commands:

- `wchisp config reset`: it writes USER `0xFF`, which is
  `CODE-288KB + RAM-32KB`.
- `minichlink -S`: it writes a new split.
- `wlink unprotect`: it sends an unprotect command to the WCH-Link
  firmware. Its effect on USER is not known.

### With a WCH-Link

This procedure comes from the minichlink source. It is not yet tested
on OpenMUPP v1 hardware.

`minichlink` ([ch32fun](https://github.com/cnlohr/ch32fun)) writes an
option byte through the WCH-Link. It reads the option bytes, changes
only the given bytes, erases the option bytes and writes all of them
again. Thus RDPR, USER and the data bytes keep their values.

```sh
# Reset and halt, show the 16 bytes of the option bytes.
minichlink -a -r + option 16
# WRPR0 0xFF (nWRPR0 0x00): sectors 0 to 7 are not protected.
minichlink -a -w +ff00 0x1ffff808
# Reset and halt: the reset loads WRPR0. Show FLASH_WPR.
minichlink -a -r + 0x40022020 4
# Write the bootloader, then reboot.
minichlink -a -w build/openmuppv1/openmupp-bootloader-openmuppv1.bin flash -b
```

The first command shows `fc03` at offset 8 (WRPR0, nWRPR0) when the
bootloader area is protected. After the reset, `FLASH_WPR` must show
`ffffffff`. If it shows `fcffffff`, the protection is still active: do
not continue. `+ff00` also removes the protection of
sectors 2 to 7. The bootloader does not protect these sectors. If WRPR0
has other clear bits, write `ff00` only when this is the intention.

### With the ROM bootloader

This procedure comes from the wchisp source. It was tested on OpenMUPP
v1 with wchisp and ROM bootloader version 02.90: `FLASH_WPR` changed
from `fcffffff` to `ffffffff`, and RDPR, USER and the data bytes did not
change.

`wchisp config unprotect` reads the option bytes and writes them again
with RDPR `0xA5` and all WRP bits set to 1 (no protection). USER and the
data bytes keep their values. On a read-protected chip, this erases the
flash.

1. Push the key and keep it down.
2. Reset OpenMUPP v1, or connect it to USB.
3. Run the two commands. `wchisp config unprotect` resets the chip; the
   key that is down starts the ROM bootloader again.

   ```sh
   wchisp config unprotect
   wchisp flash build/openmuppv1/openmupp-bootloader-openmuppv1.bin
   ```

4. Release the key, then reset OpenMUPP v1.

`wchisp flash` erases only the 1 KB sectors under the image. Thus the
application stays in the flash, and the new bootloader starts it.
`wchisp info` shows the option bytes and `FLASH_WPR` before and after
the steps.

### With OpenOCD

The OpenOCD `ch32v` flash driver does these steps (Gerrit change
[10194](https://review.openocd.org/c/openocd/+/10194), not in a release
of OpenOCD). It needs a debug probe with a RISC-V JTAG DTM for the
two-wire debug interface, not a WCH-Link. `target/wch/ch32v30x.cfg`
describes the target. For example:

```sh
openocd -f <probe>.cfg -f target/wch/ch32v30x.cfg \
    -c "init; reset halt; flash protect 0 0 1 off; reset halt; exit"
openocd -f <probe>.cfg -f target/wch/ch32v30x.cfg \
    -c "program build/openmuppv1/openmupp-bootloader-openmuppv1.elf verify reset exit"
```

`flash protect 0 0 1 off` removes the protection of sectors 0 and 1
only. RDPR, USER and the data bytes do not change. `ch32v options_read 0`
shows the option bytes and `FLASH_WPR`. `ch32v unlock 0` also removes
the protection, but it removes the protection of all sectors.
