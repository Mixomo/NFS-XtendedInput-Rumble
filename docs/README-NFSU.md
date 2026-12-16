> Original documentation of the plugin, kept for reference. See the [main README](../README.md) for what changed in this repository.

# Need for Speed Underground & Underground 2 - Xtended Input

This is a plugin for NFS Underground & Underground 2 which brings XInput support to the games!

Currently a work in progress, but fully usable and playable!

For the newer NFS titles by Black Box, check out [NFS_XtendedInput](https://github.com/xan1242/NFS-XtendedInput)

## Features

- Automatic texture and text swapping for button icons - dynamically detects when you use either a keyboard or a controller (Disable Widescreen Fix's button icons to see the effect)

- Choice between Xbox and PS4 icons (from WS Fix)

- Player 2 controls restored

- Console control feature parity: restored debug camera analog control and XInput rumble from supported force-feedback effects

- Access to some leftover features from Hot Pursuit 2

- Re-done keyboard input code - not using DInput8 anymore. Now talks directly over Win32 (GetAsyncKeyState, GetKeyboardState or raw input)

- (UG2 only) Re-done mouse input - also using Win32 for mouse input (with auto hiding after 5 seconds)

### XInput rumble from the game's force-feedback effects

The game only plays its force-feedback effects on a DirectInput controller with FFB actuators, which XInput pads (Xbox and virtual XInput pads) never expose. The plugin hooks `DirectInput8Create` (UG2) and `DirectInputCreateA` (UG1), offers the game a synthetic force-feedback gamepad, and mixes every effect the game creates on it (constant, ramp, periodic and optionally condition) to the two XInput motors. The per-frame force-feedback update loop is no longer skipped by the joystick buffer patch. Configure it in the `[Rumble]` section of `NFSU_XtendedInput.ini`; `Log = 1` writes `NFSU_XtendedInput_Rumble.log` next to the plugin.

With `ConsoleRumble = 1` (default) the pad gets rumble generated from the game. `ModernRumble = 1` (default) turns it into two motor haptics felt through the ground (the material under the tires, the speed over it and what the tires do on it; standing still is silent, tarmac has a faint grain that rises with the speed, `AsphaltStrength`); every layer starts soft on the small motor and blends into the big motor only when it gets extreme. Besides the car's movement (cornering, sliding, braking, rough ground, big suspension hits, scraping along walls and traffic as a constant grinding, light obstacles knocked away, crashes and landings; side hits and scrapes go to the motor of the side that touches, left = big, right = small) it reads the data the PS2 rumble events of the car were built from: the engine of the player's drivetrain (rpm against the car's own redline, nitrous), the gearbox shift signal, the surface type under each tire (road edges and the rumble strips, which bite in a fast rhythm) and the slip of each tire (burnouts). `EngineStrength` scales the engine layers (gear shifts, rev limiter, nitrous), 0 = off. With `ModernRumble = 0` the pad gets the console (PS2) rumble. Both PC executables still contain the complete rumble engine of the console versions: the car code plays the same curve based events as on the PS2 (speed pulses, road texture, bumps, hard suspension hits, crashes...) and the main loop updates the rumble channels every frame - only the step that sends the level to the pad actuators is an empty function on PC. The plugin reads that level (0-255) and drives the motors like the PS2 pad: the big motor follows the level, the small motor fades in over the strong part of the range (`SmallMotorFrom` / `SmallMotorFull`, the PS2 turned it on above 128). The wheel force feedback effects of the PC version are off by default with the console rumble (`SteeringForceWeight`, `VibrationWeight`). If the game's level never moves during a race, a built-in port of the same engine is fed from the player's car instead (`ImpactStrength`, `RoadStrength`, `LandingStrength` apply to it).

## Button mappings

You may remap the buttons in the configuration file (NFSU_XtendedInput.ini), however as of now there is 1 limitation: you may only assign 1 button to an event. Refer to the EventReference.txt file to see what's available.

### About in-game controller settings menu (UG1 only)

You can also remap the buttons via the in-game settings menu. Keep in mind that you'll only be able to remap the buttons visible in that menu (you will not be able to remap FE events).

It does NOT block duplicate mappings, so you *can bind multiple actions to 1 button*.

For keyboards: only the Primary map is bindable and supported. This is subject to change in the future when secondary maps become possible.

For controllers: you may also bind only Primary maps, except for: Steering, Throttle and Brake. Secondary maps for those actions are their digital counterparts exclusively, so they will only respond to buttons. Primary maps for those actions are exclusively analog, so they will only map to analog axis.

To unbind any button: activate an action for rebinding and then press F5. As F5 is the "unbind" button, it is not bindable via the game unto itself. If you wish to bind it, you must edit the configuration file manually.

Any changes made in this menu will be saved to the configuration file.

Default controller button mappings are:

### Ingame

- Throttle: Right Trigger

- Brake: Left Trigger

- Steering: Left Stick X axis

- E-Brake: A button

- NOS: B button

- Look back: X button

- Change camera: Y button

- Shift up/down: Right Stick Y axis up/down

- Pause/Unpause: Menu/Start

- Quit game: Windows/Back button

- Car honk (missing playback code): Left Stick (L3)

Underground only:

- Cycle HUD: D-Pad Up

- Zone Slowmo (HP2): D-Pad Down

- Zone Freeze (HP2): Left shoulder (L1)

- Zone Preview (HP2): Right shoulder (R1)

Underground 2 only:

- SMS/Map/Status/Engage Event: D-Pad

- Car Hydraulics activate: Left Stick click (L3)

- Car Hydraulics control: Right Stick X/Y

- Car Bounce activate: Right Stick click (R3)

- Car Bounce control: Left Stick X/Y

### FrontEnd

Please note that some menus may not advertise their functions properly, but they should be fully functional and controllable like in the console versions.

- Navigation: D-Pad & Left Analog Stick

- Accept: A button

- Back: B button

- Left shoulder & Right shoulder buttons: mapped to their respective equivalents

- L2: Left Trigger

- R2: Right Trigger

- Car orbit: Right Stick

- Button 0: Y

- Button 1: X (used for accessing submenus)

- Help: Right Stick (R3)

- Quit game: Windows/Back button

### Debug camera

You must use a controller on the second port to invoke it and use it

- Activation: Windows/Back

- Move forward: A button

- Move backward: Y button

- Move left: X button

- Move right: B button

- Move up: Left Shoulder

- Move down: Left Trigger

- Look up/down/left/right: D-Pad

- Turbo: Right Shoulder

- Super Turbo: Right Trigger

- Movement (analog): Left Stick X/Y

- Look (analog): Right stick X/Y

- Drop car: Start

## Keyboard controls

They're slightly changed from default.

Also the second player can be controlled with another keyboard (raw input mode only).

The first used keyboard will be assigned to the first player (and subsequently the second one to the second player)

By default it'll use GetAsyncKeyState (unbuffered) to read keys which might cause some issues with other hooks to the WndProc of this game, but will deliver the most optimal performance. A key's status is being read as it's being scanned in this mode.

Second mode is GetKeyboardState (buffered). This will store all keys in a buffer and read them during ActualReadJoystickData (which starts right before eDisplayFrame). Use this if you have some issues.

Third mode is raw input reading. This is read during WM_INPUT. It currently exhibits mediocre performance due to the implementation, but allows for differentiating between different keyboards. Use this if you really need it.

### Ingame

- Throttle: Up

- Brake: Down

- Steering: Left/Right

- E-Brake: Space

- NOS: Left Alt

- Look back: X

- Change camera: C

- Shift up/down: Right Shift / Right Control

- Pause: Escape

- Quit game: Q

- Car honk (missing playback code): H

Underground only:

- Zone Freeze (HP2): Page Down

- Zone Preview (HP2): Delete

Underground 2:

- SMS: Tab

- Map: M

- Career progress: 1

- Engage event: Enter

### FrontEnd

- Navigation: Navigation keys (U/D/L/R)

- Accept: Enter

- Back: Escape

- Left shoulder & Right shoulder buttons: 9 & 0

- L2: O

- R2: P

- Car orbit: WASD

- Button 0: G

- Button 1: F (used for accessing submenus)

- Help: H

- Quit game: Q

### Debug camera

- Activation (UG1): M

- Activation (UG2): Backspace

- Move forward: W

- Move backward: S

- Move left: A

- Move right: D

- Move up: Space

- Move down: Left Control

- Look up: I

- Look down: K

- Look left: J

- Look right: L

- Turbo: Right Shift

- Super Turbo: F

- Drop car: 5

## Windows 7 compatibility

To use in Windows 7 (and maybe Vista & XP), you need to use the "Win7" builds.

Requirements are:

- [Xbox 360 Controller Driver](https://archive.org/details/xbox-360-64-engwin-7)

- [DirectX Runtime](https://www.microsoft.com/en-us/download/details.aspx?id=8109) (for XInput 9.1.0)

- [Visual C++ Redistributable](https://aka.ms/vs/17/release/vc_redist.x86.exe) (2019 is used by ASI Loader, 2015 is used by XtendedInput, both are included in the installation package)

This was tested on a Pentium 3 machine running Windows 7 and it is fully working.

These builds are made with SSE instructions enabled (and other extensions disabled), so it should also work on Athlon XP as well.

The release package comes with a special build of ASI loader which is made without any CPU extensions required. It is also patched to work in Windows XP.

These builds may or may not work in Windows XP with some hacks, YMMV as it wasn't tested. Follow the instructions found [here](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170) to find out more. TLDR: "The last version of the Visual C++ Redistributable that works on Windows XP shipped in Visual Studio 2019 version 16.7 (file versions starting with **14.27**)."

## TODO list:

- Check the top of the source file

- DirectInput gameplay input events and semantic keyboard/mouse enumeration remain disabled. The XInput force-feedback bridge handles the game's standard game-controller enumeration path.

# Credits

- ThirteenAG & AeroWidescreen - for the great button icons!

- LINK/2012 - injector
