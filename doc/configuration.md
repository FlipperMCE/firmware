# Configuration

[← Back to README](../README.md)

## microSD Card Layouts

The microSD can be unpartitioned (superfloppy) or use MBR or GPT. FAT32 and exFAT are supported.

Memory cards are stored as `MemoryCards/GC/<folder>/<folder>-<channel>.raw`:

- Numbered cards use the folders `Card1`, `Card2`, and so on.
- [Game ID cards](features.md#game-id-switching) use `DL-DOL-<ID>-<REGION>`, or a mapped folder (see below).

## General: Settings File

FlipperMCE creates a settings file at `.flippermce/settings.ini`, so the settings can be edited on a computer. This is useful when one microSD card is used with several FlipperMCE devices.

```ini
[General]
FlippedScreen=OFF
[GC]
CardRestore=ON
GameID=ON
Encoding=WORLD
CardSize=64
MaxChannels=8
```

| Setting       | Values                                |
|---------------|---------------------------------------|
| FlippedScreen | `ON`, `OFF`                           |
| CardRestore   | `ON`, `OFF`                           |
| GameID        | `ON`, `OFF`                           |
| Encoding      | `WORLD`, `JAP`                        |
| CardSize      | `4`, `8`, `16`, `32`, `64` (MBit)     |
| MaxChannels   | `1`–`255`                             |

`MaxChannels` sets the default number of channels per card (8 by default). A per-card `MaxChannels` setting overrides it. Larger values count as 255 in both places.

Display preferences such as the timeouts, contrast and tap action, as well as the SDGecko Mode, are stored on the device only.

*Note: Make sure there is an empty line at the end of the ini file.*

## USB Gecko Mode: FTDI Device

Only for firmware built with `-DFLIPPERMCE_USBGECKO_FTDI=ON` (see [USB Gecko Mode](features.md#usb-gecko-mode-as-an-ftdi-device)). `.flippermce/USBGeckoFTDI.ini` holds the USB identity FlipperMCE uses in that mode:

```ini
[FTDI]
VID=0x1234
PID=0x5678
Release=0x0600
Manufacturer=Example
Product=Example Serial
Serial=EXAMPLE0
```

| Key          | Value                                                        |
|--------------|--------------------------------------------------------------|
| VID, PID     | Vendor and product ID, decimal or `0x` hex. Both required.   |
| Release      | Device release (bcdDevice), default `0x0600`.                |
| Manufacturer, Product, Serial | USB strings, up to 31 characters each; optional. |

The `[FTDI]` line is optional. The values above are placeholders. Use the IDs your tools and drivers expect; you are responsible for them. The file is read when FlipperMCE starts.

*Note: Make sure there is an empty line at the end of the ini file.*

## General: Per Card Config

Some values can be set per card in a file named after the card folder, e.g. `MemoryCards/GC/Card1/Card1.ini`:

```ini
[ChannelName]
1=Channel 1 Name
2=Channel 2 Name
3=Channel 3 Name
4=Channel 4 Name
5=Channel 5 Name
6=Channel 6 Name
7=Channel 7 Name
8=Channel 8 Name
[Settings]
MaxChannels=8
CardSize=8
```

- **ChannelName:** the name shown on the main screen for each channel.
- **MaxChannels:** the number of channels of the card.
- **CardSize:** the size of newly created channels of this card, in MBit.

*Note: Make sure there is an empty line at the end of the ini file.*

## General: Game2Folder Mapping

Some games share save data across several game IDs. For these, a game ID can be mapped to a custom folder: when a mapped game is started, its card is stored in that folder instead of the game ID folder.

The mapping is defined in `.flippermce/Game2Folder.ini`:

```ini
[GC]
DL-DOL-GT4P-USA=FolderName
```

The key is the game ID folder name of the card, `DL-DOL-<ID>-<REGION>` (see [Game ID switching](features.md#game-id-switching)). Several keys can point at the same folder, for example a game and its bonus discs that read its save data:

```ini
[GC]
# Pokémon Colosseum (JPN) and its Celebi bonus discs
DL-DOL-GC6J-JPN=PKMN_Col_JPN
DL-DOL-PCKJ-JPN=PKMN_Col_JPN
DL-DOL-PCSJ-JPN=PKMN_Col_JPN
```

*Note: Long folder names may not be displayed correctly and may cause stuttering in MMCE games due to scrolling.*

*Note 2: Make sure there is an empty line at the end of the ini file.*
