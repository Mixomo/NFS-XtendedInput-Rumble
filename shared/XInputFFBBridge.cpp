// XInputFFBBridge - DirectInput force feedback -> XInput rumble bridge
// See XInputFFBBridge.h for an overview.

#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <XInput.h>
#include "PadInput.h"
#include <dinput.h>
#include <math.h>
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <new>
#include <type_traits>

#include "XInputFFBBridge.h"

#pragma comment(lib, "dxguid.lib")

namespace
{
// ---------------------------------------------------------------------------------------------
// constants
// ---------------------------------------------------------------------------------------------
const DWORD  kDirectInput8VtableSize = 11;
const DWORD  kDirectInput7VtableSize = 10;
const DWORD  kDirectInput2VtableSize = 9;
const DWORD  kDirectInputVtableSize  = 8;
const DWORD  kMaxEffects             = 64;
const DWORD  kMaxFormatObjects       = 192;
const LONG   kDefaultRangeMin        = 0;
const LONG   kDefaultRangeMax        = 65535;
const double kPi                     = 3.14159265358979323846;

// predefined DIPROP_* values (MAKEDIPROP(n) == (const GUID*)n)
const UINT_PTR kPropBufferSize = 1;
const UINT_PTR kPropAxisMode   = 2;
const UINT_PTR kPropGranular   = 3;
const UINT_PTR kPropRange      = 4;
const UINT_PTR kPropDeadZone   = 5;
const UINT_PTR kPropSaturation = 6;
const UINT_PTR kPropFFGain     = 7;
const UINT_PTR kPropFFLoad     = 8;
const UINT_PTR kPropAutoCenter = 9;
const UINT_PTR kPropCalMode    = 10;

const DWORD kLegacyJoystickType = 4;  // DIDEVTYPE_JOYSTICK (DirectInput 7 and older)

const GUID kBridgeDeviceGuid   = {0x651D6F40, 0x51C8, 0x4E11, {0x9A, 0x27, 0x8B, 0x31, 0x02, 0x6D, 0xA1, 0x10}};
const GUID kBridgeProductGuid  = {0x9B39E203, 0xA70D, 0x498E, {0xA1, 0x31, 0xE2, 0x92, 0x17, 0xC4, 0x8A, 0x6F}};
const GUID kBridgeFfDriverGuid = {0x790F5C4B, 0x30E3, 0x4B0F, {0x8D, 0x4B, 0x70, 0xA9, 0x5B, 0xD1, 0x2F, 0x88}};

XInputFFBConfig g_config;
bool            g_initialized = false;

// ---------------------------------------------------------------------------------------------
// logging
// ---------------------------------------------------------------------------------------------
SRWLOCK g_logLock = SRWLOCK_INIT;
FILE*   g_logFile = NULL;

void Log(const char* format, ...)
{
	if (!g_config.log)
		return;
	AcquireSRWLockExclusive(&g_logLock);
	if (!g_logFile)
		g_logFile = fopen(g_config.logPath, "w");
	if (g_logFile)
	{
		SYSTEMTIME t;
		GetLocalTime(&t);
		fprintf(g_logFile, "[%02u:%02u:%02u.%03u] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
		va_list args;
		va_start(args, format);
		vfprintf(g_logFile, format, args);
		va_end(args);
		fputc('\n', g_logFile);
		fflush(g_logFile);
	}
	ReleaseSRWLockExclusive(&g_logLock);
}

// ---------------------------------------------------------------------------------------------
// effect classification
// ---------------------------------------------------------------------------------------------
enum EffectKind
{
	kEffectUnsupported = 0,
	kEffectConstant,
	kEffectRamp,
	kEffectPeriodic,
	kEffectCondition,
	kEffectCustom,
};

struct EffectDescription
{
	const GUID* guid;
	EffectKind  kind;
	DWORD       type;
	LPCSTR      nameA;
	LPCWSTR     nameW;
};

const EffectDescription kEffectDescriptions[] = {
	{&GUID_ConstantForce, kEffectConstant, DIEFT_CONSTANTFORCE, "Constant Force", L"Constant Force"},
	{&GUID_RampForce, kEffectRamp, DIEFT_RAMPFORCE, "Ramp Force", L"Ramp Force"},
	{&GUID_Sine, kEffectPeriodic, DIEFT_PERIODIC, "Sine", L"Sine"},
	{&GUID_Square, kEffectPeriodic, DIEFT_PERIODIC, "Square", L"Square"},
	{&GUID_Triangle, kEffectPeriodic, DIEFT_PERIODIC, "Triangle", L"Triangle"},
	{&GUID_SawtoothUp, kEffectPeriodic, DIEFT_PERIODIC, "Sawtooth Up", L"Sawtooth Up"},
	{&GUID_SawtoothDown, kEffectPeriodic, DIEFT_PERIODIC, "Sawtooth Down", L"Sawtooth Down"},
	{&GUID_Spring, kEffectCondition, DIEFT_CONDITION, "Spring", L"Spring"},
	{&GUID_Damper, kEffectCondition, DIEFT_CONDITION, "Damper", L"Damper"},
	{&GUID_Inertia, kEffectCondition, DIEFT_CONDITION, "Inertia", L"Inertia"},
	{&GUID_Friction, kEffectCondition, DIEFT_CONDITION, "Friction", L"Friction"},
	{&GUID_CustomForce, kEffectCustom, DIEFT_CUSTOMFORCE, "Custom Force", L"Custom Force"},
};

const EffectDescription* FindEffect(REFGUID guid)
{
	for (size_t i = 0; i < _countof(kEffectDescriptions); ++i)
		if (IsEqualGUID(guid, *kEffectDescriptions[i].guid))
			return &kEffectDescriptions[i];
	return NULL;
}

DWORD TypeSpecificSize(EffectKind kind)
{
	switch (kind)
	{
	case kEffectConstant:
		return sizeof(DICONSTANTFORCE);
	case kEffectRamp:
		return sizeof(DIRAMPFORCE);
	case kEffectPeriodic:
		return sizeof(DIPERIODIC);
	case kEffectCondition:
		return sizeof(DICONDITION);
	default:
		return 0;
	}
}

// ---------------------------------------------------------------------------------------------
// shared state
// ---------------------------------------------------------------------------------------------
class FakeEffect;

struct FakeDeviceState
{
	DWORD deviceType;
	DWORD gain;
	bool  actuatorsOn;
	bool  paused;
	LONG  rangeMin;
	LONG  rangeMax;
	DWORD formatSize;
	DWORD formatCount;
	DWORD formatOffsets[kMaxFormatObjects];
	DWORD formatTypes[kMaxFormatObjects];
};

SRWLOCK     g_effectLock                = SRWLOCK_INIT;
FakeEffect* g_effects[kMaxEffects]      = {};
DWORD       g_effectCount               = 0;
volatile LONG g_totalEffectsCreated     = 0;
HANDLE      g_rumbleThread              = NULL;
volatile LONG g_rumbleThreadState       = 0;  // 0 = not started, 1 = running, 2 = stopping
SRWLOCK     g_directInputPatchLock      = SRWLOCK_INIT;

// ---------------------------------------------------------------------------------------------
// haptic engine
//
// Everything that wants to vibrate (the game's DirectInput effects and the plugin's console style
// events) is described by a strength (0..1) and a "sharpness" (0 = deep, heavy thump on the big
// low frequency motor, 1 = crisp buzz on the small high frequency motor). Layers are combined with
// a soft (probabilistic) sum instead of a plain add, so several layers build up smoothly and never
// slam into the clip; transients duck the continuous textures so impacts stand out; the result is
// smoothed (instant attack, exponential release) and finally shaped by a per motor response curve
// that lifts low levels over the motors' dead zone so the whole range is usable.
// ---------------------------------------------------------------------------------------------

// millisecond clock with 1 ms resolution (GetTickCount64 only advances every ~16 ms)
double NowMsPrecise()
{
	static LARGE_INTEGER frequency = {};
	if (!frequency.QuadPart)
		QueryPerformanceFrequency(&frequency);
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	return static_cast<double>(counter.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}
ULONGLONG NowMs() { return static_cast<ULONGLONG>(NowMsPrecise()); }

inline float Saturate(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// soft sum: 1 - (1 - a)(1 - b). Equal to a + b for small values, never exceeds 1.
inline void SoftAdd(float& acc, float v) { acc = 1.0f - (1.0f - acc) * (1.0f - Saturate(v)); }

// splits a layer between the motors by sharpness (equal power-ish crossfade)
inline void Route(float strength, float sharpness, float& low, float& high)
{
	if (strength <= 0.0f)
		return;
	const float s = Saturate(sharpness);
	SoftAdd(low, strength * powf(1.0f - s, 0.7f));
	SoftAdd(high, strength * powf(s, 0.7f));
}

// sharpness of a periodic DirectInput effect from its period: 10 ms and faster is a fine buzz,
// 150 ms and slower a heavy shake (log scale in between)
inline float PeriodSharpness(DWORD periodUs)
{
	const double ms = periodUs / 1000.0;
	if (ms <= 10.0)
		return 0.95f;
	if (ms >= 150.0)
		return 0.1f;
	return static_cast<float>(0.95 - 0.85 * (log(ms / 10.0) / log(15.0)));
}

const DWORD kMaxSynthEvents   = 24;
const int   kMaxSynthTextures = 12;
const DWORD kTextureTimeoutMs = 150;

struct SynthEvent
{
	double start;
	float  strength;
	float  sharpness;
	float  attack;   // ms
	float  hold;     // ms
	float  release;  // ms
};

struct SynthTexture
{
	double updated;
	float  strength;
	float  sharpness;
	float  rate;   // modulation rate (Hz)
	float  depth;  // 0 = steady, 1 = fully modulated
	float  noise;  // 0 = regular (sine), 1 = irregular (smoothed random)
};

SRWLOCK      g_synthLock                       = SRWLOCK_INIT;
SynthEvent   g_synthEvents[kMaxSynthEvents]    = {};
SynthTexture g_synthTextures[kMaxSynthTextures] = {};

// per texture oscillator state, only touched by the rumble thread
struct TextureOscillator
{
	double   phase;
	float    noiseFrom;
	float    noiseTo;
	unsigned seed;
};
TextureOscillator g_oscillators[kMaxSynthTextures] = {};

inline float NextRandom(unsigned& seed)
{
	seed = seed * 1664525u + 1013904223u;
	return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f;
}

// envelope: linear attack, hold, then a smooth (quadratic) release
inline float EventEnvelope(const SynthEvent& e, double t)
{
	if (t < 0.0)
		return 0.0f;
	if (t < e.attack)
		return static_cast<float>(t / e.attack);
	t -= e.attack;
	if (t < e.hold)
		return 1.0f;
	t -= e.hold;
	if (t >= e.release)
		return -1.0f;  // finished
	const float x = 1.0f - static_cast<float>(t / e.release);
	return x * x;
}

// console (PS2 style) actuator level sources
const volatile int* g_consoleSources[2] = {NULL, NULL};
float               g_consolePushed     = 0.0f;
double              g_consolePushedAt   = 0.0;
volatile LONG       g_consoleLogged     = 0;
volatile bool       g_consoleSmallMotor = true;

float ReadConsoleLevel(double now)
{
	float level = 0.0f;
	for (int i = 0; i < 2; ++i)
	{
		const volatile int* src = g_consoleSources[i];
		if (!src)
			continue;
		__try
		{
			const float v = static_cast<float>(*src);
			if (v > level)
				level = v;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			g_consoleSources[i] = NULL;
		}
	}
	AcquireSRWLockShared(&g_synthLock);
	if (now - g_consolePushedAt < 200.0 && g_consolePushed > level)
		level = g_consolePushed;
	ReleaseSRWLockShared(&g_synthLock);
	return level < 0.0f ? 0.0f : (level > 255.0f ? 255.0f : level);
}

// the console pads had one actuator level: the big motor follows it, the small motor (an on/off
// motor above half level on the PS2) fades in over the strong part of the range
void ConsoleToMotors(float level, float& low, float& high)
{
	if (level <= 0.0f)
		return;
	const float l = level / 255.0f;
	if (l > low)
		low = l;
	if (!g_consoleSmallMotor)
		return;
	const float span = g_config.smallMotorFull - g_config.smallMotorFrom;
	float       t    = span > 1.0f ? Saturate((level - g_config.smallMotorFrom) / span) : (level >= g_config.smallMotorFrom ? 1.0f : 0.0f);
	t                = t * t * (3.0f - 2.0f * t);
	if (t > high)
		high = t;
}

// mixes the synthetic layers on top of low/high (the game's effects)
void EvaluateSynth(double now, double dtMs, float& low, float& high)
{
	const float console = ReadConsoleLevel(now);
	if (console > 0.0f && InterlockedCompareExchange(&g_consoleLogged, 1, 0) == 0)
		Log("Console rumble level active (first level %.0f / 255)", console);
	ConsoleToMotors(console, low, high);

	float transient = 0.0f;
	float eventLow = 0.0f, eventHigh = 0.0f;

	AcquireSRWLockExclusive(&g_synthLock);
	for (DWORD i = 0; i < kMaxSynthEvents; ++i)
	{
		SynthEvent& e = g_synthEvents[i];
		if (e.strength <= 0.0f)
			continue;
		const float env = EventEnvelope(e, now - e.start);
		if (env < 0.0f)
		{
			e.strength = 0.0f;
			continue;
		}
		const float v = e.strength * env;
		if (v > transient)
			transient = v;
		Route(v, e.sharpness, eventLow, eventHigh);
	}

	SynthTexture textures[kMaxSynthTextures];
	memcpy(textures, g_synthTextures, sizeof(textures));
	ReleaseSRWLockExclusive(&g_synthLock);

	// continuous textures, ducked while a transient plays
	const float duck = 1.0f - 0.55f * transient;
	for (int i = 0; i < kMaxSynthTextures; ++i)
	{
		const SynthTexture& t   = textures[i];
		TextureOscillator&  osc = g_oscillators[i];
		if (!t.updated || now - t.updated > kTextureTimeoutMs || t.strength <= 0.0f)
			continue;
		if (!osc.seed)
			osc.seed = 0x9E3779B9u * static_cast<unsigned>(i + 1);

		float level = t.strength;
		if (t.depth > 0.0f && t.rate > 0.0f)
		{
			osc.phase += t.rate * dtMs / 1000.0;
			while (osc.phase >= 1.0)
			{
				osc.phase -= 1.0;
				osc.noiseFrom = osc.noiseTo;
				osc.noiseTo   = NextRandom(osc.seed);
			}
			const float  p     = static_cast<float>(osc.phase);
			const float  sine  = 0.5f + 0.5f * sinf(p * 6.2831853f);
			const float  s     = p * p * (3.0f - 2.0f * p);
			const float  rnd   = osc.noiseFrom + (osc.noiseTo - osc.noiseFrom) * s;
			const float  wave  = sine + (rnd - sine) * Saturate(t.noise);
			level *= (1.0f - t.depth) + t.depth * wave;
		}
		Route(level * duck, t.sharpness, low, high);
	}

	SoftAdd(low, eventLow);
	SoftAdd(high, eventHigh);
}

void AddSynthEvent(float strength, float sharpness, float attackMs, float holdMs, float releaseMs)
{
	const double now = NowMsPrecise();
	AcquireSRWLockExclusive(&g_synthLock);
	// reuse a finished slot, otherwise replace the weakest one
	DWORD best      = 0;
	float bestLevel = 2.0f;
	for (DWORD i = 0; i < kMaxSynthEvents; ++i)
	{
		const SynthEvent& e = g_synthEvents[i];
		float level         = 0.0f;
		if (e.strength > 0.0f)
		{
			const float env = EventEnvelope(e, now - e.start);
			level           = env < 0.0f ? 0.0f : e.strength * env;
		}
		if (level < bestLevel)
		{
			bestLevel = level;
			best      = i;
		}
	}
	SynthEvent& e = g_synthEvents[best];
	e.start       = now;
	e.strength    = Saturate(strength);
	e.sharpness   = Saturate(sharpness);
	e.attack      = attackMs > 0.5f ? attackMs : 0.5f;
	e.hold        = holdMs > 0.0f ? holdMs : 0.0f;
	e.release     = releaseMs > 1.0f ? releaseMs : 1.0f;
	ReleaseSRWLockExclusive(&g_synthLock);
}

void EnsureRumbleThread();

// ---------------------------------------------------------------------------------------------
// IDirectInputEffect implementation
// ---------------------------------------------------------------------------------------------
class FakeEffect : public IDirectInputEffect
{
  public:
	FakeEffect(FakeDeviceState* ownerState, IUnknown* ownerUnknown, void* ownerIdentity, REFGUID guid, EffectKind kind)
		: references_(1), ownerState_(ownerState), ownerUnknown_(ownerUnknown), ownerIdentity_(ownerIdentity), guid_(guid), kind_(kind),
		  playing_(false), hasEnvelope_(false), duration_(INFINITE), startDelay_(0), gain_(10000), iterations_(1), startedAt_(0), loggedStart_(false)
	{
		ZeroMemory(&constant_, sizeof(constant_));
		ZeroMemory(&ramp_, sizeof(ramp_));
		ZeroMemory(&periodic_, sizeof(periodic_));
		ZeroMemory(&condition_, sizeof(condition_));
		ZeroMemory(&envelope_, sizeof(envelope_));
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, LPVOID* object) override
	{
		if (!object)
			return E_POINTER;
		*object = NULL;
		if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectInputEffect))
		{
			*object = static_cast<IDirectInputEffect*>(this);
			AddRef();
			return S_OK;
		}
		return E_NOINTERFACE;
	}

	ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&references_)); }

	ULONG STDMETHODCALLTYPE Release() override
	{
		const LONG references = InterlockedDecrement(&references_);
		if (references != 0)
			return references < 0 ? 0 : static_cast<ULONG>(references);

		IUnknown* owner = ownerUnknown_;
		AcquireSRWLockExclusive(&g_effectLock);
		for (DWORD i = 0; i < g_effectCount; ++i)
		{
			if (g_effects[i] == this)
			{
				for (DWORD j = i + 1; j < g_effectCount; ++j)
					g_effects[j - 1] = g_effects[j];
				g_effects[--g_effectCount] = NULL;
				break;
			}
		}
		ReleaseSRWLockExclusive(&g_effectLock);
		delete this;
		if (owner)
			owner->Release();
		return 0;
	}

	HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }

	HRESULT STDMETHODCALLTYPE GetEffectGuid(LPGUID guid) override
	{
		if (!guid)
			return DIERR_INVALIDPARAM;
		*guid = guid_;
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetParameters(LPDIEFFECT parameters, DWORD flags) override
	{
		if (!parameters || parameters->dwSize < sizeof(DIEFFECT_DX5))
			return DIERR_INVALIDPARAM;
		AcquireSRWLockShared(&g_effectLock);
		if (flags & DIEP_DURATION)
			parameters->dwDuration = duration_;
		if ((flags & DIEP_STARTDELAY) && parameters->dwSize >= sizeof(DIEFFECT))
			parameters->dwStartDelay = startDelay_;
		if (flags & DIEP_GAIN)
			parameters->dwGain = gain_;
		if (flags & DIEP_ENVELOPE)
		{
			if (hasEnvelope_ && parameters->lpEnvelope && parameters->lpEnvelope->dwSize >= sizeof(DIENVELOPE))
				*parameters->lpEnvelope = envelope_;
			else
				parameters->lpEnvelope = NULL;
		}
		if ((flags & DIEP_TYPESPECIFICPARAMS) && parameters->lpvTypeSpecificParams)
		{
			const DWORD size = TypeSpecificSize(kind_);
			const void* source = TypeSpecificData();
			if (size && source && parameters->cbTypeSpecificParams >= size)
				memcpy(parameters->lpvTypeSpecificParams, source, size);
		}
		ReleaseSRWLockShared(&g_effectLock);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE SetParameters(LPCDIEFFECT parameters, DWORD flags) override
	{
		if (!parameters || parameters->dwSize < sizeof(DIEFFECT_DX5))
			return DIERR_INVALIDPARAM;
		if ((flags & DIEP_ENVELOPE) && parameters->lpEnvelope && parameters->lpEnvelope->dwSize < sizeof(DIENVELOPE))
			return DIERR_INVALIDPARAM;

		AcquireSRWLockExclusive(&g_effectLock);
		if (flags & DIEP_DURATION)
			duration_ = parameters->dwDuration;
		if ((flags & DIEP_STARTDELAY) && parameters->dwSize >= sizeof(DIEFFECT))
			startDelay_ = parameters->dwStartDelay;
		if (flags & DIEP_GAIN)
			gain_ = parameters->dwGain > 10000 ? 10000 : parameters->dwGain;
		if (flags & DIEP_ENVELOPE)
		{
			hasEnvelope_ = parameters->lpEnvelope != NULL;
			if (hasEnvelope_)
				envelope_ = *parameters->lpEnvelope;
		}
		if ((flags & DIEP_TYPESPECIFICPARAMS) && parameters->lpvTypeSpecificParams)
		{
			const DWORD size = TypeSpecificSize(kind_);
			void* target = MutableTypeSpecificData();
			// condition effects may pass one DICONDITION per axis; we only keep the first one
			if (size && target && parameters->cbTypeSpecificParams >= size)
				memcpy(target, parameters->lpvTypeSpecificParams, size);
		}
		ReleaseSRWLockExclusive(&g_effectLock);

		if (flags & DIEP_START)
			return Start(1, 0);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE Start(DWORD iterations, DWORD flags) override
	{
		AcquireSRWLockExclusive(&g_effectLock);
		if (flags & DIES_SOLO)
		{
			for (DWORD i = 0; i < g_effectCount; ++i)
				if (g_effects[i] != this && g_effects[i]->ownerIdentity_ == ownerIdentity_)
					g_effects[i]->playing_ = false;
		}
		iterations_ = iterations ? iterations : 1;
		startedAt_  = NowMs();
		playing_    = true;
		const bool firstStart = !loggedStart_;
		loggedStart_          = true;
		ReleaseSRWLockExclusive(&g_effectLock);
		if (firstStart)
			Log("Effect %p (%s) started for the first time", this, KindName());
		EnsureRumbleThread();
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE Stop() override
	{
		AcquireSRWLockExclusive(&g_effectLock);
		playing_ = false;
		ReleaseSRWLockExclusive(&g_effectLock);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetEffectStatus(LPDWORD status) override
	{
		if (!status)
			return DIERR_INVALIDPARAM;
		AcquireSRWLockShared(&g_effectLock);
		*status = playing_ ? DIEGES_PLAYING : 0;
		ReleaseSRWLockShared(&g_effectLock);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE Download() override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE Unload() override { return Stop(); }
	HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { return DIERR_UNSUPPORTED; }

	const char* KindName() const
	{
		switch (kind_)
		{
		case kEffectConstant:
			return "constant";
		case kEffectRamp:
			return "ramp";
		case kEffectPeriodic:
			return "periodic";
		case kEffectCondition:
			return "condition";
		case kEffectCustom:
			return "custom";
		default:
			return "unknown";
		}
	}

	// --- accessors used by the mixer while holding g_effectLock ---
	void* OwnerIdentity() const { return ownerIdentity_; }
	void  StopUnsafe() { playing_ = false; }

	// Returns the normalized (0..1) strength this effect contributes to the low and high frequency motors.
	void Evaluate(ULONGLONG now, float& low, float& high)
	{
		if (!playing_ || !ownerState_->actuatorsOn || ownerState_->paused)
			return;

		const ULONGLONG elapsedMs = now - startedAt_;
		const ULONGLONG delayMs   = startDelay_ / 1000;
		if (elapsedMs < delayMs)
			return;
		const ULONGLONG elapsedUs = (elapsedMs - delayMs) * 1000;

		const bool infiniteDuration   = duration_ == INFINITE;
		const bool infiniteIterations = iterations_ == INFINITE;
		if (!infiniteDuration && !infiniteIterations && elapsedUs >= static_cast<ULONGLONG>(duration_) * iterations_)
		{
			playing_ = false;
			return;
		}
		const ULONGLONG localUs = (!infiniteDuration && duration_) ? elapsedUs % duration_ : elapsedUs;

		double envelope = 1.0;
		if (hasEnvelope_)
		{
			const ULONGLONG attackUs = envelope_.dwAttackTime;
			const ULONGLONG fadeUs   = envelope_.dwFadeTime;
			if (attackUs && localUs < attackUs)
			{
				const double attackLevel = (envelope_.dwAttackLevel > 10000 ? 10000 : envelope_.dwAttackLevel) / 10000.0;
				envelope *= attackLevel + (1.0 - attackLevel) * (static_cast<double>(localUs) / attackUs);
			}
			if (!infiniteDuration && fadeUs && duration_ > fadeUs && localUs > duration_ - fadeUs)
			{
				const double fadeLevel = (envelope_.dwFadeLevel > 10000 ? 10000 : envelope_.dwFadeLevel) / 10000.0;
				envelope *= 1.0 + (fadeLevel - 1.0) * (static_cast<double>(localUs - (duration_ - fadeUs)) / fadeUs);
			}
		}

		const double deviceGain = (ownerState_->gain > 10000 ? 10000 : ownerState_->gain) / 10000.0;
		const double scale      = envelope * deviceGain * (gain_ / 10000.0) / 10000.0;

		switch (kind_)
		{
		case kEffectConstant:
		case kEffectRamp:
		{
			// steering torque / sustained forces: a light "load" felt in the body of the pad, compressed so a
			// long corner never turns into a constant heavy drone
			double force = constant_.lMagnitude;
			if (kind_ == kEffectRamp)
			{
				const double progress = (infiniteDuration || duration_ == 0) ? 0.0 : static_cast<double>(localUs) / duration_;
				force                  = ramp_.lStart + (ramp_.lEnd - ramp_.lStart) * progress;
			}
			const float weight = kind_ == kEffectRamp ? g_config.rampWeight : g_config.constantWeight;
			const float v      = sqrtf(Clamp01(fabs(force) * scale)) * weight;
			Route(v, 0.3f, low, high);
			break;
		}
		case kEffectPeriodic:
		{
			const DWORD  period    = periodic_.dwPeriod ? periodic_.dwPeriod : 20000;
			double       amplitude = (static_cast<double>(periodic_.dwMagnitude) + fabs(static_cast<double>(periodic_.lOffset))) * scale;
			// slow waves (bumps, kerbs, rev limiter) are reproduced as pulses; faster waves are beyond what a
			// motor can follow and become a texture whose character (motor) follows the frequency
			if (period >= 120000)
			{
				const double phase = fmod(static_cast<double>(localUs) / period + periodic_.dwPhase / 36000.0, 1.0);
				amplitude *= fabs(Wave(phase));
			}
			Route(Clamp01(amplitude) * g_config.periodicWeight, PeriodSharpness(period), low, high);
			break;
		}
		case kEffectCondition:
		{
			if (g_config.conditionWeight <= 0.0f)
				break;
			const double coefficient = (fabs(static_cast<double>(condition_.lPositiveCoefficient)) +
			                            fabs(static_cast<double>(condition_.lNegativeCoefficient))) * 0.5;
			Route(Clamp01(coefficient * scale) * g_config.conditionWeight, 0.2f, low, high);
			break;
		}
		default:
			break;
		}
	}

  private:
	static float Clamp01(double v) { return static_cast<float>(v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v)); }

	double Wave(double phase) const
	{
		if (IsEqualGUID(guid_, GUID_Sine))
			return sin(phase * 2.0 * kPi);
		if (IsEqualGUID(guid_, GUID_Square))
			return phase < 0.5 ? 1.0 : -1.0;
		if (IsEqualGUID(guid_, GUID_Triangle))
			return 1.0 - 4.0 * fabs(phase - 0.5);
		if (IsEqualGUID(guid_, GUID_SawtoothUp))
			return 2.0 * phase - 1.0;
		if (IsEqualGUID(guid_, GUID_SawtoothDown))
			return 1.0 - 2.0 * phase;
		return 1.0;
	}

	const void* TypeSpecificData() const { return const_cast<FakeEffect*>(this)->MutableTypeSpecificData(); }

	void* MutableTypeSpecificData()
	{
		switch (kind_)
		{
		case kEffectConstant:
			return &constant_;
		case kEffectRamp:
			return &ramp_;
		case kEffectPeriodic:
			return &periodic_;
		case kEffectCondition:
			return &condition_;
		default:
			return NULL;
		}
	}

	LONG             references_;
	FakeDeviceState* ownerState_;
	IUnknown*        ownerUnknown_;
	void*            ownerIdentity_;
	GUID             guid_;
	EffectKind       kind_;
	bool             playing_;
	bool             hasEnvelope_;
	DWORD            duration_;
	DWORD            startDelay_;
	DWORD            gain_;
	DWORD            iterations_;
	ULONGLONG        startedAt_;
	bool             loggedStart_;
	DICONSTANTFORCE  constant_;
	DIRAMPFORCE      ramp_;
	DIPERIODIC       periodic_;
	DICONDITION      condition_;
	DIENVELOPE       envelope_;
};

// ---------------------------------------------------------------------------------------------
// ANSI / Unicode traits for the synthetic device
// ---------------------------------------------------------------------------------------------
template <typename Char> void CopyName(Char* target, size_t count, const char* name);
template <> void CopyName<char>(char* target, size_t count, const char* name) { strncpy_s(target, count, name, _TRUNCATE); }
template <> void CopyName<wchar_t>(wchar_t* target, size_t count, const char* name)
{
	size_t i = 0;
	for (; name[i] && i + 1 < count; ++i)
		target[i] = static_cast<wchar_t>(name[i]);
	target[i] = 0;
}

struct DeviceTraitsA
{
	typedef IDirectInputDevice8A           Interface;
	typedef DIDEVICEOBJECTINSTANCEA        ObjectInstance;
	typedef DIDEVICEINSTANCEA              DeviceInstance;
	typedef DIEFFECTINFOA                  EffectInfo;
	typedef LPDIACTIONFORMATA              ActionFormat;
	typedef DIDEVICEIMAGEINFOHEADERA       ImageInfoHeader;
	typedef LPDIENUMDEVICEOBJECTSCALLBACKA EnumObjectsCallback;
	typedef LPDIENUMEFFECTSCALLBACKA       EnumEffectsCallback;
	typedef LPCSTR                         String;
	typedef char                           Char;
	static bool Ansi() { return true; }
};

struct DeviceTraitsW
{
	typedef IDirectInputDevice8W           Interface;
	typedef DIDEVICEOBJECTINSTANCEW        ObjectInstance;
	typedef DIDEVICEINSTANCEW              DeviceInstance;
	typedef DIEFFECTINFOW                  EffectInfo;
	typedef LPDIACTIONFORMATW              ActionFormat;
	typedef DIDEVICEIMAGEINFOHEADERW       ImageInfoHeader;
	typedef LPDIENUMDEVICEOBJECTSCALLBACKW EnumObjectsCallback;
	typedef LPDIENUMEFFECTSCALLBACKW       EnumEffectsCallback;
	typedef LPCWSTR                        String;
	typedef wchar_t                        Char;
	static bool Ansi() { return false; }
};

const char* kDeviceName = "XtendedInput XInput Rumble";

template <typename Traits> void FillDeviceInstance(typename Traits::DeviceInstance& instance, DWORD deviceType)
{
	ZeroMemory(&instance, sizeof(instance));
	instance.dwSize       = sizeof(instance);
	instance.guidInstance = kBridgeDeviceGuid;
	instance.guidProduct  = kBridgeProductGuid;
	instance.dwDevType    = deviceType;
	instance.guidFFDriver = kBridgeFfDriverGuid;
	instance.wUsagePage   = 1;
	instance.wUsage       = 5;
	CopyName<typename Traits::Char>(instance.tszInstanceName, _countof(instance.tszInstanceName), kDeviceName);
	CopyName<typename Traits::Char>(instance.tszProductName, _countof(instance.tszProductName), kDeviceName);
}

template <typename Traits> void FillObject(typename Traits::ObjectInstance& object, DWORD index)
{
	ZeroMemory(&object, sizeof(object));
	object.dwSize     = sizeof(object);
	object.guidType   = index == 0 ? GUID_XAxis : GUID_YAxis;
	object.dwOfs      = index * sizeof(LONG);
	object.dwType     = DIDFT_ABSAXIS | DIDFT_FFACTUATOR | DIDFT_MAKEINSTANCE(index);
	object.dwFlags    = DIDOI_FFACTUATOR | DIDOI_ASPECTPOSITION;
	object.wUsagePage = 1;
	object.wUsage     = index == 0 ? 0x30 : 0x31;
	CopyName<typename Traits::Char>(object.tszName, _countof(object.tszName), index == 0 ? "X Axis" : "Y Axis");
}

template <typename Traits> void FillEffectInfo(typename Traits::EffectInfo& info, const EffectDescription& description)
{
	ZeroMemory(&info, sizeof(info));
	info.dwSize          = sizeof(info);
	info.guid            = *description.guid;
	info.dwEffType       = description.type | DIEFT_FFATTACK | DIEFT_FFFADE | DIEFT_STARTDELAY;
	info.dwStaticParams  = DIEP_ALLPARAMS;
	info.dwDynamicParams = DIEP_ALLPARAMS;
	CopyName<typename Traits::Char>(info.tszName, _countof(info.tszName), description.nameA);
}

DWORD SyntheticDeviceType(bool legacy)
{
	if (legacy)
		return kLegacyJoystickType | ((g_config.reportAsWheel ? 3u /* DIDEVTYPEJOYSTICK_WHEEL */ : 4u /* DIDEVTYPEJOYSTICK_GAMEPAD */) << 8);
	if (g_config.reportAsWheel)
		return DI8DEVTYPE_DRIVING | (DI8DEVTYPEDRIVING_LIMITED << 8);
	return DI8DEVTYPE_GAMEPAD | (DI8DEVTYPEGAMEPAD_STANDARD << 8);
}

// ---------------------------------------------------------------------------------------------
// IDirectInputDevice8 implementation (also serves the DI2/DI7 interfaces, which are vtable prefixes)
// ---------------------------------------------------------------------------------------------
template <typename Traits> class FakeDevice : public Traits::Interface
{
  public:
	explicit FakeDevice(DWORD deviceType) : references_(1)
	{
		ZeroMemory(&state_, sizeof(state_));
		state_.deviceType  = deviceType;
		state_.gain        = 10000;
		state_.actuatorsOn = true;
		state_.rangeMin    = kDefaultRangeMin;
		state_.rangeMax    = kDefaultRangeMax;
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, LPVOID* object) override
	{
		if (!object)
			return E_POINTER;
		*object        = NULL;
		bool supported = IsEqualGUID(iid, IID_IUnknown);
		if (Traits::Ansi())
			supported = supported || IsEqualGUID(iid, IID_IDirectInputDevice8A) || IsEqualGUID(iid, IID_IDirectInputDevice7A) ||
			            IsEqualGUID(iid, IID_IDirectInputDevice2A) || IsEqualGUID(iid, IID_IDirectInputDeviceA);
		else
			supported = supported || IsEqualGUID(iid, IID_IDirectInputDevice8W) || IsEqualGUID(iid, IID_IDirectInputDevice7W) ||
			            IsEqualGUID(iid, IID_IDirectInputDevice2W) || IsEqualGUID(iid, IID_IDirectInputDeviceW);
		if (!supported)
			return E_NOINTERFACE;
		*object = static_cast<typename Traits::Interface*>(this);
		AddRef();
		return S_OK;
	}

	ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&references_)); }

	ULONG STDMETHODCALLTYPE Release() override
	{
		const LONG references = InterlockedDecrement(&references_);
		if (references == 0)
		{
			StopEffects();
			Log("Synthetic device %p released", this);
			delete this;
			return 0;
		}
		return references < 0 ? 0 : static_cast<ULONG>(references);
	}

	HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS caps) override
	{
		if (!caps || caps->dwSize < offsetof(DIDEVCAPS, dwFFSamplePeriod))
			return DIERR_INVALIDPARAM;
		const DWORD size = caps->dwSize;
		DIDEVCAPS   value;
		ZeroMemory(&value, sizeof(value));
		value.dwSize                = size;
		value.dwFlags               = DIDC_ATTACHED | DIDC_EMULATED | DIDC_FORCEFEEDBACK | DIDC_FFATTACK | DIDC_FFFADE | DIDC_STARTDELAY;
		value.dwDevType             = state_.deviceType;
		value.dwAxes                = 2;
		value.dwFFSamplePeriod      = 10000;
		value.dwFFMinTimeResolution = 1000;
		memcpy(caps, &value, size < sizeof(value) ? size : sizeof(value));
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE EnumObjects(typename Traits::EnumObjectsCallback callback, LPVOID context, DWORD flags) override
	{
		if (!callback)
			return DIERR_INVALIDPARAM;
		const DWORD typeFilter = DIDFT_GETTYPE(flags);
		const bool  wantsAxes  = flags == DIDFT_ALL || (typeFilter & DIDFT_AXIS) != 0 || (flags & DIDFT_FFACTUATOR) != 0;
		if (!wantsAxes)
			return DI_OK;
		for (DWORD index = 0; index < 2; ++index)
		{
			typename Traits::ObjectInstance object;
			FillObject<Traits>(object, index);
			if (!callback(&object, context))
				break;
		}
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetProperty(REFGUID property, LPDIPROPHEADER header) override
	{
		const UINT_PTR id = reinterpret_cast<UINT_PTR>(&property);
		if (!header)
			return DIERR_INVALIDPARAM;
		if (id == kPropRange)
		{
			if (header->dwSize < sizeof(DIPROPRANGE))
				return DIERR_INVALIDPARAM;
			DIPROPRANGE* range = reinterpret_cast<DIPROPRANGE*>(header);
			range->lMin        = state_.rangeMin;
			range->lMax        = state_.rangeMax;
			return DI_OK;
		}
		if (id == kPropFFGain || id == kPropFFLoad || id == kPropAutoCenter || id == kPropBufferSize || id == kPropAxisMode ||
		    id == kPropDeadZone || id == kPropSaturation || id == kPropGranular || id == kPropCalMode)
		{
			if (header->dwSize < sizeof(DIPROPDWORD))
				return DIERR_INVALIDPARAM;
			DIPROPDWORD* value = reinterpret_cast<DIPROPDWORD*>(header);
			value->dwData      = 0;
			if (id == kPropFFGain)
				value->dwData = state_.gain;
			else if (id == kPropSaturation)
				value->dwData = 10000;
			else if (id == kPropGranular)
				value->dwData = 1;
			return DI_OK;
		}
		return DIERR_UNSUPPORTED;
	}

	HRESULT STDMETHODCALLTYPE SetProperty(REFGUID property, LPCDIPROPHEADER header) override
	{
		const UINT_PTR id = reinterpret_cast<UINT_PTR>(&property);
		if (!header)
			return DIERR_INVALIDPARAM;
		if (id == kPropRange)
		{
			if (header->dwSize < sizeof(DIPROPRANGE))
				return DIERR_INVALIDPARAM;
			const DIPROPRANGE* range = reinterpret_cast<const DIPROPRANGE*>(header);
			if (range->lMin < range->lMax)
			{
				state_.rangeMin = range->lMin;
				state_.rangeMax = range->lMax;
			}
			return DI_OK;
		}
		if (id == kPropFFGain)
		{
			if (header->dwSize < sizeof(DIPROPDWORD))
				return DIERR_INVALIDPARAM;
			const DWORD gain = reinterpret_cast<const DIPROPDWORD*>(header)->dwData;
			AcquireSRWLockExclusive(&g_effectLock);
			state_.gain = gain > 10000 ? 10000 : gain;
			ReleaseSRWLockExclusive(&g_effectLock);
			return DI_OK;
		}
		if (id <= 0xFFFF)  // every other predefined property is accepted and ignored
			return DI_OK;
		return DIERR_UNSUPPORTED;
	}

	HRESULT STDMETHODCALLTYPE Acquire() override { return DI_OK; }

	HRESULT STDMETHODCALLTYPE Unacquire() override
	{
		StopEffects();
		return DI_OK;
	}

	// Reports a neutral controller: centered axes, released buttons and centered POV hats,
	// so that nothing which might still read this device ever sees phantom input.
	HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD size, LPVOID data) override
	{
		if (!size)
			return DI_OK;
		if (!data)
			return DIERR_INVALIDPARAM;
		ZeroMemory(data, size);
		BYTE*      bytes  = static_cast<BYTE*>(data);
		const LONG center = state_.rangeMin + (state_.rangeMax - state_.rangeMin) / 2;
		if (state_.formatCount)
		{
			for (DWORD i = 0; i < state_.formatCount; ++i)
			{
				const DWORD offset = state_.formatOffsets[i];
				const DWORD type   = state_.formatTypes[i];
				if (offset + sizeof(LONG) > size)
					continue;
				if (type & DIDFT_AXIS)
					*reinterpret_cast<LONG*>(bytes + offset) = center;
				else if (type & DIDFT_POV)
					*reinterpret_cast<DWORD*>(bytes + offset) = 0xFFFFFFFF;
			}
		}
		else if (size >= sizeof(DIJOYSTATE))
		{
			DIJOYSTATE* js = static_cast<DIJOYSTATE*>(data);
			js->lX = js->lY = js->lZ = js->lRx = js->lRy = js->lRz = center;
			for (int i = 0; i < 4; ++i)
				js->rgdwPOV[i] = 0xFFFFFFFF;
		}
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, LPDIDEVICEOBJECTDATA, LPDWORD count, DWORD) override
	{
		if (count)
			*count = 0;
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT format) override
	{
		if (!format || format->dwSize < sizeof(DIDATAFORMAT))
			return DIERR_INVALIDPARAM;
		state_.formatSize  = format->dwDataSize;
		state_.formatCount = 0;
		for (DWORD i = 0; i < format->dwNumObjs && state_.formatCount < kMaxFormatObjects; ++i)
		{
			const DIOBJECTDATAFORMAT& object = format->rgodf[i];
			state_.formatOffsets[state_.formatCount] = object.dwOfs;
			state_.formatTypes[state_.formatCount]   = object.dwType;
			++state_.formatCount;
		}
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DI_OK; }

	HRESULT STDMETHODCALLTYPE GetObjectInfo(typename Traits::ObjectInstance* object, DWORD objectId, DWORD how) override
	{
		if (!object || object->dwSize < offsetof(typename Traits::ObjectInstance, tszName))
			return DIERR_INVALIDPARAM;
		DWORD index = 0;
		if (how == DIPH_BYID)
			index = DIDFT_GETINSTANCE(objectId);
		else if (how == DIPH_BYOFFSET)
			index = objectId / sizeof(LONG);
		else
			return DIERR_UNSUPPORTED;
		if (index > 1)
			return DIERR_OBJECTNOTFOUND;
		const DWORD                     size = object->dwSize;
		typename Traits::ObjectInstance value;
		FillObject<Traits>(value, index);
		value.dwSize = size;
		memcpy(object, &value, size < sizeof(value) ? size : sizeof(value));
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetDeviceInfo(typename Traits::DeviceInstance* instance) override
	{
		if (!instance || instance->dwSize < offsetof(typename Traits::DeviceInstance, tszInstanceName))
			return DIERR_INVALIDPARAM;
		const DWORD                     size = instance->dwSize;
		typename Traits::DeviceInstance value;
		FillDeviceInstance<Traits>(value, state_.deviceType);
		value.dwSize = size;
		memcpy(instance, &value, size < sizeof(value) ? size : sizeof(value));
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }

	HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID guid, LPCDIEFFECT parameters, LPDIRECTINPUTEFFECT* outEffect, LPUNKNOWN outer) override
	{
		if (!outEffect)
			return DIERR_INVALIDPARAM;
		*outEffect = NULL;
		if (outer)
			return CLASS_E_NOAGGREGATION;
		const EffectDescription* description = FindEffect(guid);
		if (!description)
		{
			Log("CreateEffect: unsupported effect GUID requested");
			return DIERR_DEVICENOTREG;
		}

		FakeEffect* effect = new (std::nothrow) FakeEffect(&state_, static_cast<IUnknown*>(this), this, guid, description->kind);
		if (!effect)
			return DIERR_OUTOFMEMORY;
		if (parameters)
		{
			const HRESULT result = effect->SetParameters(parameters, DIEP_ALLPARAMS & ~DIEP_START);
			if (FAILED(result))
			{
				delete effect;
				return result;
			}
		}

		AcquireSRWLockExclusive(&g_effectLock);
		if (g_effectCount >= kMaxEffects)
		{
			ReleaseSRWLockExclusive(&g_effectLock);
			delete effect;
			return DIERR_DEVICEFULL;
		}
		g_effects[g_effectCount++] = effect;
		ReleaseSRWLockExclusive(&g_effectLock);
		AddRef();  // the effect keeps its device alive
		InterlockedIncrement(&g_totalEffectsCreated);
		Log("CreateEffect: %s effect %p created (%s)", effect->KindName(), effect, description->nameA);

		*outEffect = static_cast<IDirectInputEffect*>(effect);
		if (parameters && (parameters->dwFlags & DIEP_START))
			effect->Start(1, 0);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE EnumEffects(typename Traits::EnumEffectsCallback callback, LPVOID context, DWORD type) override
	{
		if (!callback)
			return DIERR_INVALIDPARAM;
		const DWORD filter = DIEFT_GETTYPE(type);
		for (size_t i = 0; i < _countof(kEffectDescriptions); ++i)
		{
			if (filter != DIEFT_ALL && filter != kEffectDescriptions[i].type)
				continue;
			typename Traits::EffectInfo info;
			FillEffectInfo<Traits>(info, kEffectDescriptions[i]);
			if (!callback(&info, context))
				break;
		}
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetEffectInfo(typename Traits::EffectInfo* info, REFGUID guid) override
	{
		if (!info || info->dwSize < offsetof(typename Traits::EffectInfo, tszName))
			return DIERR_INVALIDPARAM;
		const EffectDescription* description = FindEffect(guid);
		if (!description)
			return DIERR_DEVICENOTREG;
		const DWORD                 size = info->dwSize;
		typename Traits::EffectInfo value;
		FillEffectInfo<Traits>(value, *description);
		value.dwSize = size;
		memcpy(info, &value, size < sizeof(value) ? size : sizeof(value));
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE GetForceFeedbackState(LPDWORD state) override
	{
		if (!state)
			return DIERR_INVALIDPARAM;
		AcquireSRWLockShared(&g_effectLock);
		*state = DIGFFS_POWERON | (state_.actuatorsOn ? DIGFFS_ACTUATORSON : DIGFFS_ACTUATORSOFF) | (state_.paused ? DIGFFS_PAUSED : 0);
		bool anyPlaying = false;
		for (DWORD i = 0; i < g_effectCount; ++i)
		{
			DWORD status = 0;
			if (g_effects[i]->OwnerIdentity() == this)
				anyPlaying = true;
			(void)status;
		}
		*state |= anyPlaying ? 0 : DIGFFS_EMPTY;
		ReleaseSRWLockShared(&g_effectLock);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD command) override
	{
		AcquireSRWLockExclusive(&g_effectLock);
		switch (command)
		{
		case DISFFC_RESET:
		case DISFFC_STOPALL:
			StopEffectsLocked();
			state_.paused = false;
			break;
		case DISFFC_PAUSE:
			state_.paused = true;
			break;
		case DISFFC_CONTINUE:
			state_.paused = false;
			break;
		case DISFFC_SETACTUATORSON:
			state_.actuatorsOn = true;
			break;
		case DISFFC_SETACTUATORSOFF:
			state_.actuatorsOn = false;
			break;
		default:
			break;
		}
		ReleaseSRWLockExclusive(&g_effectLock);
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK callback, LPVOID context, DWORD) override
	{
		if (!callback)
			return DIERR_INVALIDPARAM;
		FakeEffect* snapshot[kMaxEffects] = {};
		DWORD       count                 = 0;
		AcquireSRWLockShared(&g_effectLock);
		for (DWORD i = 0; i < g_effectCount; ++i)
		{
			if (g_effects[i]->OwnerIdentity() == this)
			{
				g_effects[i]->AddRef();
				snapshot[count++] = g_effects[i];
			}
		}
		ReleaseSRWLockShared(&g_effectLock);
		BOOL keepGoing = DIENUM_CONTINUE;
		for (DWORD i = 0; i < count; ++i)
		{
			if (keepGoing)
				keepGoing = callback(static_cast<IDirectInputEffect*>(snapshot[i]), context);
			snapshot[i]->Release();
		}
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE Poll() override { return DI_NOEFFECT; }

	HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD, LPCDIDEVICEOBJECTDATA, LPDWORD count, DWORD) override
	{
		if (count)
			*count = 0;
		return DI_OK;
	}

	HRESULT STDMETHODCALLTYPE EnumEffectsInFile(typename Traits::String, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD) override { return DI_OK; }
	HRESULT STDMETHODCALLTYPE WriteEffectToFile(typename Traits::String, DWORD, LPDIFILEEFFECT, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE BuildActionMap(typename Traits::ActionFormat, typename Traits::String, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE SetActionMap(typename Traits::ActionFormat, typename Traits::String, DWORD) override { return DIERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE GetImageInfo(typename Traits::ImageInfoHeader*) override { return DIERR_UNSUPPORTED; }

  private:
	void StopEffectsLocked()
	{
		for (DWORD i = 0; i < g_effectCount; ++i)
			if (g_effects[i]->OwnerIdentity() == this)
				g_effects[i]->StopUnsafe();
	}

	void StopEffects()
	{
		AcquireSRWLockExclusive(&g_effectLock);
		StopEffectsLocked();
		ReleaseSRWLockExclusive(&g_effectLock);
	}

	LONG            references_;
	FakeDeviceState state_;
};

typedef FakeDevice<DeviceTraitsA> FakeDeviceA;
typedef FakeDevice<DeviceTraitsW> FakeDeviceW;

void* CreateFakeDevice(bool ansi, bool legacy)
{
	const DWORD type   = SyntheticDeviceType(legacy);
	void*       device = ansi ? static_cast<void*>(new (std::nothrow) FakeDeviceA(type)) : static_cast<void*>(new (std::nothrow) FakeDeviceW(type));
	Log("Synthetic force feedback %s created (%s, %s)", g_config.reportAsWheel ? "wheel" : "gamepad", ansi ? "ANSI" : "Unicode",
	    legacy ? "DirectInput 7" : "DirectInput 8");
	return device;
}

// ---------------------------------------------------------------------------------------------
// IDirectInput(8) proxy
//
// The game receives a small proxy object instead of the real IDirectInput interface. Hooking the
// real object is not safe: dinput.dll / dinput8.dll validate the interface vtable pointer on every
// call (swapping it makes CreateDevice(GUID_SysKeyboard) fail), and wrappers such as XInputPlus
// patch the shared vtable in place too, so patching it ourselves creates hook loops.
// The proxy forwards every call to the untouched real object.
// ---------------------------------------------------------------------------------------------
struct DirectInputProxy
{
	void** vtable;  // must stay first; forward thunks rely on 'real' being at +4
	void*  real;
	DWORD  methodCount;
	bool   ansi;
	bool   legacy;
};

typedef HRESULT(STDMETHODCALLTYPE* QueryInterfaceFn)(void*, REFIID, LPVOID*);
typedef ULONG(STDMETHODCALLTYPE* ReleaseFn)(void*);
typedef HRESULT(STDMETHODCALLTYPE* CreateDeviceFn)(void*, REFGUID, LPVOID*, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* CreateDeviceExFn)(void*, REFGUID, REFIID, LPVOID*, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* EnumDevicesFn)(void*, DWORD, LPVOID, LPVOID, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* GetDeviceStatusFn)(void*, REFGUID);
typedef HRESULT(WINAPI* DirectInput8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
typedef HRESULT(WINAPI* DirectInputCreateFn)(HINSTANCE, DWORD, LPVOID*, LPUNKNOWN);

DirectInput8CreateFn g_originalDirectInput8Create = NULL;
DirectInputCreateFn  g_originalDirectInputCreateA = NULL;

inline DirectInputProxy* ProxyFromObject(void* object) { return reinterpret_cast<DirectInputProxy*>(object); }

template <typename T> T Original(DirectInputProxy* proxy, DWORD index) { return reinterpret_cast<T>((*reinterpret_cast<void***>(proxy->real))[index]); }

// stdcall forwarders: replace 'this' (proxy) with the real object and jump to the real method
#define DI_FORWARD_THUNK(n)                                                                                                                  \
	__declspec(naked) void ForwardThunk##n()                                                                                                 \
	{                                                                                                                                        \
		__asm mov eax, [esp + 4] __asm mov eax, [eax + 4] __asm mov [esp + 4], eax __asm mov ecx, [eax] __asm jmp dword ptr[ecx + (n * 4)] \
	}
DI_FORWARD_THUNK(1)
DI_FORWARD_THUNK(6)
DI_FORWARD_THUNK(7)
DI_FORWARD_THUNK(8)
DI_FORWARD_THUNK(9)
DI_FORWARD_THUNK(10)
#undef DI_FORWARD_THUNK

bool IsGameControllerType(DWORD devType, bool legacy)
{
	const DWORD type = GET_DIDEVICE_TYPE(devType);
	if (legacy)
		return type == kLegacyJoystickType;
	return type >= DI8DEVTYPE_JOYSTICK && type <= DI8DEVTYPE_SUPPLEMENTAL;
}

bool IsGameControllerClass(DWORD deviceClass, bool legacy)
{
	if (legacy)
		return deviceClass == 4 /* DIDEVTYPE_JOYSTICK */ || deviceClass == 0;
	return deviceClass == DI8DEVCLASS_GAMECTRL || deviceClass == DI8DEVCLASS_ALL;
}

template <typename Callback, typename Instance> struct EnumFilterContext
{
	Callback callback;
	LPVOID   context;
	bool     legacy;
	bool     stopped;
};

template <typename Callback, typename Instance> BOOL CALLBACK FilterEnumCallback(const Instance* instance, LPVOID context)
{
	EnumFilterContext<Callback, Instance>* filter = reinterpret_cast<EnumFilterContext<Callback, Instance>*>(context);
	if (!filter || !instance)
		return DIENUM_STOP;
	if (g_config.hidePhysicalDevices && IsGameControllerType(instance->dwDevType, filter->legacy))
		return DIENUM_CONTINUE;
	const BOOL keepGoing = filter->callback(instance, filter->context);
	if (!keepGoing)
		filter->stopped = true;
	return keepGoing;
}

volatile LONG g_enumLogCount = 0;

HRESULT STDMETHODCALLTYPE EnumDevicesHook(void* self, DWORD deviceClass, LPVOID callback, LPVOID context, DWORD flags)
{
	DirectInputProxy* proxy    = ProxyFromObject(self);
	EnumDevicesFn     original = Original<EnumDevicesFn>(proxy, 4);
	if (!callback || !IsGameControllerClass(deviceClass, proxy->legacy))
		return original(proxy->real, deviceClass, callback, context, flags);

	// offer the synthetic force feedback controller first so it becomes channel 0
	BOOL keepGoing = DIENUM_CONTINUE;
	if (proxy->ansi)
	{
		DIDEVICEINSTANCEA instance;
		FillDeviceInstance<DeviceTraitsA>(instance, SyntheticDeviceType(proxy->legacy));
		keepGoing = reinterpret_cast<LPDIENUMDEVICESCALLBACKA>(callback)(&instance, context);
	}
	else
	{
		DIDEVICEINSTANCEW instance;
		FillDeviceInstance<DeviceTraitsW>(instance, SyntheticDeviceType(proxy->legacy));
		keepGoing = reinterpret_cast<LPDIENUMDEVICESCALLBACKW>(callback)(&instance, context);
	}
	if (InterlockedIncrement(&g_enumLogCount) <= 8)
		Log("EnumDevices(class %u, flags 0x%X): synthetic controller offered, physical controllers %s", deviceClass, flags,
		    g_config.hidePhysicalDevices ? "hidden" : "passed through");
	if (!keepGoing)
		return DI_OK;

	if (proxy->ansi)
	{
		EnumFilterContext<LPDIENUMDEVICESCALLBACKA, DIDEVICEINSTANCEA> filter = {reinterpret_cast<LPDIENUMDEVICESCALLBACKA>(callback), context,
		                                                                         proxy->legacy, false};
		return original(proxy->real, deviceClass, reinterpret_cast<LPVOID>(&FilterEnumCallback<LPDIENUMDEVICESCALLBACKA, DIDEVICEINSTANCEA>), &filter,
		                flags);
	}
	EnumFilterContext<LPDIENUMDEVICESCALLBACKW, DIDEVICEINSTANCEW> filter = {reinterpret_cast<LPDIENUMDEVICESCALLBACKW>(callback), context, proxy->legacy,
	                                                                         false};
	return original(proxy->real, deviceClass, reinterpret_cast<LPVOID>(&FilterEnumCallback<LPDIENUMDEVICESCALLBACKW, DIDEVICEINSTANCEW>), &filter, flags);
}

bool WantsSyntheticDevice(REFGUID guid) { return IsEqualGUID(guid, kBridgeDeviceGuid) || IsEqualGUID(guid, GUID_Joystick); }

HRESULT STDMETHODCALLTYPE CreateDeviceHook(void* self, REFGUID guid, LPVOID* device, LPUNKNOWN outer)
{
	DirectInputProxy* proxy = ProxyFromObject(self);
	if (!WantsSyntheticDevice(guid))
		return Original<CreateDeviceFn>(proxy, 3)(proxy->real, guid, device, outer);
	if (!device)
		return DIERR_INVALIDPARAM;
	*device = CreateFakeDevice(proxy->ansi, proxy->legacy);
	return *device ? DI_OK : DIERR_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE CreateDeviceExHook(void* self, REFGUID guid, REFIID iid, LPVOID* device, LPUNKNOWN outer)
{
	DirectInputProxy* proxy = ProxyFromObject(self);
	if (!WantsSyntheticDevice(guid))
		return Original<CreateDeviceExFn>(proxy, 9)(proxy->real, guid, iid, device, outer);
	if (!device)
		return DIERR_INVALIDPARAM;
	*device = CreateFakeDevice(proxy->ansi, proxy->legacy);
	return *device ? DI_OK : DIERR_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE GetDeviceStatusHook(void* self, REFGUID guid)
{
	DirectInputProxy* proxy = ProxyFromObject(self);
	if (IsEqualGUID(guid, kBridgeDeviceGuid))
		return DI_OK;
	return Original<GetDeviceStatusFn>(proxy, 5)(proxy->real, guid);
}

ULONG STDMETHODCALLTYPE ReleaseHook(void* self)
{
	DirectInputProxy* proxy = ProxyFromObject(self);
	const ULONG       count = Original<ReleaseFn>(proxy, 2)(proxy->real);
	if (count == 0)
		delete proxy;
	return count;
}

HRESULT STDMETHODCALLTYPE QueryInterfaceHook(void* self, REFIID iid, LPVOID* object);

void* g_proxyVtable8[kDirectInput8VtableSize] = {
	reinterpret_cast<void*>(&QueryInterfaceHook), reinterpret_cast<void*>(&ForwardThunk1), reinterpret_cast<void*>(&ReleaseHook),
	reinterpret_cast<void*>(&CreateDeviceHook),   reinterpret_cast<void*>(&EnumDevicesHook), reinterpret_cast<void*>(&GetDeviceStatusHook),
	reinterpret_cast<void*>(&ForwardThunk6),      reinterpret_cast<void*>(&ForwardThunk7), reinterpret_cast<void*>(&ForwardThunk8),
	reinterpret_cast<void*>(&ForwardThunk9),      reinterpret_cast<void*>(&ForwardThunk10)};

void* g_proxyVtableLegacy[kDirectInput8VtableSize] = {
	reinterpret_cast<void*>(&QueryInterfaceHook), reinterpret_cast<void*>(&ForwardThunk1), reinterpret_cast<void*>(&ReleaseHook),
	reinterpret_cast<void*>(&CreateDeviceHook),   reinterpret_cast<void*>(&EnumDevicesHook), reinterpret_cast<void*>(&GetDeviceStatusHook),
	reinterpret_cast<void*>(&ForwardThunk6),      reinterpret_cast<void*>(&ForwardThunk7), reinterpret_cast<void*>(&ForwardThunk8),
	reinterpret_cast<void*>(&CreateDeviceExHook), reinterpret_cast<void*>(&ForwardThunk10)};

void* WrapDirectInput(void* real, bool ansi, bool legacy, DWORD methodCount)
{
	if (!real)
		return real;
	DirectInputProxy* proxy = new (std::nothrow) DirectInputProxy;
	if (!proxy)
		return real;
	proxy->vtable      = legacy ? g_proxyVtableLegacy : g_proxyVtable8;
	proxy->real        = real;
	proxy->methodCount = methodCount;
	proxy->ansi        = ansi;
	proxy->legacy      = legacy;
	Log("DirectInput object %p wrapped by proxy %p (%s, %s, %u methods)", real, proxy, ansi ? "ANSI" : "Unicode", legacy ? "legacy" : "DI8", methodCount);
	return proxy;
}

DWORD VtableSizeForIid(REFIID iid, bool& ansi)
{
	ansi = true;
	if (IsEqualGUID(iid, IID_IDirectInput8A))
		return kDirectInput8VtableSize;
	if (IsEqualGUID(iid, IID_IDirectInput7A))
		return kDirectInput7VtableSize;
	if (IsEqualGUID(iid, IID_IDirectInput2A))
		return kDirectInput2VtableSize;
	if (IsEqualGUID(iid, IID_IDirectInputA))
		return kDirectInputVtableSize;
	ansi = false;
	if (IsEqualGUID(iid, IID_IDirectInput8W))
		return kDirectInput8VtableSize;
	if (IsEqualGUID(iid, IID_IDirectInput7W))
		return kDirectInput7VtableSize;
	if (IsEqualGUID(iid, IID_IDirectInput2W))
		return kDirectInput2VtableSize;
	if (IsEqualGUID(iid, IID_IDirectInputW))
		return kDirectInputVtableSize;
	return 0;
}

HRESULT STDMETHODCALLTYPE QueryInterfaceHook(void* self, REFIID iid, LPVOID* object)
{
	DirectInputProxy* proxy  = ProxyFromObject(self);
	const HRESULT     result = Original<QueryInterfaceFn>(proxy, 0)(proxy->real, iid, object);
	if (SUCCEEDED(result) && object && *object)
	{
		bool        ansi  = true;
		const DWORD count = VtableSizeForIid(iid, ansi);
		if (count)
		{
			if (*object == proxy->real && ansi == proxy->ansi && count == proxy->methodCount)
				*object = self;  // reference already taken on the real object
			else
				*object = WrapDirectInput(*object, ansi, count < kDirectInput8VtableSize, count);
		}
	}
	return result;
}

DWORD LegacyMethodCount(DWORD version)
{
	if (version >= 0x0700)
		return kDirectInput7VtableSize;
	if (version >= 0x0500)
		return kDirectInput2VtableSize;
	return kDirectInputVtableSize;
}

HRESULT WINAPI DirectInput8CreateHook(HINSTANCE instance, DWORD version, REFIID iid, LPVOID* out, LPUNKNOWN outer)
{
	if (!g_originalDirectInput8Create)
		return DIERR_NOTINITIALIZED;
	const HRESULT result = g_originalDirectInput8Create(instance, version, iid, out, outer);
	Log("DirectInput8Create(version 0x%X) -> 0x%08X", version, result);
	if (SUCCEEDED(result) && out && *out && !outer)
	{
		if (IsEqualGUID(iid, IID_IDirectInput8A))
			*out = WrapDirectInput(*out, true, false, kDirectInput8VtableSize);
		else if (IsEqualGUID(iid, IID_IDirectInput8W))
			*out = WrapDirectInput(*out, false, false, kDirectInput8VtableSize);
	}
	return result;
}

HRESULT WINAPI DirectInputCreateAHook(HINSTANCE instance, DWORD version, LPVOID* out, LPUNKNOWN outer)
{
	if (!g_originalDirectInputCreateA)
		return DIERR_NOTINITIALIZED;
	const HRESULT result = g_originalDirectInputCreateA(instance, version, out, outer);
	Log("DirectInputCreateA(version 0x%X) -> 0x%08X", version, result);
	if (SUCCEEDED(result) && out && *out && !outer)
		*out = WrapDirectInput(*out, true, true, LegacyMethodCount(version));
	return result;
}

// ---------------------------------------------------------------------------------------------
// import table patching (main executable only)
// ---------------------------------------------------------------------------------------------
bool PatchImport(const char* moduleName, const char* functionName, void* replacement, void** original)
{
	BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleA(NULL));
	if (!base)
		return false;
	IMAGE_DOS_HEADER* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
		return false;
	IMAGE_NT_HEADERS32* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE)
		return false;
	const IMAGE_DATA_DIRECTORY directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!directory.VirtualAddress)
		return false;

	// executables without an import name table (OriginalFirstThunk == 0, e.g. NFSC.exe) only keep
	// resolved addresses at runtime, so those slots are matched by address instead of by name
	HMODULE     module   = GetModuleHandleA(moduleName);
	void* const resolved = module ? reinterpret_cast<void*>(GetProcAddress(module, functionName)) : NULL;

	bool                     patched    = false;
	IMAGE_IMPORT_DESCRIPTOR* descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
	for (; descriptor->Name; ++descriptor)
	{
		if (_stricmp(reinterpret_cast<const char*>(base + descriptor->Name), moduleName) != 0)
			continue;
		if (!descriptor->FirstThunk)
			continue;
		IMAGE_THUNK_DATA32* names = descriptor->OriginalFirstThunk ? reinterpret_cast<IMAGE_THUNK_DATA32*>(base + descriptor->OriginalFirstThunk) : NULL;
		IMAGE_THUNK_DATA32* slots = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + descriptor->FirstThunk);
		for (; slots->u1.Function; ++slots)
		{
			void* current = reinterpret_cast<void*>(slots->u1.Function);
			bool  match   = false;
			if (names)
			{
				if (!names->u1.AddressOfData)
					break;
				if (!IMAGE_SNAP_BY_ORDINAL32(names->u1.Ordinal))
				{
					IMAGE_IMPORT_BY_NAME* import = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
					match                        = strcmp(reinterpret_cast<const char*>(import->Name), functionName) == 0;
				}
				++names;
			}
			else
				match = resolved && (current == resolved || current == replacement);
			if (!match)
				continue;
			if (current != replacement)
			{
				if (original && !*original)
					*original = current;
				DWORD oldProtection = 0;
				if (!VirtualProtect(&slots->u1.Function, sizeof(DWORD), PAGE_EXECUTE_READWRITE, &oldProtection))
					continue;
				slots->u1.Function = reinterpret_cast<DWORD>(replacement);
				VirtualProtect(&slots->u1.Function, sizeof(DWORD), oldProtection, &oldProtection);
			}
			patched = true;
		}
	}
	return patched;
}

// ---------------------------------------------------------------------------------------------
// rumble output
// ---------------------------------------------------------------------------------------------
bool GameHasFocus()
{
	HWND foreground = GetForegroundWindow();
	if (!foreground)
		return false;
	DWORD process = 0;
	GetWindowThreadProcessId(foreground, &process);
	return process == GetCurrentProcessId();
}

void SetMotors(DWORD userIndex, WORD left, WORD right)
{
	XINPUT_VIBRATION vibration;
	vibration.wLeftMotorSpeed  = left;
	vibration.wRightMotorSpeed = right;
	PadSetState(userIndex, &vibration);
}

DWORD FindUserIndex()
{
	if (g_config.userIndex >= 0 && g_config.userIndex < XUSER_MAX_COUNT)
	{
		XINPUT_STATE state;
		return PadGetState(static_cast<DWORD>(g_config.userIndex), &state) == ERROR_SUCCESS ? static_cast<DWORD>(g_config.userIndex) : XUSER_MAX_COUNT;
	}
	for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
	{
		XINPUT_STATE state;
		if (PadGetState(i, &state) == ERROR_SUCCESS)
			return i;
	}
	return XUSER_MAX_COUNT;
}

volatile LONG g_lastUserIndex = XUSER_MAX_COUNT;

// trigger haptics posted by the modern rumble engine (0..1); passed on while they are fresh
volatile float  g_triggerLeft  = 0.0f;
volatile float  g_triggerRight = 0.0f;
volatile double g_triggerAt    = -1.0e9;

// perceptual response of a rumble motor: below its start threshold an ERM motor does not spin at
// all, and its felt intensity grows faster than linearly at the bottom of the range
inline float MotorCurve(float v, float start)
{
	if (v <= 0.002f)
		return 0.0f;
	const float gamma = g_config.motorCurve > 0.2f ? g_config.motorCurve : 0.2f;
	return Saturate(start + (1.0f - start) * powf(Saturate(v), gamma));
}

// releases follow this time constant so a fading layer never cuts off abruptly
inline float Smooth(float current, float target, double dtMs, float releaseMs)
{
	if (target >= current)
		return target;
	const float k = 1.0f - expf(static_cast<float>(-dtMs / releaseMs));
	return current + (target - current) * k;
}

DWORD WINAPI RumbleThreadProc(LPVOID)
{
	DWORD  userIndex   = XUSER_MAX_COUNT;
	double lastScan    = 0.0;
	double lastWrite   = 0.0;
	double lastTick    = NowMsPrecise();
	WORD   lastLeft    = 0;
	WORD   lastRight   = 0;
	float  smoothLow   = 0.0f;
	float  smoothHigh  = 0.0f;
	bool   loggedFirst = false;

	// ~250 Hz update: a high resolution waitable timer when available (Windows 10 1803+),
	// otherwise Sleep with a 1 ms system timer resolution
	HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
	typedef UINT(WINAPI * TimePeriodFn)(UINT);
	HMODULE      winmm      = NULL;
	TimePeriodFn timeEnd    = NULL;
	if (!timer)
	{
		winmm = LoadLibraryA("winmm.dll");
		if (winmm)
		{
			TimePeriodFn timeBegin = reinterpret_cast<TimePeriodFn>(GetProcAddress(winmm, "timeBeginPeriod"));
			timeEnd                = reinterpret_cast<TimePeriodFn>(GetProcAddress(winmm, "timeEndPeriod"));
			if (timeBegin)
				timeBegin(1);
		}
	}

	while (InterlockedCompareExchange(&g_rumbleThreadState, 1, 1) == 1)
	{
		const double now  = NowMsPrecise();
		double       dtMs = now - lastTick;
		if (dtMs > 50.0)
			dtMs = 50.0;
		lastTick = now;

		if (userIndex >= XUSER_MAX_COUNT || now - lastScan > 1000.0)
		{
			const DWORD found = FindUserIndex();
			if (found != userIndex && userIndex < XUSER_MAX_COUNT)
				SetMotors(userIndex, 0, 0);
			if (found != userIndex)
				Log("Rumble output -> %s controller %d", PadInput_BackendName(), found < XUSER_MAX_COUNT ? static_cast<int>(found) : -1);
			userIndex = found;
			InterlockedExchange(&g_lastUserIndex, static_cast<LONG>(userIndex));
			lastScan  = now;
			lastWrite = 0.0;
		}

		float low = 0.0f, high = 0.0f;
		const ULONGLONG nowMs = static_cast<ULONGLONG>(now);
		AcquireSRWLockExclusive(&g_effectLock);
		for (DWORD i = 0; i < g_effectCount; ++i)
			g_effects[i]->Evaluate(nowMs, low, high);
		ReleaseSRWLockExclusive(&g_effectLock);
		EvaluateSynth(now, dtMs, low, high);

		const bool silent = g_config.stopWhenUnfocused && !GameHasFocus();
		if (silent)
			low = high = 0.0f;

		// trigger haptics: refreshed while a race runs, so the backend keeps the trigger effects on;
		// left alone they go stale and switch off (pause, menus, unfocused)
		if (userIndex < XUSER_MAX_COUNT && !silent && now - g_triggerAt < 150.0)
			PadInput_SetTriggers(userIndex, g_triggerLeft * g_config.gain, g_triggerRight * g_config.gain);

		// smoothing: the big motor has more inertia, let it fade a little slower
		smoothLow  = Smooth(smoothLow, low, dtMs, 55.0f);
		smoothHigh = Smooth(smoothHigh, high, dtMs, 35.0f);

		float outLow  = MotorCurve(smoothLow * g_config.gain * g_config.leftMotorScale, g_config.lowMotorStart);
		float outHigh = MotorCurve(smoothHigh * g_config.gain * g_config.rightMotorScale, g_config.highMotorStart);
		if (outLow < g_config.minimumOutput)
			outLow = 0.0f;
		if (outHigh < g_config.minimumOutput)
			outHigh = 0.0f;

		const WORD left  = static_cast<WORD>(outLow * 65535.0f);
		const WORD right = static_cast<WORD>(outHigh * 65535.0f);
		// write when the level moved noticeably (or periodically to recover from a reset pad)
		const bool changed = abs(static_cast<int>(left) - static_cast<int>(lastLeft)) > 96 ||
		                     abs(static_cast<int>(right) - static_cast<int>(lastRight)) > 96 ||
		                     ((left == 0) != (lastLeft == 0)) || ((right == 0) != (lastRight == 0));
		if (userIndex < XUSER_MAX_COUNT && ((changed && now - lastWrite >= 4.0) || now - lastWrite > 250.0))
		{
			SetMotors(userIndex, left, right);
			if (!loggedFirst && (left || right))
			{
				Log("First rumble output: left %u, right %u", left, right);
				loggedFirst = true;
			}
			lastLeft  = left;
			lastRight = right;
			lastWrite = now;
		}

		if (timer)
		{
			LARGE_INTEGER due;
			due.QuadPart = -40000;  // 4 ms
			SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
			WaitForSingleObject(timer, 20);
		}
		else
			Sleep(4);
	}

	if (userIndex < XUSER_MAX_COUNT)
		SetMotors(userIndex, 0, 0);
	if (timer)
		CloseHandle(timer);
	if (timeEnd)
		timeEnd(1);
	return 0;
}

void EnsureRumbleThread()
{
	if (InterlockedCompareExchange(&g_rumbleThreadState, 1, 0) != 0)
		return;
	g_rumbleThread = CreateThread(NULL, 0, RumbleThreadProc, NULL, 0, NULL);
	if (!g_rumbleThread)
		InterlockedExchange(&g_rumbleThreadState, 0);
}

void AtExitStopMotors()
{
	const LONG index = InterlockedCompareExchange(&g_lastUserIndex, 0, 0);
	InterlockedExchange(&g_rumbleThreadState, 2);
	if (index >= 0 && index < XUSER_MAX_COUNT)
		SetMotors(static_cast<DWORD>(index), 0, 0);
}

}  // namespace

bool XInputFFB_Init(const XInputFFBConfig& config)
{
	if (g_initialized)
		return true;
	g_config = config;
	if (!g_config.enabled)
		return false;
	g_initialized = true;

	Log("XtendedInput XInput rumble bridge starting (gain %.2f, constant %.2f, periodic %.2f, condition %.2f, curve %.2f, motor start %.2f/%.2f, small motor %.0f-%.0f, hide physical %d)",
	    g_config.gain, g_config.constantWeight, g_config.periodicWeight, g_config.conditionWeight, g_config.motorCurve, g_config.lowMotorStart,
	    g_config.highMotorStart, g_config.smallMotorFrom, g_config.smallMotorFull, g_config.hidePhysicalDevices ? 1 : 0);

	atexit(AtExitStopMotors);
	if (!g_config.hookDirectInput)
	{
		Log("DirectInput hooks disabled - synthetic rumble only");
		return true;
	}

	void*      original8  = NULL;
	void*      originalA  = NULL;
	const bool patched8   = PatchImport("dinput8.dll", "DirectInput8Create", reinterpret_cast<void*>(&DirectInput8CreateHook), &original8);
	const bool patchedOld = PatchImport("dinput.dll", "DirectInputCreateA", reinterpret_cast<void*>(&DirectInputCreateAHook), &originalA);
	if (original8)
		g_originalDirectInput8Create = reinterpret_cast<DirectInput8CreateFn>(original8);
	if (originalA)
		g_originalDirectInputCreateA = reinterpret_cast<DirectInputCreateFn>(originalA);
	Log("Import hooks: DirectInput8Create %s, DirectInputCreateA %s", patched8 ? "patched" : "not imported", patchedOld ? "patched" : "not imported");

	return patched8 || patchedOld;
}

void XInputFFB_Shutdown()
{
	if (InterlockedCompareExchange(&g_rumbleThreadState, 2, 1) == 1 && g_rumbleThread)
	{
		WaitForSingleObject(g_rumbleThread, 200);
		CloseHandle(g_rumbleThread);
		g_rumbleThread = NULL;
	}
	AtExitStopMotors();
}

unsigned int XInputFFB_GetEffectCount() { return static_cast<unsigned int>(InterlockedCompareExchange(&g_totalEffectsCreated, 0, 0)); }

void XInputFFB_Log(const char* message) { Log("%s", message ? message : ""); }

void XInputFFB_Triggers(float left, float right)
{
	g_triggerLeft  = _finite(left) && left > 0.0f ? (left < 1.0f ? left : 1.0f) : 0.0f;
	g_triggerRight = _finite(right) && right > 0.0f ? (right < 1.0f ? right : 1.0f) : 0.0f;
	g_triggerAt    = NowMsPrecise();
	EnsureRumbleThread();
}

void XInputFFB_SetConsoleLevelSource(const volatile int* port0, const volatile int* port1)
{
	if (!g_initialized)
		return;
	g_consoleSources[0] = port0;
	g_consoleSources[1] = port1;
	if (port0 || port1)
		EnsureRumbleThread();
}

void XInputFFB_ConsoleLevel(float level)
{
	if (!g_initialized)
		return;
	AcquireSRWLockExclusive(&g_synthLock);
	g_consolePushed   = level;
	g_consolePushedAt = NowMsPrecise();
	ReleaseSRWLockExclusive(&g_synthLock);
	if (level > 0.0f)
		EnsureRumbleThread();
}

void XInputFFB_SetConsoleSmallMotor(bool enabled) { g_consoleSmallMotor = enabled; }

void XInputFFB_Event(float strength, float sharpness, float attackMs, float holdMs, float releaseMs)
{
	if (!g_initialized || strength <= 0.0f)
		return;
	AddSynthEvent(strength, sharpness, attackMs, holdMs, releaseMs);
	EnsureRumbleThread();
}

void XInputFFB_Texture(int id, float strength, float sharpness, float rateHz, float depth, float noise)
{
	if (!g_initialized || id < 0 || id >= kMaxSynthTextures)
		return;
	AcquireSRWLockExclusive(&g_synthLock);
	SynthTexture& t = g_synthTextures[id];
	t.updated       = NowMsPrecise();
	t.strength      = Saturate(strength);
	t.sharpness     = Saturate(sharpness);
	t.rate          = rateHz > 0.0f ? rateHz : 0.0f;
	t.depth         = Saturate(depth);
	t.noise         = Saturate(noise);
	ReleaseSRWLockExclusive(&g_synthLock);
	if (strength > 0.0f)
		EnsureRumbleThread();
}

void XInputFFB_Impact(float intensity)
{
	const float i = Saturate(intensity);
	if (i <= 0.0f)
		return;
	// crack: short, crisp, on the small motor - always there, gives the hit its edge
	XInputFFB_Event(0.30f + 0.55f * i, 0.85f, 0.0f, 12.0f + 18.0f * i, 45.0f + 45.0f * i);
	// body: the weight of the hit, grows (and lasts) much more with intensity
	if (i > 0.12f)
		XInputFFB_Event(powf(i, 1.2f), 0.12f + 0.18f * (1.0f - i), 4.0f, 25.0f + 90.0f * i, 110.0f + 380.0f * i);
	// big crashes keep rattling for a moment
	if (i > 0.6f)
		XInputFFB_Event(0.35f * i, 0.55f, 30.0f, 60.0f, 260.0f);
}

void XInputFFB_Landing(float intensity)
{
	const float i = Saturate(intensity);
	if (i <= 0.0f)
		return;
	// heavy thud with a small crisp edge, then the suspension settling
	XInputFFB_Event(0.35f + 0.65f * i, 0.08f, 6.0f, 30.0f + 50.0f * i, 150.0f + 250.0f * i);
	XInputFFB_Event(0.20f + 0.35f * i, 0.8f, 0.0f, 10.0f, 40.0f);
	XInputFFB_Event(0.25f * i, 0.35f, 120.0f, 20.0f, 180.0f);
}

void XInputFFB_Bump(float intensity, float sharpness)
{
	const float i = Saturate(intensity);
	if (i <= 0.0f)
		return;
	XInputFFB_Event(0.12f + 0.6f * i, sharpness, 0.0f, 8.0f + 14.0f * i, 50.0f + 70.0f * i);
}

// compatibility with the first synthetic API (low/high motor levels)
void XInputFFB_SynthPulse(float low, float high, unsigned int durationMs)
{
	const float strength = low > high ? low : high;
	if (strength <= 0.0f || durationMs == 0)
		return;
	const float sharpness = high / (low + high);
	XInputFFB_Event(strength, sharpness, 0.0f, durationMs * 0.15f, durationMs * 0.85f);
}

void XInputFFB_SynthSetSource(int source, float low, float high)
{
	const float strength = low > high ? low : high;
	XInputFFB_Texture(source, strength, strength > 0.0f ? high / (low + high) : 0.5f, 0.0f, 0.0f, 0.0f);
}
