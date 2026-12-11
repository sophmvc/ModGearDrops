# Mod Gear Drops

Enemies sometimes drop armor, clothing or a weapon from the mods in your load order; an SKSE Menu Framework page sets the chance and which mods drop.

Works with Skyrim SE, AE and VR (Address Library). Needs SKSE and Address Library for SKSE Plugins; the settings page
needs SKSE Menu Framework (without it the plugin still runs with
its saved choices). No plugin file, nothing in the save: it can be added or removed at any time.

Goes well with **Forge Declutter**: hides the forge and tanning rack recipes of every mod's items; an SKSE Menu Framework page shows them again, mod by mod.

## Settings

`Data/SKSE/Plugins/ModGearDrops.json` holds the defaults. Changes made on the menu page are written to
`ModGearDrops_User.json` beside it and apply at once. The log is `ModGearDrops.log` in the SKSE log folder
(Documents/My Games/Skyrim Special Edition/SKSE).

## Building

You need Visual Studio 2022 with the C++ desktop tools (CMake and Ninja come with it), Git and vcpkg.

1. Set the environment variable `VCPKG_ROOT` to your vcpkg folder.
2. In an "x64 Native Tools Command Prompt for VS 2022" in this folder, get CommonLibSSE-NG v9.0.0 (the version this was
   built with, commit 5decf47b01dde5501b03afaa91cd4d182e793cca, unmodified):

       git clone --branch v9.0.0 --recursive https://github.com/alandtse/CommonLibSSE-NG.git extern/CommonLibSSE-NG

3. Build:

       cmake --preset release-msvc
       cmake --build build/release --target ModGearDrops

   The result is `build/release/ModGearDrops.dll`; it goes to `Data/SKSE/Plugins` with `data/SKSE/Plugins/ModGearDrops.json`.

## License

GNU General Public License, version 3 or (at your option) any later version: see `LICENSE`. CommonLibSSE-NG's
exceptions and the licenses of the other libraries the DLL is built with are in `licenses/`.
