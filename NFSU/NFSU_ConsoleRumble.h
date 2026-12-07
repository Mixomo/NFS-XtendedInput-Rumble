// Console rumble for Underground / Underground 2
//
// The PC executables still contain the complete rumble engine of the console versions: the car
// code plays the same curve based events as on the PS2 (speed, road, bumps, crashes, landings...)
// and the main loop updates the rumble channels every frame. Only the last step - sending the
// channel level to the pad actuators - is an empty function on PC.
//
// The bridge reads that level (0..255 per controller port) directly, so the pad gets exactly the
// rumble the console versions produced. As a safety net, if the game's level never moves during a
// race (different exe, unexpected state) the player's car is read every frame and fed to the
// shared port of the same engine instead.

#pragma once

#include "XInputFFBConsole.h"

ConsoleRumbleConfig ConsoleRumble;

namespace ConsoleRumbleImpl
{
// vibration level the game uses for each rough surface type (from the game's own surface switch),
// 0 for normal tarmac
inline int SurfaceLevel(int type)
{
	switch (type)
	{
	case 8:  return 130;
	case 9:  return 110;
	case 10: return 70;
#ifdef GAME_UG
	case 11: return 120;
#else
	case 11: return 100;
	case 16: return 80;
	case 17: return 80;
#endif
	case 15: return 100;
	default: return 0;
	}
}

// The tires (car + 0x34 -> 4 tire pointers at +0x30, the force feedback steers with +0x38 / +0x3C,
// the front pair) keep their world axes at +0xB0 and +0xC0, one points forward and one sideways. The
// rear tires never steer, so the angle between their forward axis and the velocity is the car's
// slip angle. Which axis is the forward one is learnt while driving (it lines up with the velocity).
int g_forwardVotes = 0;

inline bool UnitAxis(const float* a)
{
	const float l = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
	return _finite(l) && l > 0.8f && l < 1.2f;
}

float BodySlipAngle(BYTE* car, const float* v, float speed)
{
	if (!(speed > 3.0f))
		return -1.0f;
	BYTE* tires = *reinterpret_cast<BYTE**>(car + 0x34);
	if (!tires)
		return -1.0f;
	float sum = 0.0f;
	int   n   = 0;
	for (int k = 0; k < 2; ++k)
	{
		BYTE* tire = *reinterpret_cast<BYTE**>(tires + 0x30 + 4 * k);
		if (!tire)
			continue;
		const float* a = reinterpret_cast<const float*>(tire + 0xB0);
		const float* b = reinterpret_cast<const float*>(tire + 0xC0);
		if (!UnitAxis(a) || !UnitAxis(b))
			continue;
		const float da = fabsf(a[0] * v[0] + a[1] * v[1] + a[2] * v[2]) / speed;
		const float db = fabsf(b[0] * v[0] + b[1] * v[1] + b[2] * v[2]) / speed;
		if (speed > 8.0f)
		{
			g_forwardVotes += da > db ? 1 : -1;
			g_forwardVotes = g_forwardVotes > 300 ? 300 : (g_forwardVotes < -300 ? -300 : g_forwardVotes);
		}
		float c = g_forwardVotes > 30 ? da : (g_forwardVotes < -30 ? db : (da > db ? da : db));
		c       = c > 1.0f ? 1.0f : c;
		sum += acosf(c) * 57.29578f;
		++n;
	}
	return n ? sum / n : -1.0f;
}

// The data the PS2 rumble events of the car are built from (the game's car rumble routine): the
// engine and gearbox of the player's drivetrain, the surface type and slip of each tire.
bool g_loggedDrive = false;

void ReadDrive(BYTE* car, CarFrame& out)
{
	const BYTE* ground = car + CR_CAR_WHEEL_GROUND_OFS;

	// surface type per tire (25 = rumble strip, the PS2 kerb event)
	const int* ids  = reinterpret_cast<const int*>(car + CR_CAR_TIRE_SURFACE_OFS);
	int        kerb = 0;
	bool       ok   = true;
	for (int w = 0; w < 4; ++w)
		ok = ok && ids[w] >= 0 && ids[w] < 64;
	if (ok)
	{
		for (int w = 0; w < 4; ++w)
		{
			out.surfaceId[w] = ground[w] ? ids[w] : -1;
			if (ground[w] && ids[w] == 25)
				++kerb;
		}
		out.kerbWheels = kerb;
	}

	// tire slip vectors, valid while the game flags the tires as slipping (the PS2 skid event)
	if (*reinterpret_cast<const int*>(car + CR_CAR_TIRE_SLIP_FLAG_OFS) != 0)
	{
		const float* slip = reinterpret_cast<const float*>(car + CR_CAR_TIRE_SLIP_OFS);
		out.tireCount     = 4;
		for (int w = 0; w < 4; ++w)
		{
			const float m    = sqrtf(slip[2 * w] * slip[2 * w] + slip[2 * w + 1] * slip[2 * w + 1]);
			out.tireDown[w] = ground[w] != 0;
			out.tireSlip[w] = _finite(m) && m < 100.0f ? m : 0.0f;
		}
	}

	// sideways speed of the car: its speed times the signed angle between the heading and the travel,
	// measured like the game does for the PS2 slide event (its own 2D angle function, 16 bit angles)
	{
		typedef int(__cdecl * AngleFn)(float, float);
		const float* v = reinterpret_cast<const float*>(car + CR_CAR_VELOCITY_OFS);
		if (out.speed > 2.0f && _finite(v[0]) && _finite(v[1]))
		{
			const int            travel  = reinterpret_cast<AngleFn>(CR_ANGLE_FUNC_ADDR)(v[0], v[1]);
			const unsigned short heading = *reinterpret_cast<const unsigned short*>(car + CR_CAR_HEADING_OFS);
			const short          slip    = static_cast<short>(static_cast<unsigned short>(heading - static_cast<unsigned short>(travel)));
			out.sideSpeed                = out.speed * sinf(slip * (6.2831853f / 65536.0f));
			out.hasSide                  = _finite(out.sideSpeed) != 0;
		}
	}

	BYTE* drive = *reinterpret_cast<BYTE**>(car + CR_CAR_DRIVE_OFS);
	if (!drive)
		return;
	// engine: rpm in rad/s, the car's {idle, redline, max} rpm
	BYTE* engine = *reinterpret_cast<BYTE**>(drive + 0x48);
	if (engine)
	{
		const float  rads = *reinterpret_cast<const float*>(engine + 0x14);
		const float* spec = *reinterpret_cast<const float**>(engine + 0x18);
		if (spec && _finite(rads) && rads >= 0.0f && rads < 5000.0f)
		{
			const float redline = spec[1], top = spec[2];
			const float range   = redline > 1000.0f && redline < 30000.0f ? redline : top;
			if (range > 1000.0f && range < 30000.0f)
				out.rpm = rads * 9.5493f / range;
			if (!g_loggedDrive)
			{
				g_loggedDrive = true;
				char msg[160];
				sprintf_s(msg, "Modern rumble: engine read (idle %.0f, redline %.0f, max %.0f rpm, now %.0f rpm, nitrous %d)", spec[0], redline, top, rads * 9.5493f,
				          *reinterpret_cast<const int*>(engine + 0x84));
				XInputFFB_Log(msg);
			}
		}
		const int nos = *reinterpret_cast<const int*>(engine + 0x84);
		out.nitro     = nos > 0 && nos < 8 ? 1 : 0;
#ifdef CR_ENGINE_LIMITER_OFS
		out.limiter = *(engine + CR_ENGINE_LIMITER_OFS) ? 1 : 0;
#endif
	}
	// gearbox: the shift timer
	BYTE* gearbox = *reinterpret_cast<BYTE**>(drive + 0x4c);
	if (gearbox)
	{
		const float t = *reinterpret_cast<const float*>(gearbox + 0x5c);
		out.shifting  = _finite(t) && t > 0.0f ? 1 : 0;
	}
}

bool ReadCar(BYTE* car, CarFrame& out)
{
	__try
	{
		// only the human player's car while racing
		if (*reinterpret_cast<int*>(car + 0x28) != 1)
			return false;
		int* raceState = *reinterpret_cast<int**>(CR_RACE_STATE_PTR_ADDR);
		if (!raceState || *raceState != 4)
			return false;

		const float* v = reinterpret_cast<const float*>(car + CR_CAR_VELOCITY_OFS);
		out.speed     = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);

		// the console engine uses the sum of the 4 accumulators / 4 (hard hit from 1.0)
		const float* susp = reinterpret_cast<const float*>(car + CR_CAR_SUSPENSION_OFS);
		const float  sum  = susp[0] + susp[1] + susp[2] + susp[3];
		out.suspension    = sum * 0.25f;

		const BYTE* ground = car + CR_CAR_WHEEL_GROUND_OFS;
		out.wheels         = 4;
		out.wheelsDown     = (ground[0] != 0) + (ground[1] != 0) + (ground[2] != 0) + (ground[3] != 0);

		const int* surf = reinterpret_cast<const int*>(car + CR_CAR_SURFACE_OFS);
		out.surface     = (SurfaceLevel(surf[0]) + SurfaceLevel(surf[1])) * 0.5f / 130.0f;

		if (_finite(v[0]) && _finite(v[1]) && _finite(v[2]))
		{
			out.hasVelocity = true;
			out.velocity[0] = v[0];
			out.velocity[1] = v[1];
			out.velocity[2] = v[2];
			if (ConsoleRumble.modern)
				out.slipAngle = BodySlipAngle(car, v, out.speed);
		}
		if (ConsoleRumble.modern)
		{
			__try
			{
				ReadDrive(car, out);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}
		return _finite(out.speed) && _finite(sum);
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

ConsoleRumbleCore g_core;
ModernRumbleCore  g_modern;
bool              g_gameLevelSeen = false;  // the game's own engine produced a level
bool              g_fallback      = false;  // feeding the shared port instead
float             g_racingTime    = 0.0f;   // time spent driving with the game level silent
double            g_lastCall      = 0.0;

inline const volatile int* GameLevel(int port)
{
	return reinterpret_cast<const volatile int*>(CR_RUMBLE_LEVEL_ADDR + port * CR_RUMBLE_PORT_STRIDE);
}

void Process(BYTE* car)
{
	CarFrame frame;
	if (!ReadCar(car, frame))
	{
		if (ConsoleRumble.modern)
			g_modern.Reset();
		else if (g_fallback)
			g_core.Reset();
		return;
	}
	if (ConsoleRumble.modern)
	{
#ifdef GAME_UG
		g_modern.Process(frame, ConsoleRumble, "UG", NULL);
#else
		g_modern.Process(frame, ConsoleRumble, "UG2", NULL);
#endif
		return;
	}

	if (!g_gameLevelSeen && !g_fallback)
	{
		if (*GameLevel(0) > 0 || *GameLevel(1) > 0)
			g_gameLevelSeen = true;
		else
		{
			const double now = ConsoleRumbleCore::Now();
			const double dt  = now - g_lastCall;
			g_lastCall       = now;
			if (dt > 0.0 && dt < 0.25 && frame.speed > 12.0f)
				g_racingTime += static_cast<float>(dt);
			// the game's speed rumble starts at 9 m/s: 20 s above that without any level means the
			// console engine is not running in this exe
			if (g_racingTime > 20.0f)
			{
				g_fallback = true;
				XInputFFB_SetConsoleLevelSource(NULL, NULL);
				XInputFFB_Log("Console rumble: the game's own rumble level stays silent, using the built-in port of the console engine");
			}
		}
	}
	if (!g_fallback)
		return;
#ifdef GAME_UG
	g_core.Process(frame, ConsoleRumble, "UG");
#else
	g_core.Process(frame, ConsoleRumble, "UG2");
#endif
}

void __cdecl ProcessPort(BYTE* car, int port)
{
	// the routine runs once per controller port with the same car: use the first one only
	if (ConsoleRumble.enabled && car && port == 0)
		Process(car);
}

#ifdef CR_FEEDBACK_REGCALL
// UG: register call (ecx = car, eax = port), no stack arguments
uintptr_t OriginalFeedback = CR_FEEDBACK_FUNC_ADDR;
void __declspec(naked) FeedbackHook()
{
	_asm
	{
		push eax
		push ecx
		call OriginalFeedback
		call ProcessPort
		add esp, 8
		ret
	}
}
#else
// UG2: thiscall (this -> car pointer), float, port; ret 8
typedef void(__thiscall* FeedbackFn)(void*, float, int);
FeedbackFn OriginalFeedback = reinterpret_cast<FeedbackFn>(CR_FEEDBACK_FUNC_ADDR);
void __fastcall FeedbackHook(void* self, void* /*edx*/, float steer, int port)
{
	OriginalFeedback(self, steer, port);
	if (self)
	{
		BYTE* car = NULL;
		__try { car = *reinterpret_cast<BYTE**>(self); }
		__except (EXCEPTION_EXECUTE_HANDLER) { car = NULL; }
		ProcessPort(car, port);
	}
}
#endif

bool PatchCall(uintptr_t site)
{
	if (!site)
		return true;
	BYTE* p = reinterpret_cast<BYTE*>(site);
	if (p[0] != 0xE8 || site + 5 + *reinterpret_cast<int*>(p + 1) != CR_FEEDBACK_FUNC_ADDR)
		return false;
	injector::MakeCALL(site, FeedbackHook, true);
	return true;
}

// the instruction that loads the rumble channel table in the main loop, and the "rumble enabled"
// test at the start of the game's PlayRumble
bool GameEngineMatches()
{
	const BYTE* load = reinterpret_cast<const BYTE*>(CR_RUMBLE_LOOP_ADDR);
	const BYTE* flag = reinterpret_cast<const BYTE*>(CR_RUMBLE_FLAG_CHECK_ADDR);
	return load[0] == CR_RUMBLE_LOOP_OPCODE && *reinterpret_cast<const DWORD*>(load + 1) == CR_RUMBLE_LOOP_IMM && flag[0] == 0xA1 &&
	       *reinterpret_cast<const DWORD*>(flag + 1) == CR_RUMBLE_ENABLED_ADDR;
}
}  // namespace ConsoleRumbleImpl

inline void InstallConsoleRumble()
{
	if (!ConsoleRumble.enabled)
		return;
	using namespace ConsoleRumbleImpl;
	if (ConsoleRumble.modern)
		XInputFFB_Log("Console rumble: modern two motor engine (ModernRumble = 1)");
	else if (GameEngineMatches())
	{
		// the console vibration option (already on in the PC builds)
		injector::WriteMemory<int>(CR_RUMBLE_ENABLED_ADDR, 1, true);
		XInputFFB_SetConsoleLevelSource(GameLevel(0), GameLevel(1));
		XInputFFB_Log("Console rumble: reading the game's own console rumble engine (PS2 levels)");
	}
	else
	{
		g_fallback = true;
		XInputFFB_Log("Console rumble: game rumble engine not found (different exe version?), using the built-in port");
	}
	if (PatchCall(CR_FEEDBACK_CALL_ADDR1) && PatchCall(CR_FEEDBACK_CALL_ADDR2))
		XInputFFB_Log("Console rumble hook installed on the player's force feedback routine");
	else
		XInputFFB_Log("Console rumble hook skipped: unexpected game code (different exe version?)");
}
