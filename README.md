<p align="center">
    <img src="doc/FlipperMCE.png" alt="FlipperMCE Logo" width="20%">
</p>

# FlipperMCE Firmware

[![Support me on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/bbsan2k)

FlipperMCE is a GameCube *MemoryCard Emulator* that is heavily based on sd2psx by developer @xyzz (see [here](https://github.com/sd2psx)). It keeps its memory cards as files on a microSD card and adds the following features:

- **GameCube:** Game ID switching
- **GameCube:** Card Restore
- **GameCube:** 4-64 MBit card sizes, Western and Japanese encoding
- **GameCube:** MMCE support (microSD access for Swiss, cubiboot and other loaders)
- **GameCube:** SDGecko Mode (SD Gecko emulation)
- **GameCube:** USB Gecko Mode (USB Gecko emulation over USB serial)
- **General:** Settings file
- **General:** Per Card Config
- **General:** Game2Folder mapping
- **General:** Boot splash and card images
- **General:** USB-CDC command interface
- **General:** USB microSD mass storage
- **General:** MBR, GPT and superfloppy microSD layouts, FAT32 and exFAT

## Documentation

- [GameCube features](doc/features.md) — game ID switching, card sizes, MMCE support, SDGecko Mode, USB Gecko Mode, and known issues.
- [Configuration](doc/configuration.md) — settings file, per-card options, and Game2Folder mapping.
- [USB interfaces](doc/usb.md) — USB-CDC commands, USB mass storage, and updating the firmware.
- [Display and menus](doc/gui.md) — main screen, status icons, and the on-device menu.
- [Display customization](doc/customization.md) — boot splash and card images.
- [Changelog](CHANGELOG.md)

Developer notes: [memory card unlock](doc/Unlock.md), [EXI interrupt timing](doc/gc-exi-timing.md), [MemCard PRO / MMCE protocol](doc/mcp/memcardpro.txt).

## Build Options

- `-DDEBUG_USB_UART=ON`: debug output over the USB serial port. `reset bl` and `reset dev` work in every build.
- `-DFLIPPERMCE_OLED_DMA=OFF`: send OLED frames with blocking transfers instead of DMA.
- `-DFLIPPERMCE_USBGECKO_FTDI=ON`: USB Gecko Mode as an FTDI-style USB device, with the USB IDs from a file on the microSD (see [USB Gecko Mode](doc/features.md#usb-gecko-mode)). The firmware itself contains no such IDs.

## Special Thanks to...

- **Vapor, rippenbiest, Mancloud**: for beta testing ❤️
- **@gameBitfunx**: for PCB design, testing and support ❤️
- **@xyz**: for sd2psx ❤️
- **sd2psXtd Team**: (you know who you are 😉 )
- **8BitMods Team**: for helping out with card formatting and providing lots of other useful information for things like unlock ❤️
- **@extrems**: For insights into EXI communications and libOGC2 SDK
- **@niemasd**: For his [*GameDB-GC*](https://github.com/niemasd/GameDB-GC) database - Game naming and ID would not be possible without it! ❤️
