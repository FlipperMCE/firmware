# Display Customization

[← Back to README](../README.md)

Both images are 128x64 pixel `.bin` files. Create them with the splash generator, `misc/splashgen.html`: open it in a browser, load a source image and export the result.

## General: Boot Splash

Export `splash.bin` with the splash generator, copy it to the root of the microSD, and restart FlipperMCE. The firmware installs the image in its flash at startup and removes the file once the write is verified. **Display → Reset Splash** in the menu restores the built-in image from the next start.

The generator can also export the splash as a standalone UF2, or combine it with a FlipperMCE firmware UF2.

## General: Card Images

A card can have an image that replaces the main screen after 3 seconds without a button press. A short press on either button returns to the main screen.

- **Folder image:** `MemoryCards/GC/<folder>/<folder>.bin`, e.g. `MemoryCards/GC/SuperGame/SuperGame.bin`. It is used for every channel of the card.
- **Channel image:** `MemoryCards/GC/<folder>/<folder>-<channel>.bin`, e.g. `MemoryCards/GC/SuperGame/SuperGame-1.bin`. It is shown only for that channel, instead of the folder image.

If neither exists, the main screen stays. File names must match the folder name exactly. Keep folder names short, since very long names can cause display or performance issues.
