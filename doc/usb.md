# USB Interfaces

[← Back to README](../README.md)

## General: USB-CDC Command Interface

FlipperMCE shows up as a USB serial port. Open it in a terminal: it shows a `> ` prompt, echoes what you type and accepts Backspace; Enter submits a command. The commands and messages follow sd2psXtd's.

```text
help                                - Show this help
version                             - Show firmware version and mode
status                              - Show the card, or the gecko mode's counters
ls [path]                           - List a directory on the SD card
stat <path>                         - Show whether a path exists, its type and size
reset bl                            - Reset to bootloader
reset dev                           - Reset device
channel up                          - Channel up
channel down                        - Channel down
set channel <idx>                   - Set channel index
card up                             - Card up
card down                           - Card down
set card <idx> [channel <idx>]      - Set card with optional channel
set game <id> [channel <idx>]       - Set game with optional channel
set mode <mode>                     - Set mode: gc, sdgecko, usbgecko, mass (ftdi with the build option)
```

- `set game` takes a GameCube ID with four or six characters, for example `set game GZLE` or `set game GZLE01`.
- `status` prints `card=<idx> channel=<idx> folder=<name>` in memory card mode; in the gecko modes it shows the mode and the amount of data moved.
- `set mode sdgecko` switches to [SDGecko Mode](features.md#sdgecko-mode), `set mode usbgecko` to [USB Gecko Mode](features.md#usb-gecko-mode), `set mode gc` back to memory card mode. In a gecko mode only `help`, `version`, `status`, `reset` and `set mode` are available. In USB Gecko Mode the device re-enumerates with a second serial port, which carries the GameCube's USB Gecko data; this port keeps the commands.
- `set mode ftdi` switches to [USB Gecko Mode as an FTDI device](features.md#usb-gecko-mode-as-an-ftdi-device), only in firmware built with `-DFLIPPERMCE_USBGECKO_FTDI=ON` and with a usable `.flippermce/USBGeckoFTDI.ini`. The command port goes away in that mode; switch back from the menu or from the GameCube.
- `set mode mass` switches to [USB mass storage](#usb-mass-storage), from memory card mode only (from a gecko mode, `set mode gc` first); then only `help`, `version`, `reset` and `set mode gc` (retry a failed remount) are available.
- `ls` lists up to 512 entries of a microSD directory and their total, `stat` shows one file or directory.
- Card selection and filesystem commands answer `Busy: card operation in progress` while the device switches cards, writes, or serves raw microSD access to the GameCube.
- A mode switch from memory card mode waits until the console has left the card alone for 100 ms and every write is on the microSD; until then `set mode` answers `Busy: the console is using the card, try again`. Right after the console starts, it may read the card for a minute or so.

## USB Mass Storage

**USB Storage** in the main menu (see [Display and menus](gui.md#usb-storage)) or the `set mode mass` command switch FlipperMCE to USB mass storage: it disconnects from the GameCube and reconnects to the computer as a USB serial port and a drive with the entire microSD. Entry is refused while the GameCube accesses the microSD or a card operation is active.

Eject the drive in the operating system to return to the selected GameCube card. The serial port re-enumerates on each transition. After a cable loss or suspend, reconnect and eject the drive. If the device reports a remount error after the eject, reconnect to the serial port and run `set mode gc` to retry. If the device lost power during a write, check the microSD in a card reader before returning it to the console.

Host regression checks for the mass storage callbacks and microSD ownership transitions are available with `sh tests/msc/run.sh`.

## Updating the Firmware

Hold either button while connecting FlipperMCE to the computer. It starts in the RP2040 bootloader and appears as the `RPI-RP2` drive. Copy the firmware `.uf2` file onto that drive. With FlipperMCE connected (not in USB storage), `picotool reboot -f -u` or opening the serial port at 1200 baud starts the bootloader as well, and `picotool load -x` flashes a firmware directly.
