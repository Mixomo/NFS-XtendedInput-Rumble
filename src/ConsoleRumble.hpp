// Console style rumble for MW / Carbon / Undercover
//
// The PS2 builds of the three games share one rumble engine (sine oscillators written every frame
// from tables of the road surface under each tire, plus decaying envelopes for impacts), and it
// only ever drives the big motor. The tables are attribute arrays of the game's surfaces that the
// PC executables still ship, so they are read through the game's own attribute lookup: the port is
// in XInputFFBConsole.h (ConsoleOscCore), this file only feeds it the player's car every frame.
//
// MW / Carbon: the PC versions only drive wheel force feedback. The game's feedback component reads
// the car (speed, tires on the ground, the surface under each tire, tire skid) through the car's
// interfaces; the same interfaces are read here.
//   Carbon calls the feedback component's Update every frame, so that method is wrapped.
//   MW (PC) creates the component but never updates it, so the player object is captured when the
//   game assigns it a controller port and the car is read from the plugin's own per frame poll.
//
// Undercover: the PC port still raises the Xbox 360 "ControllerRumble" message on impacts; it is
// played as an impact. The player's StyleMan behaviour updates every frame with the car's IVehicle
// (speed) and suspension (tires) interfaces, which feed the engine as well.
//
// ProStreet: the PC version only runs its feedback update for steering wheels. The local player is
// captured when the game assigns it a controller port (like MW) and the car is read every frame
// through its IVehicle (speed) and IChassis (tires on the ground, surface under each tire) interfaces.

#pragma once

#if defined(FFB_FEEDBACK_VTABLE_ADDR) || defined(UC_CONTROLLER_RUMBLE_MSG) || defined(PS_CONSOLE_RUMBLE)
#define HAS_CONSOLE_RUMBLE

#include <math.h>
#include "XInputFFBConsole.h"

ConsoleRumbleConfig ConsoleRumble;
ConsoleOscDispatch  g_consoleCore;

inline void* ConsoleVFunc(void* object, unsigned int offset) { return (*reinterpret_cast<void***>(object))[offset / 4]; }

// Attrib::Instance::GetAttributePointer(key, index): row `index` of an attribute array, NULL past its end
typedef const float*(__thiscall* ConsoleGetAttributeFn)(void*, unsigned int, unsigned int);

inline const float* ConsoleSurfaceRow(void* surface, unsigned int key, int index)
{
  __try
  {
    const float* row = reinterpret_cast<ConsoleGetAttributeFn>(CR_ATTRIB_GETPTR_ADDR)(surface, key, static_cast<unsigned int>(index));
    if (row && (!_finite(row[3]) || !_finite(row[7])))
      return NULL;
    return row;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return NULL;
  }
}

// ProStreet / Undercover chassis (IChassis): contact, compression, road surface, lengthwise slip ratio
// and slip angle (degrees) of each tire. The PS2 engine gets the slip and the sideways speed of each
// tire in m/s, like the ISuspension of Most Wanted / Carbon; the modern one the angle the tires share
// and only the slip above what a tire under normal traction already has.
struct ChassisSlots
{
  unsigned int onGround, compression, surface, slipRatio, slipAngle;
};

inline void ReadChassisTires(void* chassis, const ChassisSlots& slot, float speed, CarFrame& out)
{
  typedef bool(__thiscall * WheelBoolFn)(void*, int);
  typedef void*(__thiscall * WheelPtrFn)(void*, int);
  typedef float(__thiscall * WheelFloatFn)(void*, int);
  out.wheels         = 4;
  out.wheelsDown     = 0;
  out.tireCount      = 4;
  out.hasCompression = true;
  float angles[4]    = {};
  const float ground = speed > 1.0f ? speed : 1.0f;
  for (int i = 0; i < 4; ++i)
  {
    out.tireDown[i]    = reinterpret_cast<WheelBoolFn>(ConsoleVFunc(chassis, slot.onGround))(chassis, i);
    const float c      = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(chassis, slot.compression))(chassis, i);
    out.compression[i] = _finite(c) ? c : 0.0f;
    if (!out.tireDown[i])
      continue;
    ++out.wheelsDown;
    out.tireSurface[i] = reinterpret_cast<WheelPtrFn>(ConsoleVFunc(chassis, slot.surface))(chassis, i);
    // wheelspin > 0, lock up < 0 (the game clamps it to +-5)
    float ratio = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(chassis, slot.slipRatio))(chassis, i);
    if (!_finite(ratio))
      ratio = 0.0f;
    float slip = ratio * ground;
    if (ConsoleRumble.modern)
    {
      // a tire under normal traction already runs at 5-10% slip: only the part above that is felt
      const float excess = fabsf(ratio) - 0.12f;
      slip               = excess > 0.0f ? (ratio > 0.0f ? excess : -excess) * ground : 0.0f;
    }
    out.tireSlip[i]   = fabsf(slip) < 100.0f ? slip : 0.0f;
    const float angle = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(chassis, slot.slipAngle))(chassis, i);
    angles[i]         = _finite(angle) ? angle : 0.0f;
    out.tireSkid[i]   = fabsf(speed * sinf(angles[i] * 0.0174533f));
  }
  out.slipAngle = CommonSlipAngle(angles, out.tireDown, 4);
}

// IEngine (the same interface in MW, Carbon, ProStreet and Undercover): engine speed against the
// redline and whether the nitrous is engaged. Called from code that is already SEH guarded.
inline void ReadEngineIface(void* engine, unsigned int nosSlot, CarFrame& out, const char* tag)
{
  typedef float(__thiscall * FloatFn)(void*);
  typedef bool(__thiscall * BoolFn)(void*);
  static bool logged = false;
  if (!engine)
    return;
  const float rpm     = reinterpret_cast<FloatFn>(ConsoleVFunc(engine, 0x04))(engine);
  const float redline = reinterpret_cast<FloatFn>(ConsoleVFunc(engine, 0x08))(engine);
  const float maxRpm  = reinterpret_cast<FloatFn>(ConsoleVFunc(engine, 0x0C))(engine);
  const bool  nos     = reinterpret_cast<BoolFn>(ConsoleVFunc(engine, nosSlot))(engine);
  float       top     = redline;
  if (!(_finite(top) && top > 1000.0f && top < 30000.0f))
    top = maxRpm;
  if (!logged && ConsoleRumble.log)
  {
    logged = true;
    char msg[160];
    sprintf_s(msg, "Console rumble: %s engine %.0f rpm, redline %.0f, max %.0f, nitrous %d", tag, rpm, redline, maxRpm, nos ? 1 : 0);
    XInputFFB_Log(msg);
  }
  if (_finite(rpm) && _finite(top) && top > 1000.0f && top < 30000.0f && rpm >= 0.0f)
    out.rpm = rpm / top > 1.2f ? 1.2f : rpm / top;
  out.nitro = nos ? 1 : 0;
}

// ITransmission (MW, Carbon, ProStreet, Undercover): the gearbox's own shift signal, a shift timer
// read by IsGearChanging (+10 in MW / Carbon, +14 in ProStreet / Undercover). SEH guarded caller.
inline void ReadGearboxIface(void* gearbox, unsigned int shiftSlot, CarFrame& out, const char* tag)
{
  typedef int(__thiscall * IntFn)(void*);
  typedef bool(__thiscall * BoolFn)(void*);
  static bool logged = false;
  if (!gearbox)
    return;
  const bool shifting = reinterpret_cast<BoolFn>(ConsoleVFunc(gearbox, shiftSlot))(gearbox);
  if (!logged && ConsoleRumble.log)
  {
    logged = true;
    char msg[128];
    sprintf_s(msg, "Console rumble: %s gearbox read (gear %d, shifting %d)", tag, reinterpret_cast<IntFn>(ConsoleVFunc(gearbox, 0x04))(gearbox), shifting ? 1 : 0);
    XInputFFB_Log(msg);
  }
  out.shifting = shifting ? 1 : 0;
}

// interface lookup in a simable's interface list (`iface` is any interface of the car)
typedef void*(__thiscall* ConsoleFindFn)(void*, unsigned int);
inline void* ConsoleQuery(uintptr_t find, void* iface, unsigned int handle)
{
  void* list = *reinterpret_cast<void**>(reinterpret_cast<BYTE*>(iface) + 4);
  return list ? reinterpret_cast<ConsoleFindFn>(find)(list, handle) : NULL;
}
#endif

#ifdef UC_CONTROLLER_RUMBLE_MSG
namespace UCRumble
{
typedef DWORD(__cdecl* DispatchFn)(void*, DWORD);
DispatchFn Dispatch    = reinterpret_cast<DispatchFn>(UC_MSG_DISPATCH_ADDR);
bool       loggedFirst = false;

void OnRumble(const BYTE* message)
{
  const float speed    = *reinterpret_cast<const float*>(message + 0x10);
  const float duration = *reinterpret_cast<const float*>(message + 0x14);
  const float force    = *reinterpret_cast<const float*>(message + 0x18);
  if (!_finite(speed) || !_finite(duration) || !_finite(force))
    return;
  // same normalisation the game uses for its camera shake on this message
  const float byForce   = ConsoleRumbleCore::Clamp01(force / 70.0f);
  const float bySpeed   = ConsoleRumbleCore::Clamp01((speed - 3.0f) / 12.0f);
  const float intensity = byForce > bySpeed ? byForce : bySpeed;
  if (intensity < 0.02f || ConsoleRumble.impact <= 0.0f)
    return;
  g_consoleCore.ExternalCrash(intensity, ConsoleRumble);
  if (!loggedFirst)
  {
    loggedFirst = true;
    char msg[128];
    sprintf_s(msg, "ControllerRumble message: speed %.2f, duration %.2f, force %.2f -> intensity %.2f", speed, duration, force, intensity);
    XInputFFB_Log(msg);
  }
}

// replacement for the game's message send (thiscall message, 2 stack arguments, ret 8)
DWORD __fastcall SendHook(BYTE* message, void* /*edx*/, DWORD port, DWORD flags)
{
  if (ConsoleRumble.enabled && message && *reinterpret_cast<DWORD*>(message) == UC_CONTROLLER_RUMBLE_MSG)
    OnRumble(message);
  *reinterpret_cast<DWORD*>(message + 4) = port;
  return Dispatch(message, flags);
}
}  // namespace UCRumble

namespace UCStyle
{
typedef void(__thiscall* UpdateFn)(void*, float);
typedef int(__thiscall* IntFn)(void*);
typedef float(__thiscall* FloatFn)(void*);
typedef float(__thiscall* TireFloatFn)(void*, int);
typedef void*(__thiscall* TirePtrFn)(void*, int);
bool      loggedSuspension = false;
UpdateFn  OriginalUpdate = reinterpret_cast<UpdateFn>(UC_STYLEMAN_UPDATE_ADDR);
void*     g_owner        = NULL;
ULONGLONG g_ownerSeen    = 0;

bool Read(BYTE* self, CarFrame& out)
{
  __try
  {
    void* vehicle = *reinterpret_cast<void**>(self + UC_STYLE_VEHICLE_OFS);
    if (!vehicle || !reinterpret_cast<IntFn>(ConsoleVFunc(vehicle, UC_VEHICLE_ACTIVE_VFUNC))(vehicle))
      return false;
    out.speed        = reinterpret_cast<FloatFn>(ConsoleVFunc(vehicle, UC_VEHICLE_SPEED_VFUNC))(vehicle);
    void* suspension = *reinterpret_cast<void**>(self + UC_STYLE_SUSPENSION_OFS);
    out.wheels       = 4;
    out.wheelsDown   = suspension ? reinterpret_cast<IntFn>(ConsoleVFunc(suspension, UC_SUSPENSION_WHEELSDOWN_VFUNC))(suspension) : -1;
    out.surface      = -1.0f;
    ReadEngineIface(ConsoleQuery(UC_UCOM_FIND_ADDR, vehicle, UC_IENGINE_HANDLE), 0x2C, out, "Undercover");
    ReadGearboxIface(ConsoleQuery(UC_UCOM_FIND_ADDR, vehicle, UC_ITRANSMISSION_HANDLE), 0x14, out, "Undercover");
    if (!suspension)
      return _finite(out.speed) != 0;
    const uintptr_t vtable = *reinterpret_cast<uintptr_t*>(suspension);
    if (vtable == UC_CHASSIS_VTABLE)
    {
      // the player car: the ProStreet chassis interface
      static const ChassisSlots slots = {UC_CHASSIS_ONGROUND_VFUNC, UC_CHASSIS_COMPRESSION_VFUNC, UC_CHASSIS_SURFACE_VFUNC, UC_CHASSIS_SLIPRATIO_VFUNC,
                                         UC_CHASSIS_SLIPANGLE_VFUNC};
      ReadChassisTires(suspension, slots, fabsf(out.speed), out);
    }
    else if (vtable == UC_SUSPENSION_VTABLE)
    {
      // racer suspension: slip, skid and road surface per tire
      out.tireCount = 4;
      for (int i = 0; i < 4; ++i)
      {
        out.tireDown[i]    = out.wheelsDown > 0;  // the suspension has no per tire contact getter here
        out.tireSurface[i] = reinterpret_cast<TirePtrFn>(ConsoleVFunc(suspension, UC_TIRE_SURFACE_VFUNC))(suspension, i);
        out.tireSlip[i]    = reinterpret_cast<TireFloatFn>(ConsoleVFunc(suspension, UC_TIRE_SLIP_VFUNC))(suspension, i);
        out.tireSkid[i]    = reinterpret_cast<TireFloatFn>(ConsoleVFunc(suspension, UC_TIRE_SKID_VFUNC))(suspension, i);
        if (!_finite(out.tireSlip[i]))
          out.tireSlip[i] = 0.0f;
        if (!_finite(out.tireSkid[i]))
          out.tireSkid[i] = 0.0f;
      }
    }
    else if (!loggedSuspension)
    {
      loggedSuspension = true;
      char msg[112];
      sprintf_s(msg, "Undercover console rumble: unknown suspension class (vtable %08X), no tire data", static_cast<unsigned int>(vtable));
      XInputFFB_Log(msg);
    }
    return _finite(out.speed) != 0;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }
}

void Process(BYTE* self)
{
  const ULONGLONG now = GetTickCount64();
  // the first local player's StyleMan drives the pad; switch only when it stops updating
  if (g_owner != self)
  {
    if (g_owner && now - g_ownerSeen < 500)
      return;
    g_owner = self;
    g_consoleCore.Reset();
  }
  g_ownerSeen = now;

  CarFrame frame;
  if (!Read(self, frame))
  {
    g_consoleCore.Reset();
    return;
  }
  g_consoleCore.Process(frame, ConsoleRumble, "UC", &ConsoleSurfaceRow);
}

void __fastcall UpdateHook(void* self, void* /*edx*/, float dt)
{
  OriginalUpdate(self, dt);
  if (ConsoleRumble.enabled && self)
    Process(reinterpret_cast<BYTE*>(self));
}
}  // namespace UCStyle

inline void InstallUCRumble()
{
  if (!ConsoleRumble.enabled)
    return;
  XInputFFB_SetConsoleSmallMotor(false);  // the PS2 builds never started the small motor
  // the original send is: mov edx,[esp+8] / mov eax,[esp+4] - only patch the expected code
  const BYTE expected[] = {0x8B, 0x54, 0x24, 0x08, 0x8B, 0x44, 0x24, 0x04};
  if (memcmp(reinterpret_cast<void*>(UC_MSG_SEND_ADDR), expected, sizeof(expected)) != 0)
  {
    XInputFFB_Log("Undercover ControllerRumble hook skipped: unexpected game code (different exe version?)");
    return;
  }
  injector::MakeJMP(UC_MSG_SEND_ADDR, &UCRumble::SendHook, true);
  XInputFFB_Log("Undercover ControllerRumble hook installed");
  if (*reinterpret_cast<uintptr_t*>(UC_STYLEMAN_UPDATE_SLOT_ADDR) == UC_STYLEMAN_UPDATE_ADDR)
  {
    injector::WriteMemory<void*>(UC_STYLEMAN_UPDATE_SLOT_ADDR, reinterpret_cast<void*>(&UCStyle::UpdateHook), true);
    XInputFFB_Log("Undercover per frame car rumble hook installed");
  }
  else
    XInputFFB_Log("Undercover per frame car rumble hook skipped: unexpected vtable");
}
#endif

#ifdef PS_CONSOLE_RUMBLE
namespace PSRumble
{
typedef void(__thiscall* SetPortFn)(void*, int);
typedef void*(__thiscall* GetInterfaceFn)(void*);
typedef void*(__thiscall* FindFn)(void*, unsigned int);
typedef float(__thiscall* FloatFn)(void*);
typedef bool(__thiscall* WheelBoolFn)(void*, int);
typedef void*(__thiscall* WheelPtrFn)(void*, int);
typedef float(__thiscall* WheelFloatFn)(void*, int);

SetPortFn OriginalSetPort = reinterpret_cast<SetPortFn>(PS_PLAYER_SETPORT_ADDR);
void*     g_player        = NULL;
bool      g_loggedPlayer  = false;
bool      g_loggedPoll    = false;
ULONGLONG g_lastDump      = 0;
bool      g_dump          = false;  // Log=1

unsigned  g_loggedFail    = 0;      // stages whose failure was already logged (bit mask)

// UCOM::IUnknown query: every interface keeps a pointer to its owner's interface list at +4,
// `handle` is the interface id (the game does: mov ecx,[ecx+4] / push handle / call find)
inline void* Query(void* iface, unsigned int handle)
{
  void* list = *reinterpret_cast<void**>(reinterpret_cast<BYTE*>(iface) + 4);
  if (!list)
    return NULL;
  return reinterpret_cast<FindFn>(PS_UCOM_FIND_ADDR)(list, handle);
}

// one log line per failing stage, so a broken step shows up in the log without flooding it
inline bool Fail(unsigned stage, const char* what)
{
  if (!(g_loggedFail & (1u << stage)))
  {
    g_loggedFail |= 1u << stage;
    char msg[128];
    sprintf_s(msg, "Console rumble: ProStreet car not readable yet (%s)", what);
    XInputFFB_Log(msg);
  }
  return false;
}

void __fastcall SetPortHook(void* self, void* /*edx*/, int port)
{
  OriginalSetPort(self, port);
  if (port == 0)
  {
    g_player = self;
    g_consoleCore.Reset();
    if (!g_loggedPlayer)
    {
      g_loggedPlayer = true;
      char msg[96];
      sprintf_s(msg, "Console rumble: ProStreet player for port 0 captured (%p)", self);
      XInputFFB_Log(msg);
    }
  }
  else if (self == g_player)
    g_player = NULL;
}

bool PlayerAlive(void* player)
{
  __try
  {
    const uintptr_t vt = *reinterpret_cast<uintptr_t*>(player);
    if (vt != PS_PLAYER_VTABLE1 && vt != PS_PLAYER_VTABLE2)
      return false;
    return *reinterpret_cast<int*>(reinterpret_cast<BYTE*>(player) + 0x18) == 0;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }
}

bool ReadCar(void* player, CarFrame& out, void** chassisOut)
{
  __try
  {
    void* simable = reinterpret_cast<GetInterfaceFn>(ConsoleVFunc(player, 0x04))(player);
    if (!simable)
      return Fail(0, "no simable: not in a race");
    void* vehicle = Query(simable, PS_IVEHICLE_HANDLE);
    if (!vehicle)
      return Fail(1, "no IVehicle on the simable");
    void* chassis = Query(vehicle, PS_ICHASSIS_HANDLE);
    if (!chassis)
      return Fail(2, "no IChassis on the vehicle");
    *chassisOut    = chassis;
    out.speed      = reinterpret_cast<FloatFn>(ConsoleVFunc(vehicle, PS_VEHICLE_SPEED_VFUNC))(vehicle);
    static const ChassisSlots slots = {PS_CHASSIS_ONGROUND_VFUNC, PS_CHASSIS_COMPRESSION_VFUNC, PS_CHASSIS_SURFACE_VFUNC, PS_CHASSIS_SLIPRATIO_VFUNC,
                                       PS_CHASSIS_SLIPANGLE_VFUNC};
    ReadChassisTires(chassis, slots, _finite(out.speed) ? fabsf(out.speed) : 0.0f, out);
    if (!_finite(out.speed))
      return Fail(3, "car speed is not a number");
    ReadEngineIface(Query(vehicle, PS_IENGINE_HANDLE), 0x30, out, "ProStreet");
    ReadGearboxIface(Query(vehicle, PS_ITRANSMISSION_HANDLE), 0x14, out, "ProStreet");
    return true;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return Fail(4, "exception while reading the car");
  }
}

// calibration aid (Log=1): the per tire values of the chassis, once every 2 s while driving
void DumpChassis(void* chassis, const CarFrame& car)
{
  const ULONGLONG now = GetTickCount64();
  if (now - g_lastDump < 2000 || fabsf(car.speed) < 1.0f)
    return;
  g_lastDump = now;
  __try
  {
    static const unsigned int slots[] = {0x0C, 0x24, 0x44, 0x4C, 0x50, 0x68, 0x7C, 0x80};
    char msg[512];
    int  n = sprintf_s(msg, "PS chassis: speed %.2f down %d skid %.2f slip %.2f/%.2f/%.2f/%.2f |", car.speed, car.wheelsDown, car.tireSkid[0],
                       car.tireSlip[0], car.tireSlip[1], car.tireSlip[2], car.tireSlip[3]);
    for (unsigned int s : slots)
    {
      n += sprintf_s(msg + n, sizeof(msg) - n, " %02X:", s);
      for (int i = 0; i < 4; ++i)
        n += sprintf_s(msg + n, sizeof(msg) - n, "%s%.2f", i ? "/" : "", reinterpret_cast<WheelFloatFn>(ConsoleVFunc(chassis, s))(chassis, i));
    }
    XInputFFB_Log(msg);
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
  }
}

// ---------------------------------------------------------------------------------------------------
// The PS2 build's own rumble methods (SLUS_216.58, IFeedback vtable 0x602E48). The PC executable kept
// the interface and its callers, but every method is an empty stub; the stubs of the player's
// IFeedback are replaced here and do what the PS2 methods did:
//   0x1C tire slip   (surface, x, lo, hi, w): band lo..hi, falls off above hi, shaped by w -> slip table
//   0x40 slip angle  (surface, angle rad, lo, hi): band lo..hi, falls off to 45 deg, grows again past
//                    45 deg (spinning)                                         -> slip table 0x35A8EADA
//   0x20 skid        (surface, x, y): x < -0.75 (going backwards) = full        -> skid table
//   0x3C skid 2      (surface, x, y): the same capped to 0.4, peak at 0.3       -> skid table
//   0x2C boost       (on): 2 s decay 1 -> 0.5 when it switches on
//   0x48 hit         (type, attributes, size): 0.3 s decay, type 0/2 only
// mixer (0x3FEF20): big motor = max(slip rows 0+1, skid rows 0+1, crash, boost, hit) x 255. The
// rolling table is computed by the PS2 build but never reaches the pad, so it is not ported.
// Crashes and landings (0x4C) stay with the shared engine, whose formulas are the same.
// ---------------------------------------------------------------------------------------------------
namespace Feedback
{
struct Osc
{
  float phase, freq, amp, offset;
};
struct Env
{
  float t, dur, start, end;
};
Osc        g_slip[2] = {}, g_skid[2] = {};
Env        g_boost = {}, g_hit = {};
bool       g_boostOn  = false;
double     g_lastTire = -10.0;  // last tire call, the port is live while they keep coming
double     g_lastMix  = 0.0;
unsigned   g_logged   = 0;      // slots whose first call was logged (bit = slot / 4)
void*      g_surfaces[4] = {};  // the road surfaces the chassis reported last frame

const unsigned int kSlipKey  = 0x0C149044;
const unsigned int kAngleKey = 0x35A8EADA;
const unsigned int kSkidKey  = 0x8FD11D27;

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

bool IsPlayer(void* self)
{
  if (!g_player)
    return false;
  __try
  {
    return *reinterpret_cast<void**>(reinterpret_cast<BYTE*>(g_player) + PS_PLAYER_FEEDBACK_OFS) == self;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }
}

void LogFirst(unsigned slot, const DWORD* args, int count, bool player)
{
  const unsigned bit = 1u << (slot / 4);
  if (!ConsoleRumble.log || (g_logged & bit))
    return;
  g_logged |= bit;
  char msg[256];
  int  n = sprintf_s(msg, "PS feedback call %02X (%s):", slot, player ? "player" : "other car");
  for (int i = 0; i < count; ++i)
    n += sprintf_s(msg + n, sizeof(msg) - n, " %08X(%.3g)", static_cast<unsigned>(args[i]), *reinterpret_cast<const float*>(&args[i]));
  XInputFFB_Log(msg);
}

// the stack argument that is the road surface: one the chassis reported, else the first one
int SurfaceArg(const DWORD* args, int count)
{
  for (int i = 0; i < count; ++i)
    for (void* s : g_surfaces)
      if (s && reinterpret_cast<void*>(args[i]) == s)
        return i;
  return 0;
}

// rows 0/1 of a surface table into an oscillator pair (PS2 0x409F98, every value keeps the frame max)
void Table(void* surface, unsigned int key, float input, Osc* pair)
{
  if (!surface || !_finite(input) || ConsoleRumble.road <= 0.0f)
    return;
  for (int r = 0; r < 2; ++r)
  {
    const float* row = ConsoleSurfaceRow(surface, key, r);
    if (!row)
      return;
    const float in0 = row[3], in1 = row[7];
    if (!(in0 <= input) || !(in0 < in1))
      continue;
    float t = (input - in0) / (in1 - in0);
    if (t > 1.0f)
      t = 1.0f;
    Osc&        o      = pair[r];
    const float freq   = row[0] + (row[4] - row[0]) * t;
    const float amp    = (row[1] + (row[5] - row[1]) * t) * ConsoleRumble.road;
    const float offset = (row[2] + (row[6] - row[2]) * t) * ConsoleRumble.road;
    if (freq > o.freq)
      o.freq = freq;
    if (amp > o.amp)
      o.amp = amp;
    if (offset > o.offset)
      o.offset = offset;
  }
}

float Band(float x, float lo, float hi)
{
  const float d = hi - lo;
  return d > 1e-6f ? Clamp01((x - lo) / d) : 0.0f;
}

// split the stack arguments into the surface and the floats, in order
void* Split(const DWORD* args, int count, float* floats)
{
  const int s = SurfaceArg(args, count);
  for (int i = 0, k = 0; i < count; ++i)
    if (i != s)
      floats[k++] = *reinterpret_cast<const float*>(&args[i]);
  return reinterpret_cast<void*>(args[s]);
}

void __fastcall Slip(void* self, void*, DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
  const DWORD args[5] = {a0, a1, a2, a3, a4};
  const bool  player  = IsPlayer(self);
  LogFirst(0x1C, args, 5, player);
  if (!player)
    return;
  float f[4];
  void* surface = Split(args, 5, f);
  const float x = f[0], lo = f[1], hi = f[2], w = f[3];
  float t;
  if (x < hi)
    t = Band(x, lo, hi);
  else
    t = lo > 1e-6f ? 1.0f - Clamp01((x - hi) / lo) : 1.0f;
  const float input = t > 0.0f ? powf(t, 2.0f * (1.0f - w)) * w : 0.0f;
  g_lastTire = ConsoleRumbleCore::Now();
  Table(surface, kSlipKey, input, g_slip);
}

void __fastcall Skid(void* self, void*, DWORD a0, DWORD a1, DWORD a2)
{
  const DWORD args[3] = {a0, a1, a2};
  const bool  player  = IsPlayer(self);
  LogFirst(0x20, args, 3, player);
  if (!player)
    return;
  float f[2];
  void* surface = Split(args, 3, f);
  const float x = f[0], y = f[1];
  float input = 0.0f;
  if (x < -0.75f)
    input = 1.0f;
  else if (y < x)
    input = Clamp01((x - y) / (2.0f - y));
  g_lastTire = ConsoleRumbleCore::Now();
  Table(surface, kSkidKey, input, g_skid);
}

void __fastcall Skid2(void* self, void*, DWORD a0, DWORD a1, DWORD a2)
{
  const DWORD args[3] = {a0, a1, a2};
  const bool  player  = IsPlayer(self);
  LogFirst(0x3C, args, 3, player);
  if (!player)
    return;
  float f[2];
  void* surface = Split(args, 3, f);
  const float x = f[0], y = f[1];
  float input = 0.0f;
  if (x < -0.75f)
    input = 1.0f;
  else if (y < x && x < 0.3f)
    input = Band(x, y, 0.3f) * 0.4f;
  else if (x > 0.3f)
    input = (1.0f - Clamp01((x - 0.3f) / 0.7f)) * 0.4f;
  g_lastTire = ConsoleRumbleCore::Now();
  Table(surface, kSkidKey, input, g_skid);
}

void __fastcall Angle(void* self, void*, DWORD a0, DWORD a1, DWORD a2, DWORD a3)
{
  const DWORD args[4] = {a0, a1, a2, a3};
  const bool  player  = IsPlayer(self);
  LogFirst(0x40, args, 4, player);
  if (!player)
    return;
  float f[3];
  void* surface = Split(args, 4, f);
  const float a = f[0], lo = f[1], hi = f[2];
  float       x = fabsf(a);
  if (a > 1.5707964f)
    x = 3.1415927f - a;
  float input;
  if (x < hi)
    input = Band(x, lo, hi) * 0.7f;
  else if (x < 0.78538f)
    input = (1.0f - (lo > 1e-6f ? Clamp01((x - hi) / lo) : 0.0f)) * 0.7f + 0.1f;
  else
    input = Clamp01((x - 0.785398f) / 0.174533f);
  g_lastTire = ConsoleRumbleCore::Now();
  Table(surface, kAngleKey, input, g_slip);
}

void __fastcall Boost(void* self, void*, DWORD a0, DWORD a1)
{
  const DWORD args[2] = {a0, a1};
  const bool  player  = IsPlayer(self);
  LogFirst(0x2C, args, 2, player);
  if (!player)
    return;
  const bool on = (a0 & 0xFF) != 0;
  if (on && !g_boostOn)
    g_boost = {2.0f, 2.0f, 1.0f, 0.5f};
  else if (!on && g_boostOn)
    g_boost = {};
  g_boostOn = on;
}

float Attribute(void* instance, unsigned int key)
{
  __try
  {
    const float* v = reinterpret_cast<ConsoleGetAttributeFn>(CR_ATTRIB_GETPTR_ADDR)(instance, key, 0);
    return v && _finite(*v) ? *v : 0.0f;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return 0.0f;
  }
}

void __fastcall Hit(void* self, void*, DWORD a0, DWORD a1, DWORD a2)
{
  const DWORD args[3] = {a0, a1, a2};
  const bool  player  = IsPlayer(self);
  LogFirst(0x48, args, 3, player);
  if (!player || ConsoleRumble.impact <= 0.0f)
    return;
  const int   type = static_cast<int>(a0);
  void*       attr = reinterpret_cast<void*>(a1);
  const float size = *reinterpret_cast<const float*>(&a2);
  if (!_finite(size) || !(Attribute(attr, 0xE289A6B0) < size) || (type != 0 && type != 2))
    return;
  const float start = Clamp01(size * Attribute(attr, 0x2D1022A0)) * ConsoleRumble.impact;
  g_hit             = {0.3f, 0.3f, start, 0.1f * ConsoleRumble.impact};
}

// the rest are only logged (Log=1) to see what the game reports
void __fastcall Seen1(void* self, void*, DWORD a0) { LogFirst(0x30, &a0, 1, IsPlayer(self)); }
void __fastcall Collision(void* self, void*, DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
  const DWORD args[5] = {a0, a1, a2, a3, a4};
  LogFirst(0x4C, args, 5, IsPlayer(self));
}

float EnvValue(Env& e, float dt)
{
  if (!(e.t > 0.0f && e.dur > 0.0f))
    return 0.0f;
  e.t -= dt;
  const float v = e.end + (e.start - e.end) * e.t / e.dur;
  return v > 0.0f ? v : 0.0f;
}

float PairValue(Osc* pair, float dt)
{
  float sum = 0.0f;
  for (int i = 0; i < 2; ++i)
  {
    Osc& o = pair[i];
    float v = o.offset;
    if (o.freq * o.amp > 0.0f)
    {
      o.phase += o.freq * dt;
      if (o.phase > 1.0f)
        o.phase -= floorf(o.phase);
      v += sinf(o.phase * 6.2831853f) * o.amp;
    }
    sum += v;
    o.freq = o.amp = o.offset = 0.0f;  // written again by the next frame's calls
  }
  return sum;
}

// once per frame: the level of the PS2 mixer, false while the game does not call the methods
bool Mix(float& level)
{
  const double now = ConsoleRumbleCore::Now();
  float        dt  = static_cast<float>(now - g_lastMix);
  g_lastMix        = now;
  if (!(dt > 0.0f) || dt > 0.25f)
    dt = 0.0f;
  float v = PairValue(g_slip, dt);
  const float skid = PairValue(g_skid, dt);
  if (skid > v)
    v = skid;
  const float boost = EnvValue(g_boost, dt);
  if (boost > v)
    v = boost;
  const float hit = EnvValue(g_hit, dt);
  if (hit > v)
    v = hit;
  level = Clamp01(v);
  return now - g_lastTire < 0.5;
}

void Install()
{
  struct Slot
  {
    unsigned int offset;
    uintptr_t    stub;
    void*        hook;
  };
  const Slot slots[] = {
      {0x1C, 0x0082D870, reinterpret_cast<void*>(&Slip)},  {0x20, 0x0044AC10, reinterpret_cast<void*>(&Skid)},
      {0x2C, 0x007B55E0, reinterpret_cast<void*>(&Boost)}, {0x30, 0x007C71A0, reinterpret_cast<void*>(&Seen1)},
      {0x3C, 0x0044AC10, reinterpret_cast<void*>(&Skid2)}, {0x40, 0x0087E0A0, reinterpret_cast<void*>(&Angle)},
      {0x48, 0x0044AC10, reinterpret_cast<void*>(&Hit)},   {0x4C, 0x0082D870, reinterpret_cast<void*>(&Collision)},
  };
  int patched = 0;
  for (const Slot& s : slots)
  {
    const uintptr_t addr = PS_FEEDBACK_VTABLE + s.offset;
    if (*reinterpret_cast<uintptr_t*>(addr) == s.stub)
    {
      injector::WriteMemory<void*>(addr, s.hook, true);
      ++patched;
    }
  }
  char msg[112];
  sprintf_s(msg, "Console rumble: ProStreet IFeedback methods hooked (%d/8, PS2 tire rumble port)", patched);
  XInputFFB_Log(msg);
}
}  // namespace Feedback

// called from the input device poll (main thread, once per frame)
void PollFrame()
{
  if (!ConsoleRumble.enabled || !g_player)
    return;
  static bool loggedRunning = false;
  if (!loggedRunning)
  {
    loggedRunning = true;
    XInputFFB_Log("Console rumble: ProStreet per frame poll running");
  }
  if (!PlayerAlive(g_player))
  {
    g_player = NULL;
    g_consoleCore.Reset();
    XInputFFB_Log("Console rumble: ProStreet player object gone (wrong vtable or port)");
    return;
  }
  CarFrame frame;
  void*    chassis = NULL;
  if (!ReadCar(g_player, frame, &chassis))
  {
    g_consoleCore.Reset();
    return;
  }
  if (!g_loggedPoll)
  {
    g_loggedPoll = true;
    XInputFFB_Log("Console rumble: reading the ProStreet car from the per frame poll");
  }
  if (g_dump)
    DumpChassis(chassis, frame);
  for (int i = 0; i < 4; ++i)
    Feedback::g_surfaces[i] = frame.tireDown[i] ? frame.tireSurface[i] : NULL;
  if (!ConsoleRumble.modern)
  {
    // the game's own tire calls replace the MW style tables once they arrive
    float      level = 0.0f;
    const bool live  = Feedback::Mix(level);
    static bool loggedLive = false;
    if (live && !loggedLive)
    {
      loggedLive = true;
      XInputFFB_Log("Console rumble: ProStreet PS2 tire methods are being called, using the ProStreet PS2 mixer");
    }
    // without tire calls the pairs are silent and only the boost / hit envelopes can add to it
    g_consoleCore.SetExternal(live, level);
  }
  g_consoleCore.Process(frame, ConsoleRumble, "PS", &ConsoleSurfaceRow);
}
}  // namespace PSRumble

inline void InstallPSRumble()
{
  if (!ConsoleRumble.enabled)
    return;
  XInputFFB_SetConsoleSmallMotor(false);
  int             patched = 0;
  const uintptr_t slots[] = {PS_PLAYER_SETPORT_SLOT1, PS_PLAYER_SETPORT_SLOT2};
  for (uintptr_t slot : slots)
  {
    if (*reinterpret_cast<uintptr_t*>(slot) == PS_PLAYER_SETPORT_ADDR)
    {
      injector::WriteMemory<void*>(slot, reinterpret_cast<void*>(&PSRumble::SetPortHook), true);
      ++patched;
    }
  }
  XInputFFB_Log(patched ? "Console rumble: ProStreet player port hook installed (per frame car polling)"
                        : "Console rumble: ProStreet player port hook skipped (unexpected vtable, exe is not 1.1?)");
  if (patched)
    PSRumble::Feedback::Install();
}
#endif

#ifdef FFB_FEEDBACK_VTABLE_ADDR

namespace ConsoleRumbleImpl
{
typedef void*(__thiscall* GetInterfaceFn)(void*);
typedef void(__thiscall* QueryFn)(void*, void**);
typedef float(__thiscall* SpeedFn)(void*);
typedef bool(__thiscall* WheelBoolFn)(void*, int);
typedef void*(__thiscall* WheelPtrFn)(void*, int);
typedef float(__thiscall* WheelFloatFn)(void*, int);
typedef const float*(__thiscall* WheelVecFn)(void*, int);
typedef void(__thiscall* FeedbackUpdateFn)(void*, void*);

FeedbackUpdateFn   OriginalUpdate = reinterpret_cast<FeedbackUpdateFn>(FFB_FEEDBACK_UPDATE_ADDR);
volatile ULONGLONG g_lastUpdate   = 0;

// Mirrors the data access in the game's own feedback Update (`player` is what Update receives:
// the IPlayer). Guarded with SEH so a car in an unexpected state can never take the game down.
bool ReadCar(void* player, CarFrame& out)
{
  __try
  {
    void* simable = reinterpret_cast<GetInterfaceFn>(ConsoleVFunc(player, 0x04))(player);
    if (!simable)
      return false;
    void* vehicle = NULL;
    reinterpret_cast<QueryFn>(FFB_CAR_QI_VEHICLE_ADDR)(simable, &vehicle);
    if (!vehicle)
      return false;
    void* wheels = NULL;
    reinterpret_cast<QueryFn>(FFB_CAR_QI_WHEELS_ADDR)(vehicle, &wheels);
    if (!wheels)
      return false;

    out.speed          = reinterpret_cast<SpeedFn>(ConsoleVFunc(vehicle, FFB_VEHICLE_SPEED_VFUNC))(vehicle);
    ReadEngineIface(ConsoleQuery(FFB_UCOM_FIND_ADDR, simable, FFB_IENGINE_HANDLE), FFB_ENGINE_NOS_VFUNC, out, "MW/Carbon");
    ReadGearboxIface(ConsoleQuery(FFB_UCOM_FIND_ADDR, simable, FFB_ITRANSMISSION_HANDLE), FFB_TRANS_SHIFTING_VFUNC, out, "MW/Carbon");
    out.wheels         = 4;
    out.wheelsDown     = 0;
    out.tireCount      = 4;
    out.hasCompression = true;
    float angles[4]    = {};
    float vel[3]       = {};
    int   velCount     = 0;
    for (int i = 0; i < 4; ++i)
    {
      // ISuspension: IsWheelOnGround 0x24, GetCompression 0x28, GetWheelSlip 0x30, GetWheelSkid 0x38,
      // GetWheelSlipAngle 0x3C, GetWheelRoadSurface 0x44, GetWheelVelocity 0x48
      out.tireDown[i]    = reinterpret_cast<WheelBoolFn>(ConsoleVFunc(wheels, 0x24))(wheels, i);
      const float c      = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(wheels, 0x28))(wheels, i);
      out.compression[i] = _finite(c) ? c : 0.0f;
      const float* v     = reinterpret_cast<WheelVecFn>(ConsoleVFunc(wheels, 0x48))(wheels, i);
      if (v && _finite(v[0]) && _finite(v[1]) && _finite(v[2]))
      {
        vel[0] += v[0];
        vel[1] += v[1];
        vel[2] += v[2];
        ++velCount;
      }
      if (!out.tireDown[i])
        continue;
      ++out.wheelsDown;
      out.tireSurface[i] = reinterpret_cast<WheelPtrFn>(ConsoleVFunc(wheels, 0x44))(wheels, i);
      out.tireSlip[i]    = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(wheels, CR_TIRE_SLIP_VFUNC))(wheels, i);
      out.tireSkid[i]    = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(wheels, CR_TIRE_SKID_VFUNC))(wheels, i);
      if (!_finite(out.tireSlip[i]))
        out.tireSlip[i] = 0.0f;
      if (!_finite(out.tireSkid[i]))
        out.tireSkid[i] = 0.0f;
      // the slip angle is a 16 bit game angle scaled to turns (1.0 = 360 degrees)
      const float a = reinterpret_cast<WheelFloatFn>(ConsoleVFunc(wheels, 0x3C))(wheels, i);
      angles[i]     = (_finite(a) && fabsf(a) <= 0.5f) ? a * 360.0f : 0.0f;
    }
    out.slipAngle = CommonSlipAngle(angles, out.tireDown, 4);
    if (velCount == 4)
    {
      out.hasVelocity = true;
      for (int k = 0; k < 3; ++k)
        out.velocity[k] = vel[k] * 0.25f;
    }
    return _finite(out.speed) != 0;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }
}

void Process(void* player, const char* tag)
{
  CarFrame frame;
  if (!ReadCar(player, frame))
  {
    g_consoleCore.Reset();
    return;
  }
  g_consoleCore.Process(frame, ConsoleRumble, tag, &ConsoleSurfaceRow);
}

void __fastcall UpdateHook(void* self, void* /*edx*/, void* player)
{
  OriginalUpdate(self, player);
  // only the first player's port drives the XInput pad
  if (ConsoleRumble.enabled && player && *reinterpret_cast<int*>(reinterpret_cast<BYTE*>(self) + 0x18) == 0)
  {
    g_lastUpdate = GetTickCount64();
    Process(player, "feedback update");
  }
}

#ifdef FFB_PLAYER_SETPORT_ADDR
// MW: HumanPlayer::SetControllerPort(port) - remember the player that owns port 0
typedef void(__thiscall* SetPortFn)(void*, int);
SetPortFn OriginalSetPort = reinterpret_cast<SetPortFn>(FFB_PLAYER_SETPORT_ADDR);
void*     g_player        = NULL;
bool      g_loggedPlayer  = false;
bool      g_loggedPoll    = false;

void __fastcall SetPortHook(void* self, void* /*edx*/, int port)
{
  OriginalSetPort(self, port);
  if (port == 0)
  {
    g_player = self;
    g_consoleCore.Reset();
    if (!g_loggedPlayer)
    {
      g_loggedPlayer = true;
      char msg[96];
      sprintf_s(msg, "Console rumble: player for port 0 captured (%p)", self);
      XInputFFB_Log(msg);
    }
  }
  else if (self == g_player)
    g_player = NULL;
}

bool PlayerAlive(void* player)
{
  __try
  {
    const uintptr_t vt = *reinterpret_cast<uintptr_t*>(player);
    if (vt != FFB_PLAYER_VTABLE1 && vt != FFB_PLAYER_VTABLE2)
      return false;
    // the port SetControllerPort stored
    return *reinterpret_cast<int*>(reinterpret_cast<BYTE*>(player) + 0x18) == 0;
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }
}

// called from the input device poll (main thread, once per frame)
void PollFrame()
{
  if (!ConsoleRumble.enabled || !g_player)
    return;
  // the game's own Update drives it when it runs
  if (GetTickCount64() - g_lastUpdate < 200)
    return;
  if (!PlayerAlive(g_player))
  {
    g_player = NULL;
    g_consoleCore.Reset();
    XInputFFB_Log("Console rumble: player object gone");
    return;
  }
  CarFrame frame;
  if (!ReadCar(g_player, frame))
  {
    g_consoleCore.Reset();
    return;
  }
  if (!g_loggedPoll)
  {
    g_loggedPoll = true;
    XInputFFB_Log("Console rumble: reading the car from the per frame poll");
  }
  g_consoleCore.Process(frame, ConsoleRumble, "MW", &ConsoleSurfaceRow);
}
#endif
}  // namespace ConsoleRumbleImpl

inline void InstallConsoleRumble()
{
  if (!ConsoleRumble.enabled)
    return;
  XInputFFB_SetConsoleSmallMotor(false);  // the PS2 builds never started the small motor
  injector::WriteMemory<void*>(FFB_FEEDBACK_VTABLE_ADDR + 4, reinterpret_cast<void*>(&ConsoleRumbleImpl::UpdateHook), true);
  XInputFFB_Log("Console rumble hook installed on the game's feedback component");
#ifdef FFB_PLAYER_SETPORT_ADDR
  int             patched = 0;
  const uintptr_t slots[] = {FFB_PLAYER_SETPORT_SLOT1, FFB_PLAYER_SETPORT_SLOT2};
  for (uintptr_t slot : slots)
  {
    if (*reinterpret_cast<uintptr_t*>(slot) == FFB_PLAYER_SETPORT_ADDR)
    {
      injector::WriteMemory<void*>(slot, reinterpret_cast<void*>(&ConsoleRumbleImpl::SetPortHook), true);
      ++patched;
    }
  }
  XInputFFB_Log(patched ? "Console rumble: player port hook installed (per frame car polling)" : "Console rumble: player port hook skipped (unexpected vtable)");
#endif
}

#endif
