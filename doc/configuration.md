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
```

| Setting       | Values                                |
|---------------|---------------------------------------|
| FlippedScreen | `ON`, `OFF`                           |
| CardRestore   | `ON`, `OFF`                           |
| GameID        | `ON`, `OFF`                           |
| Encoding      | `WORLD`, `JAP`                        |
| CardSize      | `4`, `8`, `16`, `32`, `64` (MBit)     |

Display preferences such as the timeouts, contrast and tap action, as well as the SDGecko Mode, are stored on the device only.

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
GT4P=FolderName
```

*Note: Long folder names may not be displayed correctly and may cause stuttering in MMCE games due to scrolling.*

*Note 2: Make sure there is an empty line at the end of the ini file.*
