// PadInput - controller backend shared by NFS-XtendedInput (MW and newer) and NFSU-XtendedInput (UG/UG2).
//
// The plugins were written against XInput. PadGetState / PadSetState keep the XInput calling
// convention (same arguments, same return codes, XINPUT_STATE layout) so the game code does not
// change, but the pads can come from SDL3 instead: DualShock 4, DualSense, Switch Pro and most other
// controllers then work and rumble without any wrapper (DS4Windows, Steam Input).
//
// SDL3.dll is loaded at run time from the plugin's folder (scripts\). It runs on its own thread, the
// game threads only read a snapshot of the pads and post motor levels. Without SDL3.dll (or when it
// fails to start) everything goes straight to XInput as before.

#pragma once

#include <windows.h>
#include <XInput.h>

enum PadBackend
{
	PAD_BACKEND_AUTO   = 0,  // SDL3 when SDL3.dll is present and starts, otherwise XInput
	PAD_BACKEND_SDL    = 1,  // SDL3 only
	PAD_BACKEND_XINPUT = 2,  // XInput only (the original behaviour)
};

// "Auto" / "SDL" / "XInput" (or 0 / 1 / 2); anything else = Auto
int PadInput_ParseBackend(const char* text);

// Call once the ini is read. Until then every call goes to XInput.
void PadInput_Configure(int backend);

// Same contract as XInputGetState / XInputSetState (pads 0..3, ERROR_SUCCESS or ERROR_DEVICE_NOT_CONNECTED).
DWORD PadGetState(DWORD index, XINPUT_STATE* state);
DWORD PadSetState(DWORD index, XINPUT_VIBRATION* vibration);

// "SDL3" or "XInput": the backend actually serving the pads right now
const char* PadInput_BackendName();

// Trigger haptics (SDL3 only), 0..1 each:
//  - Xbox One / Series pads: the impulse trigger motors (strength = motor speed)
//  - DualSense: adaptive triggers; `left` = brake (firm pedal, vibrating when the brakes bite),
//    `right` = traction (free trigger, vibrating with wheelspin and the rev limiter)
// The levels must be refreshed at least every 150 ms; stale levels fade to off (pauses, menus).
// Other pads ignore them.
void PadInput_SetTriggers(DWORD index, float left, float right);

// Kind of pad in a slot, for button icons
enum PadType
{
	PAD_TYPE_NONE = 0,
	PAD_TYPE_XBOX,
	PAD_TYPE_PLAYSTATION,
	PAD_TYPE_NINTENDO,
	PAD_TYPE_OTHER,
};
// PAD_TYPE_OTHER when the pad is served by XInput (a wrapper may hide a PlayStation pad behind it)
int PadInput_GetType(DWORD index);
