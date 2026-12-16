// XInputFFBConsole - console (PS2) rumble, shared by every game plugin.
// Shared between NFS-XtendedInput (MW/Carbon/Undercover) and NFSU-XtendedInput (UG/UG2).
//
// This is a port of the rumble engine of the Black Box console games (taken from the PS2 builds of
// Underground 1 and 2, the same code still runs inside the PC executables of both Undergrounds):
//
//  - every rumble event has a curve (time in seconds -> actuator level 0..255, linear in between),
//    a priority and an input range that is mapped to a "scale"
//  - the scale multiplies the level AND stretches the time: a harder hit is stronger and longer
//  - a channel plays up to 3 events; a new event takes a free slot, or replaces a slot with a lower
//    priority or a smaller scale. The output is the loudest slot (no summing, no saturation)
//  - continuous effects (speed, road) are re-triggered every frame, which with the 3 slots turns
//    their short curves into the typical console pulse texture, smooth while the input rises
//
// Underground 1/2 use the level computed by the game itself; Most Wanted, Carbon and Undercover
// lost the event logic on PC (only the curves are left), so their car state drives this port.

#pragma once

#include <math.h>
#include <float.h>
#include <string.h>
#include <stdio.h>
#include "XInputFFBBridge.h"
#include "PadInput.h"
#include <Xinput.h>

struct ConsoleRumbleConfig
{
	bool  enabled = true;
	float impact  = 1.0f;   // crashes
	float road    = 1.0f;   // speed and road surface texture
	float landing = 1.0f;   // jump landings, hard suspension hits
	float engine  = 1.0f;   // modern rumble: engine revs, rev limiter, burnouts and gear shifts
	float triggers = 1.0f;  // modern rumble: trigger haptics (Xbox One / Series triggers, DualSense), 0 = off
	float asphalt  = 1.0f;  // modern rumble: the fine grain of tarmac, growing with the speed, 0 = silent tarmac
	bool  modern  = true;   // true: modern two motor rumble, false: the PS2 console engine
	bool  log     = false;  // modern rumble: write what the car does every 2 s (calibration)
};

struct CarFrame
{
	float speed        = 0.0f;   // m/s
	int   wheels       = 4;      // wheels reported in wheelsDown (2 = front only)
	int   wheelsDown   = 4;      // wheels touching the ground, -1 = unknown
	float surface      = 0.0f;   // roughness of the ground under the car (0 = tarmac, 1 = roughest), -1 = unknown
	float surfaceSharp = 0.45f;  // unused by the console engine
	float suspension   = -1.0f;  // suspension impact amount (sum of the 4 wheels / 4), -1 = unknown

	// per tire data (Most Wanted / Carbon / Undercover engine), tireCount = 0 when not available
	int   tireCount      = 0;
	bool  tireDown[4]    = {};
	void* tireSurface[4] = {};  // the game's surface attribute instance under the tire
	float tireSkid[4]    = {};  // sideways sliding speed (m/s)
	float tireSlip[4]    = {};  // lengthwise slip speed (m/s)

	// modern rumble (optional, -1 / false = not available in this game)
	float slipAngle      = -1.0f;  // angle between the car's heading and its travel (degrees, >= 0)
	bool  hasVelocity    = false;  // world velocity vector of the car
	float velocity[3]    = {};
	bool  hasCompression = false;  // suspension compression of each tire (m)
	float compression[4] = {};

	// engine, where the game exposes it (IEngine of MW / Carbon / ProStreet / Undercover)
	float rpm   = -1.0f;  // engine speed, 0..1 of the redline
	int   nitro = -1;     // 1 = nitrous engaged, 0 = not, -1 = unknown

	// game signals the older engines expose (Underground / Underground 2), -1 = not available
	bool  hasSide     = false;  // signed sideways speed of the car (m/s, which way is + is learnt)
	float sideSpeed   = 0.0f;
	int shifting      = -1;  // 1 while the gearbox shifts
	int limiter       = -1;  // 1 while the rev limiter cuts the fuel
	int kerbWheels    = -1;  // tires on a rumble strip
	int surfaceId[4]  = {-1, -1, -1, -1};  // surface type under each tire
};


// angle the tires share (degrees, >= 0): toe makes the left and right tires point opposite ways, so
// only the common part is the car turning or sliding. angles[i] in degrees, signed.
inline float CommonSlipAngle(const float* angles, const bool* down, int count)
{
	float sum = 0.0f;
	int   n   = 0;
	for (int i = 0; i < count; ++i)
	{
		if (down[i] && _finite(angles[i]))
		{
			sum += angles[i];
			++n;
		}
	}
	if (!n)
		return -1.0f;
	const float a = fabsf(sum / n);
	return a > 90.0f ? 90.0f : a;
}

namespace ConsoleRumbleData
{
// curves: (time s, level) pairs, from the Underground 2 PS2 executable
static const float kCrash[] = {0.0f, 255.0f, 0.05f, 200.0f, 0.07f, 80.0f, 0.8f, 0.0f};
static const float kRoad[]  = {0.0f, 80.0f, 0.05f, 15.0f, 0.1f, 0.0f};
static const float kSpeed[] = {0.0f, 70.0f, 0.05f, 15.0f, 0.1f, 0.0f};
static const float kBump[]  = {0.0f, 55.0f, 0.01f, 15.0f, 0.05f, 0.0f};

struct Event
{
	const float* curve;
	int          points;
	int          priority;
	float        in0, in1;    // input range (below in0 the event is ignored, above in1 clamped)
	float        out0, out1;  // scale range
};

enum
{
	kCrashEvent,
	kRoadEvent,
	kSpeedEvent,
	kHardHitEvent,
	kBumpEvent,
	kEventCount
};

// same entries as the game's table (ids 0, 1, 2, 3 and 11)
static const Event kEvents[kEventCount] = {
    {kCrash, 4, 8, 2.0f, 11.0f, 0.3f, 2.0f},      // collision closing speed (m/s)
    {kRoad, 3, 6, 0.001f, 0.025f, 1.1f, 1.5f},    // road roughness x speed
    {kSpeed, 3, 5, 9.0f, 40.0f, 0.95f, 1.5f},     // speed (m/s)
    {kCrash, 4, 9, 1.0f, 3.0f, 1.0f, 2.0f},       // hard suspension hit / landing
    {kBump, 3, 6, 1.0f, 10.0f, 1.15f, 1.9f},      // suspension bumps
};
}  // namespace ConsoleRumbleData

class ConsoleRumbleChannel
{
  public:
	void Clear() { memset(slots_, 0, sizeof(slots_)); }

	// `first` replaces the level of the first curve point (the road event does that), < 0 = keep
	void Play(int eventId, float input, float gain, float first = -1.0f)
	{
		using namespace ConsoleRumbleData;
		const Event& e = kEvents[eventId];
		if (!_finite(input) || input < e.in0 || gain <= 0.0f)
			return;
		if (input > e.in1)
			input = e.in1;
		const float scale = e.out0 + (input - e.in0) / (e.in1 - e.in0) * (e.out1 - e.out0);

		// a free slot, otherwise the best one to evict: lower priority, or same priority and a
		// smaller scale (so a constant input lets its slots finish, a rising one restarts them)
		int best = -1;
		for (int i = 0; i < kSlots; ++i)
		{
			const Slot& s = slots_[i];
			if (e.priority < s.priority && s.curve)
				continue;
			if (!s.curve)
			{
				best = i;
				break;
			}
			bool candidate = true;
			if (best >= 0)
			{
				const Slot& b = slots_[best];
				if (b.priority < s.priority || (b.priority == s.priority && Value(b) < Value(s)))
					candidate = false;
			}
			if (candidate && (s.priority < e.priority || s.scale < scale))
				best = i;
		}
		if (best < 0)
			return;
		Slot& s    = slots_[best];
		s.curve    = e.curve;
		s.points   = e.points;
		s.priority = e.priority;
		s.scale    = scale;
		s.gain     = gain;
		s.first    = first;
		s.t        = 0.0f;
	}

	// advances the slots by dt seconds, returns the actuator level (0..255)
	float Update(float dt)
	{
		float level = 0.0f;
		for (int i = 0; i < kSlots; ++i)
		{
			Slot& s = slots_[i];
			if (!s.curve)
				continue;
			if (s.t < s.curve[0] || s.t >= s.curve[(s.points - 1) * 2])
			{
				s.curve = NULL;
				continue;
			}
			const float v = Value(s);
			if (v > level)
				level = v;
			s.t += dt / s.scale;
		}
		return level > 255.0f ? 255.0f : level;
	}

  private:
	struct Slot
	{
		const float* curve;
		int          points;
		int          priority;
		float        scale;
		float        gain;
		float        first;
		float        t;
	};
	static const int kSlots = 3;
	Slot             slots_[kSlots] = {};

	static float Value(const Slot& s)
	{
		if (!s.curve)
			return 0.0f;
		const float* c = s.curve;
		const float  t = s.t;
		if (t < c[0] || t >= c[(s.points - 1) * 2])
			return 0.0f;
		int i = 0;
		while (i + 1 < s.points - 1 && t >= c[(i + 1) * 2])
			++i;
		const float t0 = c[i * 2], t1 = c[i * 2 + 2];
		const float v0 = (i == 0 && s.first >= 0.0f) ? s.first : c[i * 2 + 1];
		const float v1 = c[i * 2 + 3];
		const float v  = v0 + (v1 - v0) * (t - t0) / (t1 - t0);
		return floorf(v * s.scale) * s.gain;
	}
};

class ConsoleRumbleCore
{
  public:
	void Reset()
	{
		valid_ = false;
		channel_.Clear();
		XInputFFB_ConsoleLevel(0.0f);
	}

	// the game reported a collision itself (Undercover's ControllerRumble message), 0..1
	void ExternalCrash(float intensity, const ConsoleRumbleConfig& cfg)
	{
		lastExternalImpact_ = Now();
		if (intensity > 0.0f)
			channel_.Play(ConsoleRumbleData::kCrashEvent, 2.0f + 9.0f * (intensity > 1.0f ? 1.0f : intensity), cfg.impact);
	}

	void Process(const CarFrame& car, const ConsoleRumbleConfig& cfg, const char* gameTag)
	{
		using namespace ConsoleRumbleData;
		const double now   = Now();
		const float  speed = _finite(car.speed) ? fabsf(car.speed) : 0.0f;
		if (!loggedFirst_)
		{
			loggedFirst_ = true;
			char msg[160];
			sprintf_s(msg, "Console rumble active (%s: speed %.1f m/s, %d/%d wheels down, surface %.2f)", gameTag, speed, car.wheelsDown, car.wheels, car.surface);
			XInputFFB_Log(msg);
		}

		// a long gap means pause/loading: restart the history so it does not look like an impact
		if (!valid_ || now - lastTime_ > 0.25)
		{
			valid_     = true;
			lastSpeed_ = speed;
			lastTime_  = now;
			airborne_  = false;
			frozen_    = 0;
			channel_.Clear();
			XInputFFB_ConsoleLevel(0.0f);
			return;
		}
		const float dt = static_cast<float>(now - lastTime_);

		// a simulation that stopped advancing (pause menu, freeze) keeps the exact same speed
		if (speed > 0.3f && speed == lastSpeed_)
		{
			if (++frozen_ >= 4)
			{
				channel_.Clear();
				XInputFFB_ConsoleLevel(0.0f);
				lastTime_ = now;
				return;
			}
		}
		else
			frozen_ = 0;

		// collisions: the speed lost (or gained) in one frame is the closing speed of the hit
		const float delta = fabsf(speed - lastSpeed_);
		if (cfg.impact > 0.0f && delta >= 2.0f && now - lastExternalImpact_ > 0.2)
		{
			if (now - lastImpact_ > 0.15 || delta > lastImpactDelta_ + 1.0f)
			{
				channel_.Play(kCrashEvent, delta, cfg.impact);
				lastImpact_      = now;
				lastImpactDelta_ = delta;
				if (!loggedImpact_)
				{
					loggedImpact_ = true;
					char msg[96];
					sprintf_s(msg, "Console rumble: first impact (speed change %.1f m/s)", delta);
					XInputFFB_Log(msg);
				}
			}
		}

		// jumps: the landing is a hard suspension hit, scaled by the air time
		bool inAir = false;
		if (car.wheelsDown >= 0)
		{
			inAir = car.wheelsDown == 0;
			if (inAir && !airborne_)
			{
				airborne_ = true;
				airStart_ = now;
			}
			else if (!inAir && airborne_ && car.wheelsDown * 2 >= car.wheels)
			{
				airborne_           = false;
				const float airTime = static_cast<float>(now - airStart_);
				// very long "flights" are resets/respawns, not jumps
				if (airTime > 0.2f && airTime < 4.0f)
				{
					channel_.Play(kHardHitEvent, 1.0f + airTime * 1.5f, cfg.landing);
					if (!loggedLanding_)
					{
						loggedLanding_ = true;
						char msg[96];
						sprintf_s(msg, "Console rumble: first landing (%.2f s in the air)", airTime);
						XInputFFB_Log(msg);
					}
				}
			}
		}

		// suspension hits where the game exposes them
		if (car.suspension >= 1.0f)
			channel_.Play(kHardHitEvent, car.suspension, cfg.landing);

		if (!inAir)
		{
			// speed: re-triggered every frame (pulses from 32 km/h, longer and stronger with speed)
			channel_.Play(kSpeedEvent, speed, cfg.road);

			// rough ground: the game multiplies the surface roughness by a speed factor
			if (car.surface > 0.01f)
			{
				const float input = car.surface * 0.025f * Clamp01(speed / 15.0f);
				const float first = 25.0f + Clamp01((input - 0.001f) / 0.024f) * 60.0f;
				channel_.Play(kRoadEvent, input, cfg.road, first);
				if (!loggedSurface_ && input >= 0.001f)
				{
					loggedSurface_ = true;
					char msg[96];
					sprintf_s(msg, "Console rumble: first rough surface (%.2f)", car.surface);
					XInputFFB_Log(msg);
				}
			}
		}

		XInputFFB_ConsoleLevel(channel_.Update(dt));
		lastSpeed_ = speed;
		lastTime_  = now;
	}

	static float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

	static double Now()
	{
		static LARGE_INTEGER frequency = {};
		if (!frequency.QuadPart)
			QueryPerformanceFrequency(&frequency);
		LARGE_INTEGER counter;
		QueryPerformanceCounter(&counter);
		return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
	}

  private:
	ConsoleRumbleChannel channel_;
	bool                 valid_              = false;
	float                lastSpeed_          = 0.0f;
	double               lastTime_           = 0.0;
	double               lastImpact_         = 0.0;
	float                lastImpactDelta_    = 0.0f;
	double               lastExternalImpact_ = -10.0;
	bool                 airborne_           = false;
	double               airStart_           = 0.0;
	int                  frozen_             = 0;
	bool                 loggedFirst_        = false;
	bool                 loggedImpact_       = false;
	bool                 loggedLanding_      = false;
	bool                 loggedSurface_      = false;
};

// ---------------------------------------------------------------------------------------------------
// Most Wanted / Carbon / Undercover: the rumble engine of their PS2 builds (the same code in the
// three executables, SLES_535.59 / SLUS_214.94 / SLES_553.51)
//
//  - 16 sine oscillators {phase, frequency Hz, amplitude, offset}: value = offset + amplitude *
//    sin(2 pi phase); an oscillator without frequency or amplitude outputs its offset
//  - each frame the oscillator parameters are cleared, then every tire writes the rows of three
//    tables of its road surface (attribute arrays of the simsurface class, 4 rows max):
//      0xBA1297DA rolling: input = car speed, 0x0C149044: input = tire slip,
//      0x8FD11D27 sliding: input = sideways skid speed of the tire.
//    a row is {freq, amp, offset, input0, freq, amp, offset, input1}: the input is mapped linearly
//    between both sets (clamped above input1, ignored below input0) and every parameter keeps the
//    largest value written in the frame. Row 0/1 drive the actuator, rows 2/3 a second channel the
//    pad never used.
//  - impacts are linear decays start -> 0 that last `start` seconds (intensity 1 = 1 s at full)
//  - actuator = max(oscillator 0+1, 4+5, 8+9, 12+13, envelopes) clamped to 0..1, times 255
//  - only the big motor is driven, the small motor stays off
// On asphalt the tables only react to the tires sliding, so straight driving is silent; dirt and
// grass give slow 1-4 Hz pulses that grow with speed.
// ---------------------------------------------------------------------------------------------------

namespace ConsoleOscData
{
static const unsigned int kRollKey  = 0xBA1297DA;
static const unsigned int kSlipKey  = 0x0C149044;
static const unsigned int kSkidKey  = 0x8FD11D27;
static const unsigned int kTableKeys[3] = {kRollKey, kSlipKey, kSkidKey};
}  // namespace ConsoleOscData

class ConsoleOscEngine
{
  public:
	void Reset()
	{
		memset(osc_, 0, sizeof(osc_));
		memset(env_, 0, sizeof(env_));
	}

	// start of a frame: the table parameters are written again by every tire
	void BeginFrame()
	{
		for (int i = 0; i < 12; ++i)
			osc_[i].freq = osc_[i].amp = osc_[i].offset = 0.0f;
	}

	// row `index` (0..3) of table `group` (0 rolling, 1 slip, 2 skid)
	void Table(int group, int index, const float* row, float input, float gain)
	{
		if (!row || group < 0 || group > 2 || index < 0 || index > 3 || gain <= 0.0f || !_finite(input))
			return;
		const float in0 = row[3], in1 = row[7];
		if (!(in0 <= input) || !(in0 < in1))
			return;
		float t = (input - in0) / (in1 - in0);
		if (t > 1.0f)
			t = 1.0f;
		Osc&        o      = osc_[group * 4 + index];
		const float freq   = row[0] + (row[4] - row[0]) * t;
		const float amp    = (row[1] + (row[5] - row[1]) * t) * gain;
		const float offset = (row[2] + (row[6] - row[2]) * t) * gain;
		if (freq > o.freq)
			o.freq = freq;
		if (amp > o.amp)
			o.amp = amp;
		if (offset > o.offset)
			o.offset = offset;
	}

	// impact / landing: 0..1, a linear decay from `intensity` to 0 over `intensity` seconds
	void Impact(float intensity)
	{
		if (!_finite(intensity) || intensity <= 0.0f)
			return;
		if (intensity > 1.0f)
			intensity = 1.0f;
		Env& e = env_[0];
		if (e.t > 0.0f)
		{
			if (intensity > e.dur)
				e.dur = intensity;
			if (intensity > e.t)
				e.t = intensity;
			if (intensity > e.start)
				e.start = intensity;
		}
		else
		{
			e.t = e.dur = e.start = intensity;
		}
		e.end = 0.0f;
	}

	// strongest level (offset + amplitude) and highest frequency the tires wrote in a table this frame
	float GroupLevel(int group, float* freq = NULL) const
	{
		float level = 0.0f, f = 0.0f;
		for (int i = 0; i < 4; ++i)
		{
			const Osc& o = osc_[group * 4 + i];
			const float v = o.offset + o.amp;
			if (v > level)
				level = v;
			if (o.amp > 0.0f && o.freq > f)
				f = o.freq;
		}
		if (freq)
			*freq = f;
		return level;
	}

	// advances by dt seconds, returns the actuator level 0..1
	float Update(float dt)
	{
		float v[16];
		for (int i = 0; i < 16; ++i)
		{
			Osc& o = osc_[i];
			v[i]   = o.offset;
			if (o.freq * o.amp > 0.0f)
			{
				o.phase += o.freq * dt;
				if (o.phase > 1.0f)
					o.phase -= floorf(o.phase);
				v[i] += sinf(o.phase * 6.2831853f) * o.amp;
			}
		}
		float level = 0.0f;
		for (int pair = 0; pair < 16; pair += 4)
		{
			const float s = v[pair] + v[pair + 1];
			if (s > level)
				level = s;
		}
		for (int i = 0; i < kEnvs; ++i)
		{
			Env& e = env_[i];
			if (e.t > 0.0f && e.dur > 0.0f)
			{
				e.t -= dt;
				float x = e.end + (e.start - e.end) * e.t / e.dur;
				if (x > level)
					level = x;
			}
		}
		return level < 0.0f ? 0.0f : (level > 1.0f ? 1.0f : level);
	}

  private:
	struct Osc
	{
		float phase, freq, amp, offset;
	};
	struct Env
	{
		float t, dur, start, end;
	};
	static const int kEnvs = 1;
	Osc              osc_[16] = {};
	Env              env_[kEnvs] = {};
};

// reads row `index` of the attribute array `key` of a surface instance (NULL past the end)
typedef const float* (*ConsoleSurfaceRowFn)(void* surface, unsigned int key, int index);

class ConsoleOscCore
{
  public:
	void Reset()
	{
		valid_ = false;
		engine_.Reset();
		XInputFFB_ConsoleLevel(0.0f);
	}

	// the game reported a collision itself (Undercover's ControllerRumble message), 0..1
	void ExternalCrash(float intensity, const ConsoleRumbleConfig& cfg)
	{
		lastExternalImpact_ = ConsoleRumbleCore::Now();
		engine_.Impact(intensity * cfg.impact);
	}

	void Process(const CarFrame& car, const ConsoleRumbleConfig& cfg, const char* gameTag, ConsoleSurfaceRowFn rows)
	{
		const double now   = ConsoleRumbleCore::Now();
		const float  speed = _finite(car.speed) ? fabsf(car.speed) : 0.0f;
		if (!loggedFirst_)
		{
			loggedFirst_ = true;
			char msg[192];
			sprintf_s(msg, "Console rumble (PS2 MW/Carbon/UC engine) active (%s: speed %.1f m/s, %d/%d wheels down, %d tires read)", gameTag, speed, car.wheelsDown, car.wheels, car.tireCount);
			XInputFFB_Log(msg);
		}

		// a long gap means pause/loading: restart the history so it does not look like an impact
		if (!valid_ || now - lastTime_ > 0.25)
		{
			valid_     = true;
			startTime_ = now;
			lastSpeed_ = speed;
			lastTime_  = now;
			airborne_  = false;
			frozen_    = 0;
			engine_.Reset();
			XInputFFB_ConsoleLevel(0.0f);
			return;
		}
		const float dt = static_cast<float>(now - lastTime_);
		// the car is placed on the track at the start and after a reset: no hits while it settles
		const bool settling = now - startTime_ < 1.0;

		// a simulation that stopped advancing (pause menu, freeze) keeps the exact same speed
		if (speed > 0.3f && speed == lastSpeed_)
		{
			if (++frozen_ >= 4)
			{
				engine_.Reset();
				XInputFFB_ConsoleLevel(0.0f);
				lastTime_ = now;
				return;
			}
		}
		else
			frozen_ = 0;

		// collisions: the speed lost (or gained) in one frame is the closing speed of the hit.
		// PS2: wall hits (v - 5) / 20, car hits v / 30
		const float delta = fabsf(speed - lastSpeed_);
		if (cfg.impact > 0.0f && !settling && delta >= 2.0f && now - lastExternalImpact_ > 0.2)
		{
			const float wall = (delta - 5.0f) / 20.0f, other = delta / 30.0f;
			const float hit  = ConsoleRumbleCore::Clamp01(wall > other ? wall : other);
			engine_.Impact(hit * cfg.impact);
			if (!loggedImpact_)
			{
				loggedImpact_ = true;
				char msg[112];
				sprintf_s(msg, "Console rumble: first impact (speed change %.1f m/s -> %.2f)", delta, hit);
				XInputFFB_Log(msg);
			}
		}

		// jumps: the landing is a ground collision, PS2: (vertical speed - 1) / 3
		bool inAir = false;
		if (car.wheelsDown >= 0)
		{
			inAir = car.wheelsDown == 0;
			if (inAir && !airborne_)
			{
				airborne_ = true;
				airStart_ = now;
			}
			else if (!inAir && airborne_ && car.wheelsDown * 2 >= car.wheels)
			{
				airborne_           = false;
				const float airTime = static_cast<float>(now - airStart_);
				// very long "flights" are resets/respawns, not jumps
				if (!settling && airTime > 0.2f && airTime < 4.0f)
				{
					const float fall = 4.9f * airTime;  // vertical speed of a symmetric jump
					const float land = ConsoleRumbleCore::Clamp01((fall - 1.0f) / 3.0f);
					engine_.Impact(land * cfg.landing);
					if (!loggedLanding_)
					{
						loggedLanding_ = true;
						char msg[112];
						sprintf_s(msg, "Console rumble: first landing (%.2f s in the air -> %.2f)", airTime, land);
						XInputFFB_Log(msg);
					}
				}
			}
		}

		// surface tables, written by every tire on the ground (unless the game's own feedback calls
		// drive them, see SetExternal)
		engine_.BeginFrame();
		if (rows && cfg.road > 0.0f && !externalTables_)
		{
			for (int w = 0; w < car.tireCount && w < 4; ++w)
			{
				if (!car.tireDown[w] || !car.tireSurface[w])
					continue;
				const float inputs[3] = {speed, fabsf(car.tireSlip[w]), fabsf(car.tireSkid[w])};
				for (int g = 0; g < 3; ++g)
				{
					for (int r = 0; r < 4; ++r)
					{
						const float* row = rows(car.tireSurface[w], ConsoleOscData::kTableKeys[g], r);
						if (!row)
							break;
						engine_.Table(g, r, row, inputs[g], cfg.road);
						if (!loggedTable_ && row[3] <= inputs[g] && row[3] < row[7])
						{
							loggedTable_ = true;
							char msg[192];
							sprintf_s(msg, "Console rumble: first surface table (%08X row %d: %.2f %.2f %.2f @%.2f -> %.2f %.2f %.2f @%.2f, input %.2f)", ConsoleOscData::kTableKeys[g], r,
							          row[0], row[1], row[2], row[3], row[4], row[5], row[6], row[7], inputs[g]);
							XInputFFB_Log(msg);
						}
					}
				}
			}
		}

		float level = engine_.Update(dt);
		if (externalLevel_ > level)
			level = externalLevel_ > 1.0f ? 1.0f : externalLevel_;
		XInputFFB_ConsoleLevel(floorf(level * 255.0f));
		lastSpeed_ = speed;
		lastTime_  = now;
	}

	// ProStreet: the game's own feedback calls (ported PS2 methods) produce the tire part of the
	// level; the impacts and landings stay here
	void SetExternal(bool tables, float level)
	{
		externalTables_ = tables;
		externalLevel_  = level;
	}

  private:
	ConsoleOscEngine engine_;
	bool             externalTables_     = false;
	float            externalLevel_      = 0.0f;
	bool             valid_              = false;
	double           startTime_          = 0.0;
	float            lastSpeed_          = 0.0f;
	double           lastTime_           = 0.0;
	double           lastExternalImpact_ = -10.0;
	bool             airborne_           = false;
	double           airStart_           = 0.0;
	int              frozen_             = 0;
	bool             loggedFirst_        = false;
	bool             loggedImpact_       = false;
	bool             loggedLanding_      = false;
	bool             loggedTable_        = false;
};

// ---------------------------------------------------------------------------------------------------
// Modern rumble: one engine for every game, built on the bridge's two motor haptic layers.
//
// The console engines only knew one actuator level. This one splits the car into layers that each
// have a weight (strength) and a character (sharpness: 0 = deep big motor, 1 = crisp small motor),
// and lets the bridge blend them on both motors. Each layer is a soft buzz on the small motor while
// it is mild and crossfades into the big motor (heavier) only when it gets extreme.
//
// Everything is felt through the ground: each frame the material under the tires (how rough and how
// loose it is: tarmac, concrete, paint, cobbles, gravel, grass, dirt), the car's speed over it and
// what the tires are doing on it (rolling, gripping in a corner, braking, sliding, spinning, landing)
// make up every layer. No layer is a fixed buzz for a surface: standing still the ground is silent,
// its texture grows with the speed and its rate is the speed over the spacing of its bumps, and loose
// ground makes every tire layer slower, deeper and more irregular while it soaks up bumps and
// landings. Tarmac has its own fine, faint grain that rises with the speed (AsphaltStrength):
//  - cornering: a faint tire load hum that grows with the lateral acceleration (from the car's
//    velocity vector) or, where the game has no velocity, with the angle the tires share
//  - sliding: from barely felt when the car steps out to a hard grinding in an extreme drift
//  - burnout: wheelspin at low speed, or the engine revved out at a standstill
//  - tarmac: a faint, fine grain on the small motor that only appears with speed
//  - road: its edges, paint and kerbs (tires on different surfaces) tick lightly
//  - rough ground (dirt, grass, gravel, cobbles): separate bumps when crawling that turn into a dense,
//    irregular shake with speed (the material from the PS2 surface tables or the game's surface type)
//  - kerbs, curbs and potholes: a soft bump, only for big suspension movements
//  - scraping walls and traffic: a light grinding on the small motor (the car's acceleration jitters)
//  - crashes (walls, traffic) and landings: a sharp crack plus a heavy thump that lasts longer the
//    harder the hit; light obstacles knocked away (cones, signs, fences) a short, hard, dry knock
//  - braking: from the deceleration, a soft hum for a gentle stop blending into a deep pulsing as
//    the brakes bite harder, plus a jolt when the brakes are stamped on
//  - engine: a tap when the throttle bites at very low revs, gear shifts (the gearbox's own shift
//    signal where the game has one), the rev limiter when the engine stays saturated, nitrous
// Pauses stop refreshing the layers, which fade out on their own.
// ---------------------------------------------------------------------------------------------------

class ModernRumbleCore
{
	static constexpr float kTableFullSpeed = 1.0e4f;  // past the last input of every rolling table row

  public:
	enum
	{
		kTexCorner = 0,
		kTexScrape,
		kTexRough,
		kTexSlide,
		kTexSpin,
		kTexRoad,
		kTexLimiter,
		kTexNitro,
		kTexBrake,
		kTexAsphalt,
		kTexCount
	};

	void Reset()
	{
		valid_ = false;
		tables_.Reset();
		Silence();
	}

	void ExternalCrash(float intensity, const ConsoleRumbleConfig& cfg)
	{
		lastExternalImpact_ = ConsoleRumbleCore::Now();
		if (intensity > 0.0f && cfg.impact > 0.0f)
			XInputFFB_Impact(ConsoleRumbleCore::Clamp01(intensity) * cfg.impact);
	}

	// rows: surface table reader (Most Wanted / Carbon / ProStreet / Undercover), NULL = use car.surface
	void Process(const CarFrame& car, const ConsoleRumbleConfig& cfg, const char* gameTag, ConsoleSurfaceRowFn rows)
	{
		float (*const Clamp01)(float) = &ConsoleRumbleCore::Clamp01;
		const double now   = ConsoleRumbleCore::Now();
		const float  speed = _finite(car.speed) ? fabsf(car.speed) : 0.0f;
		if (!loggedFirst_)
		{
			loggedFirst_ = true;
			char msg[224];
			sprintf_s(msg, "Modern rumble active (%s: speed %.1f m/s, %d/%d wheels down, %d tires read, slip angle %s, velocity %s, suspension %s)", gameTag, speed,
			          car.wheelsDown, car.wheels, car.tireCount, car.slipAngle >= 0.0f ? "yes" : "no", car.hasVelocity ? "yes" : "no",
			          car.hasCompression ? "yes" : (car.suspension >= 0.0f ? "game hits" : "no"));
			XInputFFB_Log(msg);
		}

		// a long gap means pause/loading/respawn: restart the history so it does not look like an impact
		if (!valid_ || now - lastTime_ > 0.25)
		{
			valid_       = true;
			startTime_   = now;
			lastSpeed_   = speed;
			lastTime_    = now;
			airborne_    = false;
			frozen_      = 0;
			accel_       = 0.0f;
			accelFast_   = 0.0f;
			lateral_     = 0.0f;
			rpmHigh_     = -1.0f;
			scrape_      = 0.0f;
			hasLastSide_ = false;
			roughSm_     = 0.0f;
			memset(accVec_, 0, sizeof(accVec_));
			memset(lastSurf_, 0, sizeof(lastSurf_));
			for (int i = 0; i < 4; ++i)
				lastSurfId_[i] = -1;
			hasLastVel_  = false;
			hasLastComp_ = false;
			Silence();
			return;
		}

		if (speed > 0.3f && speed == lastSpeed_)
		{
			if (++frozen_ >= 4)
			{
				Silence();
				lastTime_ = now;
				return;
			}
		}
		else
			frozen_ = 0;

		const float dt = static_cast<float>(now - lastTime_);
		if (dt <= 0.0f)
			return;
		// the car is placed on the track at the start and after a reset: no events while it settles
		const bool settling = now - startTime_ < 1.0;

		// crashes (walls, traffic, props): the speed lost (or gained) in one frame
		// a glancing hit on a wall or a car turns the velocity without losing much speed: where the
		// game gives the velocity vector, its change in one frame counts as well
		const float dv    = speed - lastSpeed_;
		float       delta = fabsf(dv);
		if (car.hasVelocity && hasLastVel_ && !airborne_ && VelocityMatches(car.velocity, speed))  // a landing is not a crash
		{
			const float x = car.velocity[0] - lastVel_[0], y = car.velocity[1] - lastVel_[1], z = car.velocity[2] - lastVel_[2];
			const float d = sqrtf(x * x + y * y + z * z);
			if (_finite(d) && d > delta && d < 60.0f)
				delta = d;
		}
		// the side of a contact: the car's sideways speed jumps away from what it hits
		const float sideJolt = SideJolt(car, speed, dt);
		const bool  sideHit  = fabsf(sideJolt) > 0.6f && fabsf(sideJolt) > 0.5f * fabsf(dv);
		if (sideHit && sideSign_ != 0)
		{
			contactSide_ = sideJolt * sideSign_ > 0.0f ? -1 : 1;  // pushed to the right: the wall is on the left
			lastSideHit_ = now;
		}
		const int side = now - lastSideHit_ < 0.6 ? contactSide_ : 0;

		if (cfg.impact > 0.0f && !settling && delta >= 2.0f && now - lastExternalImpact_ > 0.2 && (now - lastImpact_ > 0.12 || delta > lastImpactDelta_ + 1.5f))
		{
			const float wall = (delta - 4.0f) / 18.0f, other = delta / 24.0f;
			const float hit  = Clamp01(wall > other ? wall : other);
			if (hit > 0.02f)
			{
				// a light hit (a prop knocked away, a touch) is a short, hard, dry knock; a real crash is
				// heavy on both motors and lasts. A hit on one side of the car lands on that side's motor
				// (left = big motor, right = small motor), with an echo on the other one
				if (sideHit && side != 0)
				{
					const float k   = Clamp01((delta - 2.0f) / 14.0f);
					const float pan = side < 0 ? 0.05f : 0.95f;
					XInputFFB_Event((0.5f + 0.5f * k) * cfg.impact, pan, 0.0f, 20.0f + 60.0f * k, 70.0f + 250.0f * k);
					XInputFFB_Event((0.15f + 0.3f * k) * cfg.impact, 1.0f - pan, 2.0f, 10.0f + 30.0f * k, 60.0f + 150.0f * k);
					++sideHits_;
				}
				else if (delta < 3.5f)
				{
					const float k = Clamp01((delta - 2.0f) / 1.5f);
					XInputFFB_Event((0.38f + 0.2f * k) * cfg.impact, 0.5f - 0.15f * k, 0.0f, 14.0f + 6.0f * k, 45.0f + 15.0f * k);
				}
				else
					XInputFFB_Impact((0.25f + 0.75f * hit) * cfg.impact);
				++hits_;
				lastImpact_      = now;
				lastImpactDelta_ = delta;
				if (!loggedImpact_)
				{
					loggedImpact_ = true;
					char msg[112];
					sprintf_s(msg, "Modern rumble: first impact (speed change %.1f m/s -> %.2f)", delta, hit);
					XInputFFB_Log(msg);
				}
			}
		}

		// jumps: the landing, by the air time (the drop of a car placed on the track is ignored)
		bool inAir = false;
		if (car.wheelsDown >= 0)
		{
			inAir = car.wheelsDown == 0;
			if (inAir && !airborne_)
			{
				airborne_ = true;
				airStart_ = now;
			}
			else if (!inAir && airborne_ && car.wheelsDown * 2 >= car.wheels)
			{
				airborne_           = false;
				const float airTime = static_cast<float>(now - airStart_);
				if (!settling && speed > 3.0f && airTime > 0.15f && airTime < 4.0f && cfg.landing > 0.0f)
				{
					const float fall = 4.9f * airTime;
					const float land = Clamp01((fall - 0.5f) / 3.5f);
					XInputFFB_Landing((0.15f + 0.85f * land) * cfg.landing * GroundDamp());
					if (!loggedLanding_)
					{
						loggedLanding_ = true;
						char msg[96];
						sprintf_s(msg, "Modern rumble: first landing (%.2f s in the air)", airTime);
						XInputFFB_Log(msg);
					}
				}
			}
		}

		// suspension hits the game reports (Underground, the PS2 bump event range is 1..10)
		if (car.suspension >= 1.0f && cfg.landing > 0.0f && !settling && now - lastBump_ > 0.08)
		{
			lastBump_     = now;
			const float b = Clamp01((car.suspension - 1.0f) / 9.0f);
			XInputFFB_Bump((0.05f + 0.5f * b) * cfg.landing * GroundDamp(), GroundSharp(Blend(b, 0.4f, 0.8f, 0.3f)));
		}

		// kerbs and potholes: a suspension that compresses fast
		if (car.hasCompression)
		{
			float rate = 0.0f;
			for (int i = 0; i < 4; ++i)
			{
				if (!hasLastComp_ || !car.tireDown[i] || !_finite(car.compression[i]))
					continue;
				const float r = (car.compression[i] - lastComp_[i]) / dt;
				if (r > rate && r < 50.0f)
					rate = r;
			}
			for (int i = 0; i < 4; ++i)
				lastComp_[i] = _finite(car.compression[i]) ? car.compression[i] : 0.0f;
			hasLastComp_ = true;
			// only a compression far above what the road normally gives (the chassis of some games is
			// noisy): the running level of the suspension movement sets the bar
			// only big suspension movements (kerbs, curbs, potholes), and even those stay soft unless
			// they are really big
			const float bar = 5.0f * compNoise_ > 4.0f ? 5.0f * compNoise_ : 4.0f;
			compNoise_ += (rate - compNoise_) * (1.0f - expf(-dt / 1.5f));
			if (rate > bar && speed > 2.0f && !settling && cfg.landing > 0.0f && now - lastBump_ > 0.4)
			{
				lastBump_     = now;
				++bumps_;
				const float b = Clamp01((rate - bar) / 4.0f);
				XInputFFB_Bump((0.05f + 0.45f * b) * cfg.landing * GroundDamp(), GroundSharp(Blend(b, 0.4f, 0.8f, 0.3f)));
				if (!loggedBump_)
				{
					loggedBump_ = true;
					char msg[96];
					sprintf_s(msg, "Modern rumble: first kerb / bump (compression %.2f m/s)", rate);
					XInputFFB_Log(msg);
				}
			}
		}

		// lengthwise acceleration, smoothed (the frames of a crash are left out)
		const float smooth = 1.0f - expf(-dt / 0.15f);
		if (delta < 2.0f)
		{
			float a = dv / dt;
			a       = a > 20.0f ? 20.0f : (a < -20.0f ? -20.0f : a);
			accel_ += (a - accel_) * smooth;
			accelFast_ += (a - accelFast_) * (1.0f - expf(-dt / 0.04f));
		}

		// lateral acceleration: how fast the direction of travel turns, times the speed
		float      lateralNow = 0.0f;
		float      residual   = 0.0f;
		const bool velocityOk = car.hasVelocity && VelocityMatches(car.velocity, speed);
		if (velocityOk)
		{
			const float* v = car.velocity;
			if (hasLastVel_ && speed > 3.0f)
			{
				const float* p   = lastVel_;
				const float  cx  = v[1] * p[2] - v[2] * p[1];
				const float  cy  = v[2] * p[0] - v[0] * p[2];
				const float  cz  = v[0] * p[1] - v[1] * p[0];
				const float  dot = v[0] * p[0] + v[1] * p[1] + v[2] * p[2];
				const float  turn = atan2f(sqrtf(cx * cx + cy * cy + cz * cz), dot);  // radians this frame
				lateralNow       = _finite(turn) ? speed * turn / dt : 0.0f;
				if (lateralNow > 40.0f)
					lateralNow = 40.0f;
			}
			// contact (scraping a wall or a car): the acceleration jitters far away from its smooth
			// course (braking and cornering stay on it)
			if (hasLastVel_)
			{
				float r = 0.0f;
				for (int i = 0; i < 3; ++i)
				{
					const float a = (v[i] - lastVel_[i]) / dt;
					const float d = a - accVec_[i];
					r += d * d;
					accVec_[i] += (a - accVec_[i]) * (1.0f - expf(-dt / 0.12f));
				}
				residual = sqrtf(r);
			}
			memcpy(lastVel_, v, sizeof(lastVel_));
			hasLastVel_ = true;
		}
		else
		{
			hasLastVel_ = false;
			residual    = fabsf(dv / dt - accel_);
		}
		lateral_ += (lateralNow - lateral_) * smooth;

		float scrapeTarget = 0.0f;
		if (_finite(residual) && delta < 2.0f && speed > 4.0f && !airborne_ && !settling)
		{
			const float bar = 2.5f * scrapeNoise_ > 22.0f ? 2.5f * scrapeNoise_ : 22.0f;
			scrapeNoise_ += ((residual < 200.0f ? residual : 200.0f) - scrapeNoise_) * (1.0f - expf(-dt / 2.0f));
			scrapeTarget = Clamp01((residual - bar) / 35.0f);
			// while in contact, every sideways push tells which side the wall (or car) is on
			if (scrapeTarget > 0.0f && fabsf(sideJolt) > 0.12f && sideSign_ != 0)
			{
				contactSide_ = sideJolt * sideSign_ > 0.0f ? -1 : 1;
				lastSideHit_ = now;
			}

			// light obstacles that break away or get knocked over (cones, signs, fences, barriers): a
			// single sharp jolt far above the road's jitter that costs little speed - a short, hard,
			// dry knock on both motors (a scrape is the same jolt sustained, a crash loses speed)
			const float knockFloor = velocityOk ? 45.0f : 110.0f;  // the speed alone (no velocity vector) is noisier
			const float spike = (velocityOk ? 2.0f : 3.0f) * bar > knockFloor ? (velocityOk ? 2.0f : 3.0f) * bar : knockFloor;
			if (residual > spike && lastResidual_ <= spike && cfg.impact > 0.0f && now - lastKnock_ > 0.15 && now - lastImpact_ > 0.15)
			{
				lastKnock_    = now;
				++knocks_;
				const float k = Clamp01((residual - spike) / 120.0f);
				XInputFFB_Event((0.32f + 0.3f * k) * cfg.impact, 0.55f - 0.15f * k, 0.0f, 12.0f + 8.0f * k, 40.0f + 20.0f * k);
			}
		}
		lastResidual_ = _finite(residual) ? residual : 0.0f;
		scrape_ += (scrapeTarget - scrape_) * (1.0f - expf(-dt / (scrapeTarget > scrape_ ? 0.03f : 0.4f)));
		if (scrape_ > 0.05f)
			scrapeTime_ += dt;

		if (inAir || cfg.road <= 0.0f || settling)
		{
			Silence();
			Engine(car, cfg, speed, dt, now, settling);
			if (cfg.triggers > 0.0f)  // keeps the trigger effects on (a DualSense keeps its brake pedal)
				XInputFFB_Triggers(0.0f, limiter_ ? 0.45f * cfg.triggers : 0.0f);
			lastSpeed_ = speed;
			lastTime_  = now;
			return;
		}

		const float road = cfg.road;
		const float s    = Clamp01(speed / 65.0f);  // ~235 km/h

		// braking, from the deceleration the pedal really gives (coasting, drag and engine braking stay
		// under ~3 m/s2): a soft hum on the small motor for a gentle, progressive stop that blends into
		// a deep pulsing on the big motor as the brakes bite harder; stamping on the brakes adds a jolt
		float brake = 0.0f;
		if (speed > 3.0f && accel_ < -3.5f)
			brake = Clamp01((-accel_ - 3.5f) / 8.0f);
		if (accelFast_ > -2.0f)
			stompArmed_ = true;
		if (stompArmed_ && accelFast_ < -9.0f && speed > 6.0f && delta < 2.0f && now - lastImpact_ > 0.3)
		{
			stompArmed_   = false;
			lastStomp_    = now;
			++stomps_;
			const float k = Clamp01((-accelFast_ - 9.0f) / 8.0f);
			XInputFFB_Event((0.2f + 0.2f * k) * road * GroundDamp(), GroundSharp(0.45f - 0.2f * k), 3.0f, 30.0f, 140.0f);
		}
		// on tarmac the brakes bite with a firm, quick pulsing; on loose ground the tires plough in: a
		// slower, deeper, rougher shudder that grows with the speed the car still has
		XInputFFB_Texture(kTexBrake, brake > 0.0f ? (0.03f + 0.14f * brake + 0.2f * Smooth(0.6f, 1.0f, brake)) * road * (0.6f + 0.4f * Feel(speed)) : 0.0f,
		                  GroundSharp(Blend(brake, 0.45f, 0.9f, 0.3f)), (12.0f + 8.0f * brake) * GroundRate(), 0.3f + 0.35f * brake, GroundNoise(0.4f));
		if (brake > 0.05f)
			brakeTime_ += dt;
		const float move = Clamp01((speed - 2.0f) / 6.0f);

		// rough ground from the PS2 surface tables when the game exposes them; tire slip and skid
		float rough = 0.0f, roughRate = 0.0f, skidMax = 0.0f, spinMax = 0.0f;
		// the surface type under each tire: the games keep one surface instance per tire, so the type is
		// told apart by the table the surface points to
		const void* tireType[4] = {};
		if (rows && car.tireCount > 0)
			tables_.BeginFrame();
		for (int w = 0; w < car.tireCount && w < 4; ++w)
		{
			if (!car.tireDown[w])
				continue;
			if (rows && car.tireSurface[w])
			{
				for (int r = 0; r < 4; ++r)
				{
					const float* row = rows(car.tireSurface[w], ConsoleOscData::kRollKey, r);
					if (r == 0)
						tireType[w] = row ? static_cast<const void*>(row) : &tables_;  // a surface without a table (smooth tarmac)
					if (!row)
						break;
					tables_.Table(0, r, row, kTableFullSpeed, 1.0f);  // the material, not the speed
				}
			}
			const float skid = fabsf(car.tireSkid[w]), slip = fabsf(car.tireSlip[w]);
			if (_finite(skid) && skid > skidMax)
				skidMax = skid;
			if (_finite(slip) && slip > spinMax)
				spinMax = slip;
		}
		// the material under the tires (0 = smooth tarmac .. 1 = dirt, gravel), independent of the speed:
		// the PS2 rolling tables read at their full speed end (0.1 rumble strips .. 1.5 dirt), or the
		// roughness of the surface type (Underground). How it is felt comes from the speed, below.
		if (rows && car.tireCount > 0)
			rough = Clamp01(tables_.GroupLevel(0, &roughRate) / 1.2f);
		else if (car.surface > 0.01f)
			rough = Clamp01(car.surface);
		const float roadRough = rough;  // before the dead zone: paint, seams, kerbs

		// road edges, paint and kerbs: the tires do not all share one surface, or one of them just
		// moved onto another surface (a light tick, at most a few per second)
		bool split = false;
		if (rows)
		{
			const void* first = NULL;
			for (int w = 0; w < car.tireCount && w < 4; ++w)
			{
				const void* surf = car.tireDown[w] ? tireType[w] : NULL;
				if (surf && !first)
					first = surf;
				else if (surf && surf != first)
					split = true;
				if (surf && lastSurf_[w] && surf != lastSurf_[w] && speed > 4.0f)
					surfaceChange_ = true;
				lastSurf_[w] = surf;
			}
		}
		else if (car.surfaceId[0] >= 0)
		{
			// the older games give a surface type per tire instead
			int first = -1;
			for (int w = 0; w < 4; ++w)
			{
				const int id = car.surfaceId[w];
				if (id < 0)
					continue;
				if (first < 0)
					first = id;
				else if (id != first)
					split = true;
				if (lastSurfId_[w] >= 0 && id != lastSurfId_[w] && speed > 4.0f)
					surfaceChange_ = true;
				lastSurfId_[w] = id;
			}
		}
		tickTokens_ += dt * 3.0f;
		if (tickTokens_ > 2.0f)
			tickTokens_ = 2.0f;
		if (surfaceChange_ && tickTokens_ >= 1.0f)
		{
			tickTokens_ -= 1.0f;
			++ticks_;
			XInputFFB_Event((0.06f + 0.06f * s) * road, 0.92f, 0.0f, 6.0f, 35.0f);
		}
		surfaceChange_ = false;

		// the ground: how loose it is (0 = a road surface .. 1 = dirt, gravel) and, on a road, how coarse
		// its grain is (0 = smooth tarmac .. 1 = concrete, seams, worn paint). The tables give road
		// seams, concrete and paint a low level (~0.12); every layer below is shaped by it
		if (rows)
		{
			// the road itself is muted: the material the car lives on is learnt while driving (it follows a
			// smoother surface in a second, a rougher one only over half a minute, and never takes real
			// off-road ground as "road"), so a track's own tarmac stays silent and only what is clearly
			// rougher than it is felt
			if (speed > 5.0f)
			{
				roadBase_ += (roadRough - roadBase_) * (1.0f - expf(-dt / (roadRough < roadBase_ ? 1.0f : 30.0f)));
				roadBase_ = roadBase_ > 0.4f ? 0.4f : roadBase_;
			}
			const float zone = roadBase_ + 0.12f > 0.35f ? roadBase_ + 0.12f : 0.35f;
			rough            = Clamp01((roadRough - zone) / (1.0f - zone));
		}
		else
			rough = Clamp01((rough - 0.2f) / 0.8f);
		// a new material settles instead of flickering (fast in, slower out)
		roughSm_ += (rough - roughSm_) * (1.0f - expf(-dt / (rough > roughSm_ ? 0.1f : 0.35f)));
		const float material = roughSm_ > 0.02f ? roughSm_ : 0.0f;
		float grain = 0.0f;
		if (rows)
		{
			const float zone = roadBase_ + 0.12f > 0.35f ? roadBase_ + 0.12f : 0.35f;
			grain            = Clamp01(roadRough / zone);
		}
		else
			grain = Clamp01(roadRough / 0.2f);
		ground_.loose = material;
		ground_.grain += (grain - ground_.grain) * (1.0f - expf(-dt / 0.3f));


		// sliding: the sideways speed of the car; a grip corner stays under ~4 degrees
		float slideSpeed = skidMax;
		if (car.slipAngle >= 0.0f)
		{
			float over = car.slipAngle - 4.0f;
			over       = over < 0.0f ? 0.0f : (over > 60.0f ? 60.0f : over);
			slideSpeed = speed * sinf(over * 0.0174533f);
		}
		const float slide = Clamp01((slideSpeed - 1.0f) / 9.0f);
		const float spin  = Clamp01((spinMax - 2.0f) / 12.0f);

		// burnout: wheelspin with the car (nearly) standing, or the engine revved out at a standstill
		float burn = spin * (1.0f - 0.6f * Clamp01((speed - 6.0f) / 14.0f));
		if (car.rpm >= 0.0f && speed < 2.5f)
		{
			const float rev = Smooth(0.8f, 0.98f, car.rpm);
			if (rev > burn)
				burn = rev;
		}

		// cornering: from 0.5 g, full at about 2 g (or 2 .. 10 degrees of shared tire angle), squared so
		// steering corrections stay silent
		float corner = 0.0f;
		if (velocityOk)
			corner = Clamp01((lateral_ - 5.0f) / 15.0f);
		else if (car.slipAngle >= 0.0f)
			corner = Clamp01((car.slipAngle - 2.0f) / 8.0f);
		corner = corner * corner;
		corner *= move * (1.0f - 0.6f * slide);
		const float accel = 0.0f;  // steady acceleration is not felt (log only)

		// every layer starts as a soft buzz on the small motor and crossfades into the big motor
		// (heavier, deeper) only when it becomes extreme
		// the tire load hum belongs to grip: loose ground carries less load and hums lower
		XInputFFB_Texture(kTexCorner, corner > 0.0f ? (0.02f + 0.09f * corner + 0.14f * Smooth(0.7f, 1.0f, corner)) * road * (1.0f - 0.5f * ground_.loose) : 0.0f,
		                  GroundSharp(Blend(corner, 0.6f, 0.95f, 0.45f)), (18.0f + 14.0f * corner + 8.0f * s) * GroundRate(), 0.4f, GroundNoise(0.6f));

		// scraping walls and traffic: a clear, constant, rough grinding for as long as the car rubs,
		// on the motor of the side that touches (left = big motor, right = small motor), on both when
		// the side is not known
		const float scrapePan = side < 0 ? 0.08f : (side > 0 ? 0.92f : 0.55f);
		XInputFFB_Texture(kTexScrape, scrape_ > 0.02f && cfg.impact > 0.0f ? (0.2f + 0.4f * scrape_) * cfg.impact : 0.0f, scrapePan, 40.0f + 30.0f * scrape_, 0.55f,
		                  0.9f);

		// tarmac is muted: only its edges, paint and kerbs (tires on different surfaces) are felt,
		// lightly on the small motor
		// a rumble strip the game reports (Underground): the ridges bite in a fast, regular rhythm
		if (car.kerbWheels > 0)
		{
			const float k    = Clamp01(car.kerbWheels / 4.0f);
			float       rate = speed * 1.6f;
			rate             = rate < 8.0f ? 8.0f : (rate > 38.0f ? 38.0f : rate);
			XInputFFB_Texture(kTexRoad, (0.1f + 0.12f * k) * road * move * (0.55f + 0.45f * Clamp01(speed / 25.0f)), Blend(k, 0.5f, 0.75f, 0.45f), rate, 0.8f,
			                  0.15f);
			kerbTime_ += dt;
		}
		else
		{
			// tires on different surfaces (paint, road edges): a light grain whose rate is the speed
			float rate = 4.0f + speed * 0.8f;
			rate       = rate > 40.0f ? 40.0f : rate;
			XInputFFB_Texture(kTexRoad, split ? (0.04f + 0.12f * Clamp01(roadRough / 0.4f)) * road * move * (0.5f + 0.5f * s) : 0.0f, 0.9f, rate, 0.6f, 0.6f);
		}


		// rough ground: the car rolls over the material. Standing still nothing happens, crawling gives
		// slow, separate bumps, speed turns them into a dense shake (the bump rate is the speed over the
		// spacing of the bumps, coarse ground has them farther apart); the strength grows quickly at low
		// speed and levels off; heavy ground is deep, light ground and high speed are crisper
		const float roll = Clamp01((speed - 0.3f) / 24.0f);  // ~85 km/h for the full strength
		const float feel = Feel(speed);
		if (material > 0.0f && feel > 0.0f)
		{
			const float spacing = 0.45f + 1.1f * material;  // metres between bumps: gravel .. rutted dirt
			float       rate    = speed / spacing;
			rate                = rate < 0.8f ? 0.8f : (rate > 45.0f ? 45.0f : rate);
			const float sharp   = Clamp01(0.6f - 0.45f * material + 0.3f * roll);
			const float depth   = 0.85f - 0.3f * roll;      // separate bumps when slow, a dense shake when fast
			XInputFFB_Texture(kTexRough, (0.08f + 0.5f * material) * feel * road, sharp, rate, depth, 0.7f);
			if (!loggedRough_ && speed > 3.0f)
			{
				loggedRough_ = true;
				char msg[112];
				sprintf_s(msg, "Modern rumble: first rough surface (material %.2f at %.1f m/s, %.1f Hz)", material, speed, rate);
				XInputFFB_Log(msg);
			}
		}
		else
			XInputFFB_Texture(kTexRough, 0.0f, 0.28f, 0.0f, 0.0f, 0.0f);
		rough = material;

		// tarmac: the fine grain of the aggregate and the joints, a faint hiss on the small motor that
		// is not there at city speed and rises towards top speed; coarser road (concrete, seams, worn
		// paint) is a little stronger and grittier. It hands over to the rough layer on loose ground
		const float onRoad = 1.0f - Clamp01(material * 3.0f);
		const float hiss   = roll * roll;  // well under the other layers until the car is fast
		if (cfg.asphalt > 0.0f && onRoad > 0.0f && hiss > 0.002f)
		{
			float rate = speed / (0.12f + 0.25f * ground_.grain);  // aggregate .. slab joints
			rate       = rate > 60.0f ? 60.0f : (rate < 4.0f ? 4.0f : rate);
			XInputFFB_Texture(kTexAsphalt, (0.05f + 0.08f * ground_.grain) * hiss * onRoad * road * cfg.asphalt, 0.95f - 0.1f * ground_.grain, rate, 0.35f, 0.8f);
		}
		else
			XInputFFB_Texture(kTexAsphalt, 0.0f, 0.95f, 0.0f, 0.0f, 0.0f);

		// sliding: barely there while the car just steps out, a hard grinding of both motors in an
		// extreme drift; burnout: the tires fighting for grip, deep once it is a real burnout
		// on tarmac a slide is a crisp tire scrub, on loose ground the tires dig and spray: slower,
		// deeper, rougher; the faster the tires sweep over the ground, the denser it gets
		const float sweep = 0.75f + 0.25f * Feel(slideSpeed > speed ? slideSpeed : speed);
		XInputFFB_Texture(kTexSlide, slide > 0.0f ? (0.03f + 0.2f * slide + 0.35f * Smooth(0.5f, 1.0f, slide)) * road : 0.0f, GroundSharp(Blend(slide, 0.45f, 0.92f, 0.25f)),
		                  (22.0f + 18.0f * slide) * GroundRate() * sweep, 0.35f + 0.2f * slide, GroundNoise(0.85f));
		XInputFFB_Texture(kTexSpin, burn > 0.0f ? (0.04f + 0.2f * burn + 0.3f * Smooth(0.5f, 1.0f, burn)) * road : 0.0f, GroundSharp(Blend(burn, 0.4f, 0.85f, 0.2f)),
		                  (14.0f + 16.0f * burn) * GroundRate(), 0.5f, GroundNoise(0.9f));
		if (burn > 0.3f)
			burnTime_ += dt;

		if (!loggedLayers_ && (corner > 0.0f || accel > 0.0f || slide > 0.0f || spin > 0.0f))
		{
			loggedLayers_ = true;
			char msg[160];
			sprintf_s(msg, "Modern rumble: first driving layer (corner %.2f, accel %.2f, slide %.2f, spin %.2f at %.1f m/s)", corner, accel, slide, spin, speed);
			XInputFFB_Log(msg);
		}

		Engine(car, cfg, speed, dt, now, settling);

		// triggers: the brake under the left finger (from the deceleration the brakes really give, a
		// kick when they are stamped on), traction under the right one (wheelspin, burnouts, limiter)
		if (cfg.triggers > 0.0f)
		{
			float tl = brake;
			if (now - lastStomp_ < 0.12)
				tl = tl > 0.9f ? tl : 0.9f;
			float tr = burn > spin * 0.8f ? burn : spin * 0.8f;
			if (limiter_ && tr < 0.45f)
				tr = 0.45f;
			XInputFFB_Triggers(tl * cfg.triggers, tr * cfg.triggers);
		}

		if (cfg.log && now - lastDump_ > 2.0 && speed > 1.0f)
		{
			lastDump_ = now;
			char msg[512];
			sprintf_s(msg,
			          "Modern rumble: %.1f m/s, %d down, angle %.1f, lateral %.1f, accel %.1f, slide %.1f m/s, spin %.1f m/s, rough %.2f (road %.2f base %.2f%s), rpm %.2f nitro %d, "
			          "jitter %.0f/%.0f -> corner %.2f slide %.2f burn %.2f scrape %.2f | hits %d (side %d) knocks %d bumps %d ticks %d shifts %d launches %d stomps %d, scraping %.1f s, burnout %.1f s, kerb %.1f s, braking %.1f s, contact side %d (sign %d)%s",
			          speed, car.wheelsDown, car.slipAngle, lateral_, accel_, slideSpeed, spinMax, rough, roadRough, roadBase_, split ? " split" : "", car.rpm, car.nitro, residual,
			          scrapeNoise_, corner, slide, burn, scrape_, hits_, sideHits_, knocks_, bumps_, ticks_, shifts_, launches_, stomps_, scrapeTime_, burnTime_, kerbTime_, brakeTime_, now - lastSideHit_ < 0.6 ? contactSide_ : 0, sideSign_, limiter_ ? " LIMITER" : "");
			XInputFFB_Log(msg);
		}

		lastSpeed_ = speed;
		lastTime_  = now;
	}

  private:
	// engine, driven only by what the car really does (never by the pad's buttons):
	//  - the push when the car pulls away from a standstill (by its acceleration)
	//  - near the redline a buzz that rises with the revs, and the fuel cut of the rev limiter
	//  - gear shifts: the revs drop under power (or, without engine data, the short drop in pull of
	//    the automatic gearbox)
	//  - nitrous: a kick when it engages and a deep surge while it burns
	// The engine speed and the nitrous come from the game's IEngine (MW, Carbon, ProStreet, Undercover).
	void Engine(const CarFrame& car, const ConsoleRumbleConfig& cfg, float speed, float dt, double now, bool settling)
	{
		float (*const Clamp01)(float) = &ConsoleRumbleCore::Clamp01;
		rev_             = 0.0f;
		limiter_         = false;
		const float gain = cfg.engine;
		if (gain <= 0.0f || settling)
		{
			XInputFFB_Texture(kTexLimiter, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f);
			XInputFFB_Texture(kTexNitro, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f);
			rpmHigh_     = -1.0f;
			launchArmed_ = speed < 0.5f;
			nitroOn_     = car.nitro == 1;
			return;
		}
		if (accel_ > 1.0f)
			lastPull_ = now;
		const bool pulling = now - lastPull_ < 0.4;

		// a tap when the throttle bites with the engine at very low revs (pulling away, or flooring it
		// rolling slowly): armed while the car does not pull, fired on the first real surge of
		// acceleration, never with the engine already high
		bool launch = false;
		if (accelFast_ < 0.5f)
			launchArmed_ = true;
		const bool lowRevs = car.rpm >= 0.0f ? car.rpm < 0.4f : speed < 4.0f;
		if (launchArmed_ && accelFast_ > 2.5f && lowRevs && speed < 12.0f && now - lastLaunch_ > 1.5)
		{
			launchArmed_   = false;
			launch         = true;
			lastLaunch_    = now;
			++launches_;
			const float k  = Clamp01((accelFast_ - 2.5f) / 6.0f);
			XInputFFB_Event((0.14f + 0.1f * k) * gain, 0.4f - 0.15f * k, 4.0f, 25.0f, 110.0f);
		}
		else if (!lowRevs)
			launchArmed_ = false;

		bool shift = false;
		if (car.rpm >= 0.0f)
		{
			const float rpm = car.rpm;
			// the rev range is not felt (a car at speed lives high in it): only a saturated engine
			// (held on the limiter for a moment) stutters lightly on the small motor
			if (car.limiter >= 0 ? car.limiter == 1 : rpm >= 0.97f)
			{
				if (limiterSince_ < 0.0)
					limiterSince_ = now;
			}
			else
				limiterSince_ = -1.0;
			limiter_ = limiterSince_ >= 0.0 && now - limiterSince_ > 0.15;
			XInputFFB_Texture(kTexLimiter, limiter_ ? 0.1f * gain : 0.0f, 0.8f, 14.0f, 0.9f, 0.2f);
			// a shift: the revs fall faster than an engine winds down, with the car pulling
			rpmHigh_ = rpm > rpmHigh_ - 0.25f * dt ? rpm : rpmHigh_ - 0.25f * dt;  // a shift takes a few tenths of a second
			if (pulling && speed > 3.0f && rpmHigh_ - rpm > 0.12f)
			{
				shift    = true;
				rpmHigh_ = rpm;
			}
		}
		else
		{
			XInputFFB_Texture(kTexLimiter, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f);
			shift = speed > 5.0f && accel_ > 2.0f && accelFast_ < 0.3f * accel_ && accelFast_ > -1.0f;
		}
		// the gearbox's own shift signal (Underground): the start of a shift, while moving
		if (car.shifting >= 0)
		{
			if (car.shifting == 1 && wasShifting_ == 0 && speed > 3.0f)
				shift = true;
			wasShifting_ = car.shifting;
		}
		if (shift && now - lastShift_ > 0.6)
		{
			// a shift: a crisp click on the small motor and a short kick on the big one
			lastShift_ = now;
			++shifts_;
			XInputFFB_Event(0.22f * gain, 0.88f, 0.0f, 15.0f, 50.0f);
			XInputFFB_Event(0.26f * gain, 0.3f, 5.0f, 30.0f, 120.0f);
		}
		else
			shift = false;

		// nitrous: a hard kick on the big motor when it engages and a heavy surge while it burns
		const bool nitro = car.nitro == 1;
		if (nitro && !nitroOn_)
			XInputFFB_Event(0.75f * gain, 0.08f, 6.0f, 160.0f, 380.0f);
		nitroOn_ = nitro;
		XInputFFB_Texture(kTexNitro, nitro ? (0.3f + 0.15f * Clamp01(speed / 60.0f)) * gain : 0.0f, 0.1f, 24.0f, 0.3f, 0.5f);

		if (!loggedEngine_ && (launch || rev_ > 0.0f || shift || nitro))
		{
			loggedEngine_ = true;
			char msg[160];
			sprintf_s(msg, "Modern rumble: first engine event (revs %.2f%s%s%s%s%s)", car.rpm, launch ? ", launch" : "", rev_ > 0.0f ? ", high revs" : "", limiter_ ? ", limiter" : "",
			          shift ? ", shift" : "", nitro ? ", nitrous" : "");
			XInputFFB_Log(msg);
		}
	}

	// change of the car's signed sideways speed this frame (0 when the game gives none). Underground
	// gives it directly; the newer games give a signed sideways slide per tire, used once both signs
	// have been seen (some only give its size)
	float SideJolt(const CarFrame& car, float speed, float dt)
	{
		float sideNow = 0.0f;
		bool  ok      = false;
		if (car.hasSide && _finite(car.sideSpeed))
		{
			sideNow = car.sideSpeed;
			ok      = true;
		}
		else if (car.tireCount > 0)
		{
			float sum = 0.0f;
			int   n   = 0;
			for (int w = 0; w < 4 && w < car.tireCount; ++w)
				if (car.tireDown[w] && _finite(car.tireSkid[w]))
				{
					sum += car.tireSkid[w];
					++n;
				}
			if (n)
			{
				sideNow = sum / n;
				if (sideNow < -0.3f)
					sawNegSide_ = true;
				if (sideNow > 0.3f)
					sawPosSide_ = true;
				ok = sawNegSide_ && sawPosSide_;
			}
		}
		float jolt = 0.0f;
		if (ok && hasLastSide_ && dt < 0.1f)
			jolt = sideNow - lastSide_;
		lastSide_    = sideNow;
		hasLastSide_ = ok;
		if (ok)
			CalibrateSide(sideNow, speed, dt);
		return _finite(jolt) ? jolt : 0.0f;
	}

	// which way the sideways speed points is learnt from the steering: in a corner taken at speed the
	// car slides out, away from the way the stick points
	void CalibrateSide(float sideNow, float speed, float dt)
	{
		if (speed < 10.0f || airborne_)
			return;
		XINPUT_STATE st = {};
		if (padIndex_ < 0 || PadGetState(static_cast<DWORD>(padIndex_), &st) != ERROR_SUCCESS)
		{
			padIndex_ = -1;
			for (DWORD i = 0; i < 4; ++i)
				if (PadGetState(i, &st) == ERROR_SUCCESS)
				{
					padIndex_ = static_cast<int>(i);
					break;
				}
			if (padIndex_ < 0)
				return;
		}
		const float x = st.Gamepad.sThumbLX / 32767.0f;
		if (fabsf(x) < 0.4f)
			return;
		float s = sideNow > 3.0f ? 3.0f : (sideNow < -3.0f ? -3.0f : sideNow);
		sideVotes_ += (x > 0.0f ? 1.0f : -1.0f) * s * dt;
		sideVotes_ = sideVotes_ > 20.0f ? 20.0f : (sideVotes_ < -20.0f ? -20.0f : sideVotes_);
		const int sign = sideVotes_ > 3.0f ? -1 : (sideVotes_ < -3.0f ? 1 : sideSign_);  // + slides left when steering right: + is left
		if (sign != sideSign_)
		{
			sideSign_ = sign;
			char msg[96];
			sprintf_s(msg, "Modern rumble: contact side calibrated from the steering (+ = %s)", sign > 0 ? "right" : "left");
			XInputFFB_Log(msg);
		}
	}

	static float Smooth(float from, float to, float x)
	{
		const float t = ConsoleRumbleCore::Clamp01((x - from) / (to - from));
		return t * t * (3.0f - 2.0f * t);
	}

	// sharpness of a layer by its level: soft (small motor) until `from`, then a smooth crossfade
	// to hard (big motor) at full level
	static float Blend(float level, float from, float soft, float hard) { return soft + (hard - soft) * Smooth(from, 1.0f, level); }

	// how fast the car moves over the ground, as felt: nothing standing still, quick at low speed,
	// levelling off at ~85 km/h
	static float Feel(float speed)
	{
		const float r = ConsoleRumbleCore::Clamp01((speed - 0.3f) / 24.0f);
		return sqrtf(r);
	}

	// the ground shapes every tire layer: loose ground (dirt, grass, gravel) gives way, so it is
	// slower, deeper and more irregular, and it soaks up hits
	float GroundRate() const { return 1.0f - 0.45f * ground_.loose; }
	float GroundSharp(float sharp) const { return ConsoleRumbleCore::Clamp01(sharp - 0.3f * ground_.loose); }
	float GroundNoise(float noise) const { return ConsoleRumbleCore::Clamp01(noise + 0.15f * ground_.loose); }
	float GroundDamp() const { return 1.0f - 0.3f * ground_.loose; }

	// a velocity vector that does not match the car's speed is not the car's velocity
	static bool VelocityMatches(const float* v, float speed)
	{
		const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		return _finite(l) && fabsf(l - speed) < 1.0f + 0.25f * speed;
	}

	static void Silence()
	{
		for (int i = 0; i < kTexCount; ++i)
			XInputFFB_Texture(i, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f);
		XInputFFB_ConsoleLevel(0.0f);
	}

	ConsoleOscEngine tables_;
	bool             valid_              = false;
	double           startTime_          = 0.0;
	float            lastSpeed_          = 0.0f;
	double           lastTime_           = 0.0;
	double           lastImpact_         = 0.0;
	float            lastImpactDelta_    = 0.0f;
	double           lastExternalImpact_ = -10.0;
	double           lastBump_           = 0.0;
	bool             airborne_           = false;
	double           airStart_           = 0.0;
	int              frozen_             = 0;
	float            accel_              = 0.0f;
	float            accelFast_          = 0.0f;
	float            lateral_            = 0.0f;
	float            rpmHigh_            = -1.0f;
	bool             launchArmed_        = false;
	int              bumps_              = 0;  // kerb / bump hits so far (log)
	int              hits_               = 0;  // crashes and touches (log)
	int              ticks_              = 0;  // surface change ticks (log)
	int              shifts_             = 0;  // gear shifts felt (log)
	float            scrapeTime_         = 0.0f;
	float            burnTime_           = 0.0f;
	float            compNoise_          = 0.0f;
	float            accVec_[3]          = {};
	float            scrape_             = 0.0f;
	float            scrapeNoise_        = 0.0f;
	const void*      lastSurf_[4]        = {};
	int              lastSurfId_[4]      = {-1, -1, -1, -1};
	float            lastResidual_       = 0.0f;
	float            roughSm_            = 0.0f;
	struct
	{
		float loose = 0.0f;  // 0 = a road surface .. 1 = dirt, gravel (after the road's own level is muted)
		float grain = 0.0f;  // on a road: 0 = smooth tarmac .. 1 = concrete, seams, worn paint
	} ground_;
	bool             sawNegSide_         = false;
	bool             sawPosSide_         = false;
	float            lastSide_           = 0.0f;
	bool             hasLastSide_        = false;
	int              padIndex_           = -1;
	float            sideVotes_          = 0.0f;
	int              sideSign_           = 0;    // +1: a positive sideways speed points right, -1: left, 0: not learnt yet
	int              contactSide_        = 0;    // -1 left, +1 right
	double           lastSideHit_        = -10.0;
	int              sideHits_           = 0;    // hits placed on one side (log)
	float            roadBase_           = 0.0f;  // roughness level of the road the car lives on (surface tables)
	double           lastKnock_          = 0.0;
	int              knocks_             = 0;  // light obstacles knocked away (log)
	bool             stompArmed_         = false;
	int              stomps_             = 0;  // hard brake applications (log)
	double           lastStomp_          = -1.0;
	float            brakeTime_          = 0.0f;
	double           lastLaunch_         = 0.0;
	int              launches_           = 0;
	int              wasShifting_        = 0;
	float            kerbTime_           = 0.0f;
	bool             surfaceChange_      = false;
	float            tickTokens_         = 0.0f;
	double           limiterSince_       = -1.0;
	bool             nitroOn_            = false;
	double           lastPull_           = 0.0;
	float            rev_                = 0.0f;
	bool             limiter_            = false;
	double           lastShift_          = 0.0;
	bool             loggedEngine_       = false;
	double           lastDump_           = 0.0;
	bool             hasLastVel_         = false;
	float            lastVel_[3]         = {};
	bool             hasLastComp_        = false;
	float            lastComp_[4]        = {};
	bool             loggedFirst_        = false;
	bool             loggedImpact_       = false;
	bool             loggedLanding_      = false;
	bool             loggedBump_         = false;
	bool             loggedRough_        = false;
	bool             loggedLayers_       = false;
};

// Most Wanted / Carbon / Undercover: the PS2 engine or the modern one, chosen by the config
class ConsoleOscDispatch
{
  public:
	void Reset()
	{
		ps2_.Reset();
		modern_.Reset();
	}
	void ExternalCrash(float intensity, const ConsoleRumbleConfig& cfg)
	{
		if (cfg.modern)
			modern_.ExternalCrash(intensity, cfg);
		else
			ps2_.ExternalCrash(intensity, cfg);
	}
	void Process(const CarFrame& car, const ConsoleRumbleConfig& cfg, const char* gameTag, ConsoleSurfaceRowFn rows)
	{
		if (cfg.modern)
			modern_.Process(car, cfg, gameTag, rows);
		else
			ps2_.Process(car, cfg, gameTag, rows);
	}
	void SetExternal(bool tables, float level) { ps2_.SetExternal(tables, level); }

  private:
	ConsoleOscCore   ps2_;
	ModernRumbleCore modern_;
};
