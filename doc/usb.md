# USB Interfaces

[← Back to README](../README.md)

## General: USB-CDC Command Interface

FlipperMCE shows up as a USB serial port. Open it in a terminal and submit commands with Enter. Enable local echo in the terminal to see what you type.

```text
help
version
status
card next|prev|NUMBER
channel next|prev|NUMBER
game ID
set card NUMBER [channel NUMBER]
set game ID [channel NUMBER]
set mode sdgecko
set mode usbgecko
set mode gc
ls [PATH]
stat PATH
```

- `game` and `set game` take a four-character GameCube ID, for example `game GZLE`.
- `set mode sdgecko` switches to [SDGecko Mode](features.md#sdgecko-mode). In SDGecko Mode, only `help`, `version`, `status`, `set mode usbgecko` and `set mode gc` are available; `status` then shows the amount of data read and written.
- `set mode usbgecko` switches to [USB Gecko Mode](features.md#usb-gecko-mode). The device then re-enumerates with a second serial port, which carries the GameCube's USB Gecko data. The first port keeps the commands, again only `help`, `version`, `status`, `set mode sdgecko` and `set mode gc`; `status` shows the bytes sent each way.
- `set mode ftdi` switches to [USB Gecko Mode as an FTDI device](features.md#usb-gecko-mode-as-an-ftdi-device), only in firmware built with `-DFLIPPERMCE_USBGECKO_FTDI=ON` and with a usable `.flippermce/USBGeckoFTDI.ini`. The command port goes away in that mode; switch back from the menu or from the GameCube.
- `ls` lists up to 16 entries of a microSD directory, `stat` shows one file or directory.
- Card selection and filesystem commands answer busy while the device switches cards, writes, or serves raw microSD access to the GameCube.

Debug builds also accept `reset bl` (reboot into the bootloader) and `reset dev` (restart).

## USB Mass Storage

**USB Storage** in the main menu (see [Display and menus](gui.md#usb-storage)) or the `set mode mass` command switch FlipperMCE to USB mass storage: it disconnects from the GameCube and reconnects to the computer as a USB serial port and a drive with the entire microSD. Entry is refused while the GameCube accesses the microSD or a card operation is active.

Eject the drive in the operating system to return to the selected GameCube card. The serial port re-enumerates on each transition. After a cable loss or suspend, reconnect and eject the drive. If the device reports a remount error after the eject, reconnect to the serial port and run `set mode gc` to retry. If the device lost power during a write, check the microSD in a card reader before returning it to the console.

Host regression checks for the mass storage callbacks and microSD ownership transitions are available with `sh tests/msc/run.sh`.

## Updating the Firmware

Hold either button while connecting FlipperMCE to the computer. It starts in the RP2040 bootloader and appears as the `RPI-RP2` drive. Copy the firmware `.uf2` file onto that drive. With FlipperMCE connected (not in USB storage), `picotool reboot -f -u` or opening the serial port at 1200 baud starts the bootloader as well, and `picotool load -x` flashes a firmware directly.
