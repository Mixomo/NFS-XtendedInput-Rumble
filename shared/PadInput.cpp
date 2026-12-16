// PadInput - SDL3 / XInput controller backend, see PadInput.h

#include "PadInput.h"
#include "XInputFFBBridge.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

// only the declarations are used: SDL3.dll is loaded at run time, no import library is linked
#include <SDL3/SDL.h>

namespace
{
enum BackendState
{
	STATE_XINPUT   = 0,  // not configured yet, forced XInput, or SDL failed: XInput serves the pads
	STATE_STARTING = 1,  // SDL thread loading / initializing
	STATE_SDL      = 2,  // SDL serves the pads
};

constexpr DWORD kSlots            = XUSER_MAX_COUNT;
constexpr Uint32 kRumbleDuration  = 1000;  // ms; refreshed well before it runs out, stops by itself if we hang
constexpr ULONGLONG kRumbleRefresh = 400;
constexpr ULONGLONG kTriggerStale  = 150;  // trigger levels not refreshed for this long fade to off

struct Slot
{
	SDL_JoystickID id       = 0;
	SDL_Gamepad*   pad      = nullptr;
	XINPUT_STATE   state    = {};
	int            type     = PAD_TYPE_NONE;
	WORD           wantLow  = 0;
	WORD           wantHigh = 0;
	WORD           sentLow  = 0;
	WORD           sentHigh = 0;
	ULONGLONG      sentAt   = 0;
	bool           rumbleOk = true;
	// trigger haptics
	SDL_GamepadType sdlType     = SDL_GAMEPAD_TYPE_UNKNOWN;
	float           trigL       = 0.0f;
	float           trigR       = 0.0f;
	ULONGLONG       trigAt      = 0;
	WORD            sentTL      = 0;
	WORD            sentTR      = 0;
	ULONGLONG       trigSentAt  = 0;
	bool            trigOk      = true;
	Uint8           ds5Sent[22] = {};  // right + left trigger effect blocks last sent
	bool            ds5Valid    = false;
	ULONGLONG       ds5SentAt   = 0;
};

#define SDL_FN(name) decltype(&::name) name = nullptr
struct SDLApi
{
	SDL_FN(SDL_GetVersion);
	SDL_FN(SDL_GetError);
	SDL_FN(SDL_SetHint);
	SDL_FN(SDL_Init);
	SDL_FN(SDL_Quit);
	SDL_FN(SDL_PollEvent);
	SDL_FN(SDL_OpenGamepad);
	SDL_FN(SDL_CloseGamepad);
	SDL_FN(SDL_GetGamepadName);
	SDL_FN(SDL_GetGamepadType);
	SDL_FN(SDL_GetGamepadButton);
	SDL_FN(SDL_GetGamepadAxis);
	SDL_FN(SDL_GamepadConnected);
	SDL_FN(SDL_RumbleGamepad);
	SDL_FN(SDL_RumbleGamepadTriggers);
	SDL_FN(SDL_SendGamepadEffect);
};
#undef SDL_FN

SDLApi        sdl;
HMODULE       g_sdlModule = nullptr;
Slot          g_slots[kSlots];
SRWLOCK       g_lock      = SRWLOCK_INIT;
volatile LONG g_state     = STATE_XINPUT;
volatile LONG g_backend   = PAD_BACKEND_XINPUT;
volatile LONG g_started   = 0;

void Logf(const char* format, ...)
{
	char line[512];
	va_list args;
	va_start(args, format);
	_vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
	va_end(args);
	XInputFFB_Log(line);
}

HMODULE LoadSDL()
{
	// next to the plugin (scripts\SDL3.dll), then the game folder
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                   reinterpret_cast<LPCWSTR>(&PadGetState), &self);
	wchar_t path[MAX_PATH];
	if (self && GetModuleFileNameW(self, path, MAX_PATH))
	{
		wchar_t* slash = wcsrchr(path, L'\\');
		if (slash && (slash - path) + 10 < MAX_PATH)
		{
			wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"SDL3.dll");
			if (HMODULE m = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH))
				return m;
		}
	}
	if (GetModuleFileNameW(nullptr, path, MAX_PATH))
	{
		wchar_t* slash = wcsrchr(path, L'\\');
		if (slash && (slash - path) + 10 < MAX_PATH)
		{
			wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"SDL3.dll");
			if (HMODULE m = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH))
				return m;
		}
	}
	return nullptr;
}

bool ResolveSDL(HMODULE m)
{
	bool ok = true;
#define SDL_GET(name)                                                              \
	sdl.name = reinterpret_cast<decltype(sdl.name)>(GetProcAddress(m, #name));     \
	if (!sdl.name)                                                                 \
	{                                                                              \
		Logf("PadInput: SDL3.dll has no %s", #name);                               \
		ok = false;                                                                \
	}
	SDL_GET(SDL_GetVersion);
	SDL_GET(SDL_GetError);
	SDL_GET(SDL_SetHint);
	SDL_GET(SDL_Init);
	SDL_GET(SDL_Quit);
	SDL_GET(SDL_PollEvent);
	SDL_GET(SDL_OpenGamepad);
	SDL_GET(SDL_CloseGamepad);
	SDL_GET(SDL_GetGamepadName);
	SDL_GET(SDL_GetGamepadType);
	SDL_GET(SDL_GetGamepadButton);
	SDL_GET(SDL_GetGamepadAxis);
	SDL_GET(SDL_GamepadConnected);
	SDL_GET(SDL_RumbleGamepad);
	SDL_GET(SDL_RumbleGamepadTriggers);
	SDL_GET(SDL_SendGamepadEffect);
#undef SDL_GET
	return ok;
}

int ToPadType(SDL_GamepadType t)
{
	switch (t)
	{
	case SDL_GAMEPAD_TYPE_XBOX360:
	case SDL_GAMEPAD_TYPE_XBOXONE:
		return PAD_TYPE_XBOX;
	case SDL_GAMEPAD_TYPE_PS3:
	case SDL_GAMEPAD_TYPE_PS4:
	case SDL_GAMEPAD_TYPE_PS5:
		return PAD_TYPE_PLAYSTATION;
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
	case SDL_GAMEPAD_TYPE_GAMECUBE:
		return PAD_TYPE_NINTENDO;
	default:
		return PAD_TYPE_OTHER;
	}
}

void AddPad(SDL_JoystickID id)
{
	for (DWORD i = 0; i < kSlots; ++i)
		if (g_slots[i].pad && g_slots[i].id == id)
			return;
	DWORD free = kSlots;
	for (DWORD i = 0; i < kSlots; ++i)
		if (!g_slots[i].pad)
		{
			free = i;
			break;
		}
	if (free == kSlots)
	{
		Logf("PadInput: more than %u controllers, ignoring the new one", kSlots);
		return;
	}
	SDL_Gamepad* pad = sdl.SDL_OpenGamepad(id);
	if (!pad)
	{
		Logf("PadInput: could not open controller %u: %s", static_cast<unsigned>(id), sdl.SDL_GetError());
		return;
	}
	const char*           name    = sdl.SDL_GetGamepadName(pad);
	const SDL_GamepadType sdlType = sdl.SDL_GetGamepadType(pad);
	const int             type    = ToPadType(sdlType);
	AcquireSRWLockExclusive(&g_lock);
	Slot& s   = g_slots[free];
	s         = Slot();
	s.id      = id;
	s.pad     = pad;
	s.type    = type;
	s.sdlType = sdlType;
	ReleaseSRWLockExclusive(&g_lock);
	Logf("PadInput: controller %u connected: %s", free, name ? name : "(unnamed)");
}

void RemovePad(SDL_JoystickID id)
{
	for (DWORD i = 0; i < kSlots; ++i)
	{
		if (!g_slots[i].pad || g_slots[i].id != id)
			continue;
		AcquireSRWLockExclusive(&g_lock);
		SDL_Gamepad* pad = g_slots[i].pad;
		g_slots[i]       = Slot();
		ReleaseSRWLockExclusive(&g_lock);
		sdl.SDL_CloseGamepad(pad);
		Logf("PadInput: controller %u disconnected", i);
	}
}

inline SHORT FlipAxis(Sint16 v) { return static_cast<SHORT>(~v); }  // SDL: +y is down, XInput: +y is up

void ReadPad(Slot& s, XINPUT_GAMEPAD& g)
{
	static const struct
	{
		SDL_GamepadButton sdl;
		WORD              xi;
	} kButtons[] = {
		{SDL_GAMEPAD_BUTTON_SOUTH, XINPUT_GAMEPAD_A},
		{SDL_GAMEPAD_BUTTON_EAST, XINPUT_GAMEPAD_B},
		{SDL_GAMEPAD_BUTTON_WEST, XINPUT_GAMEPAD_X},
		{SDL_GAMEPAD_BUTTON_NORTH, XINPUT_GAMEPAD_Y},
		{SDL_GAMEPAD_BUTTON_BACK, XINPUT_GAMEPAD_BACK},
		{SDL_GAMEPAD_BUTTON_START, XINPUT_GAMEPAD_START},
		{SDL_GAMEPAD_BUTTON_LEFT_STICK, XINPUT_GAMEPAD_LEFT_THUMB},
		{SDL_GAMEPAD_BUTTON_RIGHT_STICK, XINPUT_GAMEPAD_RIGHT_THUMB},
		{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER},
		{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER},
		{SDL_GAMEPAD_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP},
		{SDL_GAMEPAD_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN},
		{SDL_GAMEPAD_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT},
		{SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT},
	};
	g = {};
	for (const auto& b : kButtons)
		if (sdl.SDL_GetGamepadButton(s.pad, b.sdl))
			g.wButtons |= b.xi;
	auto trigger = [&](SDL_GamepadAxis a) -> BYTE {
		int v = sdl.SDL_GetGamepadAxis(s.pad, a);
		if (v < 0)
			v = 0;
		return static_cast<BYTE>((v * 255 + 16383) / 32767);
	};
	g.bLeftTrigger  = trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
	g.bRightTrigger = trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
	g.sThumbLX      = sdl.SDL_GetGamepadAxis(s.pad, SDL_GAMEPAD_AXIS_LEFTX);
	g.sThumbLY      = FlipAxis(sdl.SDL_GetGamepadAxis(s.pad, SDL_GAMEPAD_AXIS_LEFTY));
	g.sThumbRX      = sdl.SDL_GetGamepadAxis(s.pad, SDL_GAMEPAD_AXIS_RIGHTX);
	g.sThumbRY      = FlipAxis(sdl.SDL_GetGamepadAxis(s.pad, SDL_GAMEPAD_AXIS_RIGHTY));
}

// Xbox One / Series impulse triggers
void UpdateXboxTriggers(Slot& s, DWORD index, float l, float r, ULONGLONG now)
{
	if (!s.trigOk || s.sdlType != SDL_GAMEPAD_TYPE_XBOXONE)
		return;
	const WORD tl = static_cast<WORD>(l * 65535.0f + 0.5f);
	const WORD tr = static_cast<WORD>(r * 65535.0f + 0.5f);
	if (tl == s.sentTL && tr == s.sentTR && (!(tl || tr) || now - s.trigSentAt < kRumbleRefresh))
		return;
	if (!sdl.SDL_RumbleGamepadTriggers(s.pad, tl, tr, kRumbleDuration))
	{
		s.trigOk = false;
		Logf("PadInput: controller %u has no trigger motors (%s)", index, sdl.SDL_GetError());
		return;
	}
	s.sentTL     = tl;
	s.sentTR     = tr;
	s.trigSentAt = now;
}

// DualSense adaptive triggers: the effect blocks of the controller's output report (the layout SDL's
// PS5 driver takes in SDL_SendGamepadEffect: enable bits, rumble, audio, then 11 bytes per trigger)
//   0x05 off; 0x01 resistance (start position, force); 0x06 vibration (frequency Hz, amplitude, start)
void BuildDS5Trigger(Uint8* e, bool active, bool brake, float level)
{
	memset(e, 0, 11);
	if (!active)
	{
		e[0] = 0x05;
		return;
	}
	auto q = [](float v, float lo, float hi, int step) -> Uint8 {
		const float x = lo + (hi - lo) * (v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v));
		return static_cast<Uint8>((static_cast<int>(x) / step) * step);
	};
	if (brake)
	{
		if (level > 0.55f)  // the brakes bite: the pedal shudders
		{
			const float k = (level - 0.55f) / 0.45f;
			e[0]          = 0x06;
			e[1]          = q(k, 18.0f, 30.0f, 2);
			e[2]          = q(k, 16.0f, 63.0f, 4);
			e[3]          = 60;
		}
		else  // a firm pedal that stiffens as the car slows harder
		{
			e[0] = 0x01;
			e[1] = 60;
			e[2] = q(level / 0.55f, 40.0f, 110.0f, 10);
		}
	}
	else if (level > 0.08f)  // wheelspin / rev limiter
	{
		e[0] = 0x06;
		e[1] = q(level, 24.0f, 40.0f, 2);
		e[2] = q(level, 12.0f, 63.0f, 4);
		e[3] = 20;
	}
	else
		e[0] = 0x05;  // the throttle stays free
}

void UpdateDualSenseTriggers(Slot& s, DWORD index, bool active, float l, float r, ULONGLONG now)
{
	if (!s.trigOk || s.sdlType != SDL_GAMEPAD_TYPE_PS5)
		return;
	Uint8 report[32] = {};
	report[0]        = 0x04 | 0x08;  // update the right and the left trigger effects only
	BuildDS5Trigger(report + 10, active, false, r);
	BuildDS5Trigger(report + 21, active, true, l);
	if (s.ds5Valid && memcmp(s.ds5Sent, report + 10, sizeof(s.ds5Sent)) == 0)
		return;
	if (s.ds5Valid && now - s.ds5SentAt < 30)  // at most ~33 reports a second
		return;
	if (!sdl.SDL_SendGamepadEffect(s.pad, report, sizeof(report)))
	{
		s.trigOk = false;
		Logf("PadInput: controller %u rejected the trigger effects (%s)", index, sdl.SDL_GetError());
		return;
	}
	memcpy(s.ds5Sent, report + 10, sizeof(s.ds5Sent));
	s.ds5Valid  = true;
	s.ds5SentAt = now;
}

typedef UINT(WINAPI* TimePeriodFn)(UINT);

DWORD WINAPI SDLThread(LPVOID)
{
	g_sdlModule = LoadSDL();
	if (!g_sdlModule || !ResolveSDL(g_sdlModule))
	{
		Logf("PadInput: SDL3.dll %s, using XInput", g_sdlModule ? "is incomplete" : "not found");
		InterlockedExchange(&g_state, STATE_XINPUT);
		return 0;
	}
	// joystick messages (raw input) need a window thread; the game window is not ours
	sdl.SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
	// the plugin decides what to do while the game is in the background, not SDL
	sdl.SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	if (!sdl.SDL_Init(SDL_INIT_GAMEPAD))
	{
		Logf("PadInput: SDL_Init failed (%s), using XInput", sdl.SDL_GetError());
		InterlockedExchange(&g_state, STATE_XINPUT);
		return 0;
	}
	const int v = sdl.SDL_GetVersion();
	Logf("PadInput: SDL %d.%d.%d ready", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
	InterlockedExchange(&g_state, STATE_SDL);

	// 1 ms polling: without a finer timer Sleep(1) waits a whole 15.6 ms tick
	if (HMODULE winmm = LoadLibraryW(L"winmm.dll"))
		if (TimePeriodFn timeBegin = reinterpret_cast<TimePeriodFn>(GetProcAddress(winmm, "timeBeginPeriod")))
			timeBegin(1);

	for (;;)
	{
		SDL_Event e;
		while (sdl.SDL_PollEvent(&e))  // also updates the gamepads
		{
			if (e.type == SDL_EVENT_GAMEPAD_ADDED)
				AddPad(e.gdevice.which);
			else if (e.type == SDL_EVENT_GAMEPAD_REMOVED)
				RemovePad(e.gdevice.which);
		}

		const ULONGLONG now = GetTickCount64();
		for (DWORD i = 0; i < kSlots; ++i)
		{
			Slot& s = g_slots[i];
			if (!s.pad)
				continue;
			XINPUT_GAMEPAD g;
			ReadPad(s, g);

			AcquireSRWLockExclusive(&g_lock);
			if (memcmp(&g, &s.state.Gamepad, sizeof(g)) != 0)
			{
				s.state.Gamepad = g;
				++s.state.dwPacketNumber;
			}
			const WORD low  = s.wantLow;
			const WORD high = s.wantHigh;
			const bool trigActive = s.trigAt && now - s.trigAt <= kTriggerStale;
			const float trigL     = trigActive ? s.trigL : 0.0f;
			const float trigR     = trigActive ? s.trigR : 0.0f;
			ReleaseSRWLockExclusive(&g_lock);

			UpdateXboxTriggers(s, i, trigL, trigR, now);
			UpdateDualSenseTriggers(s, i, trigActive, trigL, trigR, now);

			const bool changed = low != s.sentLow || high != s.sentHigh;
			if (changed || ((low || high) && now - s.sentAt >= kRumbleRefresh))
			{
				const bool ok = sdl.SDL_RumbleGamepad(s.pad, low, high, kRumbleDuration);
				if (!ok && s.rumbleOk)
					Logf("PadInput: controller %u cannot rumble (%s)", i, sdl.SDL_GetError());
				s.rumbleOk = ok;
				s.sentLow  = low;
				s.sentHigh = high;
				s.sentAt   = now;
			}
		}
		Sleep(1);
	}
	// the thread lives as long as the game (the 1 ms timer period ends with the process)
}
}  // namespace

int PadInput_ParseBackend(const char* text)
{
	if (!text)
		return PAD_BACKEND_AUTO;
	while (*text == ' ' || *text == '\t')
		++text;
	if (!_strnicmp(text, "xinput", 6) || *text == '2')
		return PAD_BACKEND_XINPUT;
	if (!_strnicmp(text, "sdl", 3) || *text == '1')
		return PAD_BACKEND_SDL;
	return PAD_BACKEND_AUTO;
}

void PadInput_Configure(int backend)
{
	if (backend != PAD_BACKEND_SDL && backend != PAD_BACKEND_XINPUT)
		backend = PAD_BACKEND_AUTO;
	InterlockedExchange(&g_backend, backend);
	if (backend == PAD_BACKEND_XINPUT)
	{
		Logf("PadInput: backend XInput");
		return;
	}
	if (InterlockedCompareExchange(&g_started, 1, 0) != 0)
		return;
	InterlockedExchange(&g_state, STATE_STARTING);
	HANDLE thread = CreateThread(nullptr, 0, SDLThread, nullptr, 0, nullptr);
	if (thread)
		CloseHandle(thread);
	else
		InterlockedExchange(&g_state, STATE_XINPUT);
}

DWORD PadGetState(DWORD index, XINPUT_STATE* state)
{
	if (index >= kSlots || !state)
		return ERROR_BAD_ARGUMENTS;
	const LONG st = g_state;
	if (st == STATE_SDL && g_backend != PAD_BACKEND_XINPUT)
	{
		DWORD result = ERROR_DEVICE_NOT_CONNECTED;
		AcquireSRWLockShared(&g_lock);
		if (g_slots[index].pad)
		{
			*state = g_slots[index].state;
			result = ERROR_SUCCESS;
		}
		ReleaseSRWLockShared(&g_lock);
		return result;
	}
	if (st == STATE_STARTING && g_backend == PAD_BACKEND_SDL)
		return ERROR_DEVICE_NOT_CONNECTED;
	if (st == STATE_XINPUT && g_backend == PAD_BACKEND_SDL && g_started)
		return ERROR_DEVICE_NOT_CONNECTED;  // SDL only and SDL failed
	return XInputGetState(index, state);
}

DWORD PadSetState(DWORD index, XINPUT_VIBRATION* vibration)
{
	if (index >= kSlots || !vibration)
		return ERROR_BAD_ARGUMENTS;
	const LONG st = g_state;
	if (st == STATE_SDL && g_backend != PAD_BACKEND_XINPUT)
	{
		DWORD result = ERROR_DEVICE_NOT_CONNECTED;
		AcquireSRWLockExclusive(&g_lock);
		Slot& s = g_slots[index];
		if (s.pad)
		{
			s.wantLow  = vibration->wLeftMotorSpeed;
			s.wantHigh = vibration->wRightMotorSpeed;
			result     = ERROR_SUCCESS;
		}
		ReleaseSRWLockExclusive(&g_lock);
		return result;
	}
	if (g_backend == PAD_BACKEND_SDL && g_started)
		return ERROR_DEVICE_NOT_CONNECTED;
	return XInputSetState(index, vibration);
}

void PadInput_SetTriggers(DWORD index, float left, float right)
{
	if (index >= kSlots || g_state != STATE_SDL)
		return;
	auto c = [](float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; };  // NaN -> 0
	AcquireSRWLockExclusive(&g_lock);
	Slot& s = g_slots[index];
	if (s.pad)
	{
		s.trigL  = c(left);
		s.trigR  = c(right);
		s.trigAt = GetTickCount64();
	}
	ReleaseSRWLockExclusive(&g_lock);
}

const char* PadInput_BackendName()
{
	return g_state == STATE_SDL && g_backend != PAD_BACKEND_XINPUT ? "SDL3" : "XInput";
}

int PadInput_GetType(DWORD index)
{
	if (index >= kSlots)
		return PAD_TYPE_NONE;
	if (g_state == STATE_SDL && g_backend != PAD_BACKEND_XINPUT)
	{
		AcquireSRWLockShared(&g_lock);
		const int type = g_slots[index].pad ? g_slots[index].type : PAD_TYPE_NONE;
		ReleaseSRWLockShared(&g_lock);
		return type;
	}
	XINPUT_STATE st;
	return XInputGetState(index, &st) == ERROR_SUCCESS ? PAD_TYPE_OTHER : PAD_TYPE_NONE;
}
