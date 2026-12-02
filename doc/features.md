# GameCube Features

[← Back to README](../README.md)

## Game ID Switching

Many loaders implement a protocol that lets the GameCube send the ID of the game it starts to a memory card emulator (see [the MemCard PRO / MMCE protocol](mcp/memcardpro.txt)). Swiss and cubiboot send it, for example. With **Game ID** enabled, FlipperMCE then loads, or creates, a card for that game.

Game ID cards are stored in `MemoryCards/GC/DL-DOL-<ID>-<REGION>/`, e.g. `DL-DOL-GALE-USA`. The display shows the short form `GALE-USA`. Games that share save data across several IDs can be pointed at one folder with [Game2Folder mapping](configuration.md#general-game2folder-mapping).

The game name on the main screen comes from [*GameDB-GC*](https://github.com/niemasd/GameDB-GC). Games missing from the database show the name the loader transmitted.

## Card Restore

With **Card Restore** enabled, FlipperMCE starts with the last used card and channel instead of card 1.

## Card Sizes and Encoding

New cards are created with the default size from the settings: 4, 8, 16, 32 or 64 MBit (59 to 1019 blocks). A card folder can override the size, see [Per Card Config](configuration.md#general-per-card-config).

New cards are formatted with Western (**World**) or Japanese encoding. Japanese games expect a Japanese card, other games a Western one. The main screen shows the encoding of the loaded card as **W** or **J** next to the GameCube icon.

## MMCE Support

FlipperMCE implements the MMCE commands for raw microSD access, next to the emulated memory card. Loaders and homebrew can use them to read from and write to the microSD in the memory card slot:

- **Swiss** lists the device as *MMCE - Slot A* or *MMCE - Slot B* and boots games from it. While Swiss runs, FlipperMCE is in exclusive mode: the memory card is turned off and the display shows the SD mode screen. When a game boots, FlipperMCE remounts the microSD and loads the game's memory card. Swiss's in-game MMCE patch then reads the game data while the memory card stays usable.
- **cubiboot** reads its games from the microSD without exclusive mode, so the memory card stays available in the IPL menu.

While FlipperMCE switches memory card images, for example after a game ID, it is briefly absent from the memory card slot. Hosts wait for it to return before they read again.

## SDGecko Mode

In SDGecko Mode, FlipperMCE emulates an SD Gecko: the GameCube gets plain SD card access to the whole microSD, at up to 27 MHz, and memory card emulation stops. Any software that supports an SD Gecko in a memory card slot can use it, including Swiss, gekkoboot and cubiboot.

Switch modes in the menu under **Mode** (see [Display and menus](gui.md#mode)), or over USB with `set mode sdgecko` and `set mode gc` (see [USB-CDC commands](usb.md#general-usb-cdc-command-interface)). Software on the GameCube can switch back to memory card mode with the vendor command `CMD62` and argument `0x464D4D43` ("FMMC"). The switch happens without a restart. FlipperMCE appears removed for about a second so the GameCube detects the new device, and it starts in the last used mode.

## Known Issues

### The Wii does not recognize the card

Within the Wii System Menu, the card may occasionally not be recognized. If this happens, try the following:

- Close and re-open the GameCube card browser.
- Switch the mounted card using the buttons on FlipperMCE.
- Re-plug FlipperMCE.
