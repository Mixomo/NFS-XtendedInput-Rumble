// XInputFFBBridge - DirectInput force feedback -> XInput rumble bridge
// Shared between NFS-XtendedInput (MW/Carbon) and NFSU-XtendedInput (UG/UG2).
//
// The Black Box "joy" library in these games only drives force feedback through a
// DirectInput game controller that exposes force-feedback actuators. XInput pads
// (including virtual XInput pads) never expose FFB through
// DirectInput, so the game silently skips all of its effects.
//
// This bridge patches the game's DirectInput objects so that the game controller
// enumeration offers one synthetic force-feedback gamepad. Every effect the game
// creates on it (constant, ramp, periodic, condition) is mixed down to the two
// XInput motors on a dedicated thread.

#pragma once

#include <windows.h>

struct XInputFFBConfig
{
	bool  enabled             = true;
	int   userIndex           = -1;     // -1 = first connected XInput controller
	float gain                = 1.0f;   // master gain (0..2)
	float leftMotorScale      = 1.0f;   // low frequency (big) motor
	float rightMotorScale     = 1.0f;   // high frequency (small) motor
	float constantWeight      = 0.15f;  // steering torque / constant forces (felt as a light load)
	float rampWeight          = 0.15f;
	float periodicWeight      = 1.0f;   // road texture, engine, collisions
	float conditionWeight     = 0.0f;   // spring/damper/friction (centering) - usually unwanted on a pad
	float minimumOutput       = 0.0f;   // anything below this is treated as silence
	float motorCurve          = 1.0f;   // response curve exponent (<1 lifts low levels, 1 = linear)
	float lowMotorStart       = 0.0f;   // output where the big motor starts to spin
	float highMotorStart      = 0.0f;   // output where the small motor starts to spin
	float smallMotorFrom      = 110.0f; // console level (0..255) where the small motor starts to join in
	float smallMotorFull      = 190.0f; // console level where the small motor is at full speed
	DWORD highFrequencyPeriod = 60000;  // periodic effects at or below this period (us) go to the small motor
	bool  hidePhysicalDevices = true;   // hide real DirectInput game controllers from the game (XtendedInput handles input)
	bool  reportAsWheel       = false;  // report the synthetic device as a driving device instead of a gamepad
	bool  stopWhenUnfocused   = true;   // silence motors while the game window is not in the foreground
	bool  hookDirectInput     = true;   // false = only the synthetic rumble engine (game does not use DirectInput)
	bool  log                 = false;
	char  logPath[MAX_PATH]   = "scripts\\XtendedInput_FFB.log";
};

// Installs the DirectInput import hooks. Call as early as possible (DllMain / plugin Init),
// before the game creates its DirectInput objects.
bool XInputFFB_Init(const XInputFFBConfig& config);

// Stops the rumble thread and zeroes the motors.
void XInputFFB_Shutdown();

// Number of effects the game has created on the synthetic device (diagnostics).
unsigned int XInputFFB_GetEffectCount();

// Writes a line to the bridge log (when logging is enabled).
void XInputFFB_Log(const char* message);

// Synthetic "console style" rumble, fed by the game plugin from car state (0..1 motor levels).
// A pulse fades out over its duration; a source must be refreshed at least every 150 ms.
void XInputFFB_SynthPulse(float low, float high, unsigned int durationMs);
void XInputFFB_SynthSetSource(int source, float low, float high);

// Haptic engine: a layer is described by a strength (0..1) and a sharpness (0 = deep thump on the
// big motor, 1 = crisp buzz on the small motor). Layers mix softly and never hard clip.

// One shot event with an attack / hold / release envelope (milliseconds).
void XInputFFB_Event(float strength, float sharpness, float attackMs, float holdMs, float releaseMs);
// Continuous texture `id` (0..11); refresh it at least every 150 ms. `rateHz`/`depth` modulate its
// level (rumble strips, gravel grain, engine wobble), `noise` makes the modulation irregular.
void XInputFFB_Texture(int id, float strength, float sharpness, float rateHz, float depth, float noise);
// Console (PS2 / Black Box) rumble level, 0..255: the single actuator level the console versions
// computed. The big motor follows it, the small motor joins in for the strong part of the range.
// Either point the bridge at the game's own level variables (read on every tick) or push a level
// at least every 200 ms.
void XInputFFB_SetConsoleLevelSource(const volatile int* port0, const volatile int* port1);
void XInputFFB_ConsoleLevel(float level);
// false: the console level only drives the big motor (Most Wanted / Carbon / Undercover on the PS2
// never started the small one); default true (Underground 1/2)
void XInputFFB_SetConsoleSmallMotor(bool enabled);
// Trigger haptics (0..1): left = brake, right = traction (wheelspin, rev limiter). Played on the
// impulse triggers of Xbox One / Series pads and the adaptive triggers of the DualSense (SDL3
// backend); refresh at least every 150 ms while a race runs, stop refreshing to switch them off.
void XInputFFB_Triggers(float left, float right);
// Ready made layered events shared by every game.
void XInputFFB_Impact(float intensity);
void XInputFFB_Landing(float intensity);
void XInputFFB_Bump(float intensity, float sharpness);
