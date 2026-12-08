# Need for Speed - Xtended Input

XInput controller support for the Need for Speed games by Black Box, in one repository:

| Game | Plugin | Rumble |
| --- | --- | --- |
| Underground | `NFSU_XtendedInput.asi` | yes |
| Underground 2 | `NFSU_XtendedInput.asi` | yes |
| Most Wanted (2005) | `NFS_XtendedInput.asi` | yes |
| Carbon | `NFS_XtendedInput.asi` | yes |
| ProStreet (1.1) | `NFS_XtendedInput.asi` | yes |
| Undercover | `NFS_XtendedInput.asi` | yes |
| World | `NFS_XtendedInput.asi` | no (alpha). Same as the original project. Not installed nor tested |

## About this repository

This repository is based on the Xtended Input plugins by Lovro Pleše (xan1242): [NFS-XtendedInput](https://github.com/xan1242/NFS-XtendedInput) and [NFSU-XtendedInput](https://github.com/xan1242/NFSU-XtendedInput).

For a few years now, the original author has announced a major rewrite of the projects, **This repository is not that rewrite.** It does only three things:

- puts the author's two projects together in a single repository and solution (with a one-click `build.bat`);
- adds rumble support for XInput controllers;
- fixes the engine sound of Underground 2 at high frame rates.

Everything else is left as it was in the original projects: input handling, button mappings, button icons, menus and configuration. All credit for the base plugins goes to the original authors (see [Credits](#credits)).

The documentation of the original plugins (features, default mappings, keyboard controls, Windows 7 builds) is kept in [docs/README-NFS.md](docs/README-NFS.md) and [docs/README-NFSU.md](docs/README-NFSU.md).

## What is new

### Rumble on XInput controllers

The PC versions only drive DirectInput force feedback (mostly steering wheels), so Xbox pads and virtual XInput pads never vibrate. The plugins now generate the rumble from the game:

- **Underground 1/2**: both PC executables still run the complete rumble engine of the console versions; only the step that sends the level to the pad is empty on PC. The plugin reads that level. The game's force-feedback effects can also be mixed in through a synthetic DirectInput force-feedback device.
- **Most Wanted, Carbon, ProStreet, Undercover**: the player's car is read every frame (speed, tires on the ground, the road surface under each tire, tire slip) and fed to a port of the PS2 rumble engine, using the surface tables the PC executables still ship. Undercover also plays the Xbox 360 `ControllerRumble` impact message the PC port still raises.

Two styles, selected with `ModernRumble` in the `[Rumble]` section of the ini:

- `ModernRumble = 1` (default): two-motor haptics, the same in every game. Driving straight and steady on tarmac is silent; every layer starts soft on the small (right, high frequency) motor and crossfades into the big (left, low frequency) motor only when it gets extreme. The pad reacts to what the car does:
  - cornering and sliding (lateral acceleration, the slip angle of the tires, heading against direction of travel), burnouts (wheelspin, or a revved out engine at a standstill);
  - the road: surface changes, road edges and paint, kerbs and rumble strips, rough ground, big suspension hits (asphalt itself stays muted);
  - braking, by how hard the trigger is pressed: soft for a gentle stop, deep and pulsing when the brakes bite, a jolt when they are stamped on;
  - walls and traffic: crashes and landings hit both motors hard; scraping along a wall is a constant, rough grinding; side hits and scrapes go to the motor on the side that touches (left = big motor, right = small motor). The side comes from the jump in the car's sideways speed, and its sign is learnt from the left stick while cornering at speed;
  - light obstacles knocked away (signs, cones, fences): a short, dry knock;
  - the engine, driven only by what the car does (never by the pad's buttons): a tap when the throttle bites at very low revs, gear shifts from the gearbox's own shift signal, the rev limiter when the engine stays saturated, and nitrous as a strong rumble on the big motor.

  Most Wanted, Carbon, ProStreet and Undercover read the engine from the game's IEngine and the gear shifts from ITransmission. Underground 1/2 read the same data the PS2 rumble events of the car were built from: the drivetrain's engine (rpm against the car's redline, nitrous, rev limiter on UG2), the gearbox shift timer, the surface type and the slip of each tire, and the car's heading against its direction of travel.
- `ModernRumble = 0`: PS2 accurate rumble. Underground 1/2 play the level of the game's own console engine, with the big motor following it and the small motor switched on above 128 like the DualShock 2 driver of the PS2 builds. Most Wanted, Carbon and Undercover use a port of their PS2 engine (only the big motor). ProStreet uses a port of its own PS2 engine: the game still calls the PS2 rumble methods (tire slip, slip angle, skid, boost, hits), which are empty on PC; the plugin fills them in with the PS2 code and mixes them like the PS2 build (big motor = strongest of slip, skid, crash, boost and hit). Until the game calls them, the MW style engine is used.

`ImpactStrength`, `LandingStrength`, `RoadStrength`, `EngineStrength`, `Strength` and the motor settings tune it; `Log = 1` writes a diagnostic log next to the plugin, including what the modern engine reads from the car every 2 seconds. ProStreet requires the 1.1 executable.

### Underground 2: engine sound at high frame rates

Above about 66 fps (for example with the WidescreenFix `FPSLimit = -1` on a 120, 144 or 180 Hz monitor) the cars in Underground 2 sound choked: the rev counter climbs but the engine stays quiet and only comes in near the shift point.

The cause is the game's sound manager update. The main loop calls it every frame, but it only runs when more than 15 ms have passed since its last run, and then it only uses the time of the current frame. At 60 fps it runs every frame with the right time; at 180 fps it runs every third frame but believes only 5.5 ms have passed, so the whole audio clock runs at a third of real time and the engine sound (rpm and load smoothing, the change between on and off throttle) lags far behind the car.

The plugin collects the time of the frames the update skips and hands all of it to the run that happens. Nothing in the sound code changes; at 66 fps and below it behaves exactly like the original. It is on by default and can be turned off in `NFSU_XtendedInput.ini`:

```ini
[Fixes]
HighFPSAudio = 1
```

If another mod has already taken over the same call in the executable, the plugin leaves it alone.

## Repository layout

| Path | Contents |
| --- | --- |
| `NFS_XtendedInput.sln` | Visual Studio solution with both projects |
| `src/` | MW / Carbon / ProStreet / Undercover / World plugin |
| `data/` | Configs, button textures and packaging scripts for `src/` |
| `NFSU/` | Underground / Underground 2 plugin, its configs and button textures |
| `shared/` | Code used by both plugins: XInput rumble engine and force-feedback bridge |
| `docs/` | Original documentation |

## Building

### One click

Run `build.bat` (double click it, or from a command prompt). It:

1. looks for an installed Visual Studio 2022 / Build Tools with the C++ compiler (v143) and a Windows 10/11 SDK;
2. if none is found, offers to install the **Visual Studio 2022 Build Tools** (compiler, MSBuild and Windows SDK only, no IDE) into `.tools\BuildTools` inside the repository - about 2-4 GB, the installer asks for administrator rights;
3. builds every game and writes ready to install packages to `.Release Packages\<configuration>\`.

```
build.bat                     all games, Release
build.bat Carbon UG2          only these games (MW Carbon ProStreet UC World UG UG2)
build.bat -win7               also the Windows 7 variants (adds the v142 / v140 toolsets; not built nor tested, see below)
build.bat -debug              Debug configurations
build.bat -yes                install the build tools without asking
build.bat -clean              delete build outputs and packages
```

> The Windows 7 variants (`-win7`, `Release-*-Win7`) could not be built nor tested on a Windows 7 PC.

The button texture packs are built with the `XNFSTPKTool` bundled in `data/XtendedInputButtons`.

### Visual Studio

Open `NFS_XtendedInput.sln`, pick the configuration of the game (`Release-UG2`, `Release-Carbon`, ... or the `-Win7` variants) and the `x86` platform, and build. Each project writes to `<project>/<configuration>/`; the `src/` project also assembles its package in `.Release Packages/` in its post-build step.

## Installing

Ready to install packages for every game can be downloaded directly from the [GitHub Releases](../../releases) of this repository: download the `.zip` of your game and extract it. No build needed.

### Requirements

- Windows 10 or 11 (the plugins use XInput 1.4). The original projects also have `-Win7` variants, see [docs/README-NFS.md](docs/README-NFS.md#windows-7-compatibility). **The Windows 7 variants of this repository could not be built nor tested on a Windows 7 PC**: they are kept from the original projects but are untested, rumble included.
- [Microsoft Visual C++ Redistributable 2015-2022, x86](https://aka.ms/vs/17/release/vc_redist.x86.exe). It must be the **x86** one: the games are 32-bit.
- The game patched to the version below:

  | Game | Executable | Required version | Package |
  | --- | --- | --- | --- |
  | Underground | `Speed.exe` | 1.4 | `Release-UG` |
  | Underground 2 | `SPEED2.EXE` | 1.2 | `Release-UG2` |
  | Most Wanted (2005) | `speed.exe` | 1.3 | `Release-MW` |
  | Carbon | `NFSC.exe` | 1.4 | `Release-Carbon` |
  | ProStreet | `nfs.exe` | 1.1 | `Release-ProStreet` |
  | Undercover | `nfs.exe` | 1.0.0.1 | `Release-UC` |
  | World (no rumble support/not installed nor tested) | `nfsw.exe` | latest | `Release-World` |

> [!NOTE]
> **Use exactly these versions.** The plugins, like the original ones, are made for one build of each executable: they patch and read fixed addresses in its code and data, and they do not check which version is running. With any other build (an unpatched 1.0 or another patch level, a digital re-release such as Steam/Origin built from different code, or a localized edition with its own executable) those addresses hold other code, and the game will most likely crash at start or when a race begins, or behave wrongly (controls, menus, rumble).
>
> The language or region of the game does not matter as long as the executable is that version: the languages come from the data files. Executables of that version modified only to run without the disc, or with the 4 GB (large address aware) patch, keep the same code and work. Underground 2: the high frame rate audio fix checks the code before patching it and stays off if it does not match.

### 1. Install the Ultimate ASI Loader

The plugins are `.asi` files, which the games load through the **Ultimate ASI Loader** by ThirteenAG:

1. Open the [Ultimate ASI Loader releases](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) and download `Ultimate-ASI-Loader.zip` from the latest release. Use the 32-bit one, **not** `Ultimate-ASI-Loader_x64.zip`.
2. Extract `dinput8.dll` from the zip into the game folder, next to the game's executable.
3. Create a folder named `scripts` in the game folder if there isn't one. The loader loads every `.asi` in the game folder and in `scripts`.

Before you start, check whether a loader is already there. ThirteenAG's widescreen fixes and fusion fixes (`NFSUnderground.WidescreenFix`, `NFSCarbon.WidescreenFix`, `NFSProStreet.FusionFix`, `NFSUndercover.FusionFix`, ...) and many mod packs already install it, as `dinput8.dll` or under another name such as `d3d9.dll`. If there is already a `scripts` folder with `.asi` files that work, skip this step: one loader per game is enough.

If `dinput8.dll` is already taken by something that is not the loader, rename the loader's `dinput8.dll` to a name the game loads and nothing else uses, for example `d3d9.dll`, `winmm.dll` or `dsound.dll`. The full list of names is in the loader's README.

### 2. Copy the plugin

Download the game's package from the [GitHub Releases](../../releases) and extract it, or build it yourself (see [Building](#building)); built packages are in `.Release Packages\<package>\`. Then copy the **contents** of the package folder into the game folder, merging the folders:

```
<package>\scripts\*                    ->  <game folder>\scripts\
<package>\GLOBAL\XtendedInputButtons.tpk ->  <game folder>\GLOBAL\         (MW, Carbon, ProStreet: the button icons)
<package>\EventReference.txt, README.md  ->  <game folder>\               (reference only)
```

For example, for Carbon in `C:\Games\NFSC` the result is:

```
C:\Games\NFSC\NFSC.exe
C:\Games\NFSC\dinput8.dll                           Ultimate ASI Loader
C:\Games\NFSC\GLOBAL\XtendedInputButtons.tpk
C:\Games\NFSC\scripts\NFS_XtendedInput.asi
C:\Games\NFSC\scripts\NFS_XtendedInput.ini
C:\Games\NFSC\scripts\NFS_XtendedInput.default.ini
C:\Games\NFSC\scripts\nfs_cursor.cur
```

Underground 1/2 only need `scripts\NFSU_XtendedInput.asi` and `scripts\NFSU_XtendedInput.ini`.

When you update over an older install, keep your own `NFS_XtendedInput.ini` / `NFSU_XtendedInput.ini` if you changed it, but copy the `[Rumble]` section from the new one: older inis do not have it, and rumble then runs with the defaults.

### 3. Check it works

1. Connect the controller and start the game. The menus should show the controller's button icons and respond to the pad.
2. For rumble, set `Log = 1` in the `[Rumble]` section of the ini and play a race. The plugin writes `scripts\NFS_XtendedInput_Rumble.log` (Underground: `scripts\NFSU_XtendedInput_Rumble.log`). `Rumble output -> XInput controller 0` means it found the pad, and `Modern rumble active` means it is reading the car. Set `Log = 0` again afterwards.

If nothing happens:

- No `.log` and no controller in the menus: the ASI loader is missing or not loaded. Check its file name and that it is the 32-bit one.
- The game does not start, or shows an error about `MSVCP140.dll` / `VCRUNTIME140.dll`: install the x86 Visual C++ Redistributable.
- Button remaps have no effect: disable UAC virtualization or run the game as administrator (see [docs/README-NFS.md](docs/README-NFS.md#button-mappings--configuration)).
- The game crashes at start or when a race begins, or the controls or rumble behave wrongly: check that the executable is the version in the table above.

### Uninstalling

Delete `scripts\NFS_XtendedInput.*` (or `scripts\NFSU_XtendedInput.*`) and `GLOBAL\XtendedInputButtons.tpk`. Remove the ASI loader's `.dll` only if no other mod needs it.

## Credits

- Lovro Pleše (xan1242) - original Xtended Input plugins
- Berkay Yiğit - contributions to the original NFS-XtendedInput
- AeroWidescreen and ThirteenAG - button icons
- LINK/2012 - injector
- pulzed - mINI

## License

MIT, see [LICENSE](LICENSE).
