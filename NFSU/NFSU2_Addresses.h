#pragma once
#define GAMEFLOWMANAGER_STATUS_ADDR 0x008654A4
#define JOYSTICKTYPE_P1_ADDR 0x00864788
#define JOYSTICKTYPE_P2_ADDR 0x00864789
#define NUMSCANNERCONFIGS_ADDR 0x007FE770
#define DEVICE_COUNT_ADDR 0x00870764
#define GAME_HWND_ADDR 0x00870990
#define JOY2_ADDR 0x865768

// functions
#define INITJOY_ADDR 0x00579550
void(*FESendKeystroke)(unsigned int key) = (void(*)(unsigned int))0x0055DBD0;


// injection addresses
#define INITJOY_CALL_ADDR 0x0057ED80

#define ACTUALREADJOYDATA_CALL_ADDR1 0x005D2C97

#define EVENTGEN_JMP_ADDR_ENTRY 0x005C19D7
#define EVENTGEN_JMP_ADDR_EXIT 0x005C20D4

// NFSU2 - no FE hooks (for now...)
//#define FENG_SENDMSG_HOOK_ADDR 0x004F7C08

#define DINPUTENUM_JMP_ADDR_ENTRY 0x005D04B3
#define DINPUTENUM_JMP_ADDR_EXIT 0x005D04C8

#define JOYBUFFER_JMP_ADDR_ENTRY 0x005CFD7D
#define JOYBUFFER_JMP_ADDR_EXIT 0x5CFFDE
// start of the per-channel force feedback update loop inside the joystick buffer function
#define JOYBUFFER_FFB_LOOP_ADDR 0x5CFE0D

#define SCANNERCONFIG_POINTER_ADDR 0x00572149

#define WNDPROC_POINTER_ADDR 0x5D25A5

#define FINDSCANNERCONFIG_ADDR 0x00572120

#define LASTCONTROLLED_KB 0
#define LASTCONTROLLED_CONTROLLER 1
unsigned int LastControlledDevice = 0; // 0 = keyboard, 1 = controller
unsigned int LastControlledDeviceOldState = 0;

#define STEER_HANDLER_ADDR1 0x0041E083
#define STEER_HANDLER_ADDR2 0x0041E09A
#define REALDRIVER_STEER_OFFSET 0x2C8 

#define DISABLE_WHEEL_ADDR 0x005D2C83

// console style rumble: the player's car force feedback update (thiscall, this->car, float, port)
#define CR_FEEDBACK_CALL_ADDR1 0x0041E022
#define CR_FEEDBACK_CALL_ADDR2 0x004220CE
#define CR_FEEDBACK_FUNC_ADDR 0x00406460
#define CR_RACE_STATE_PTR_ADDR 0x008900D8
#define CR_CAR_VELOCITY_OFS 0x70
#define CR_CAR_SUSPENSION_OFS 0x370
#define CR_CAR_WHEEL_GROUND_OFS 0x390
#define CR_CAR_SURFACE_OFS 0x394
// the console rumble engine (same code as the PS2 build): channel 0 level of port 0, ports 0x60 apart
#define CR_RUMBLE_LEVEL_ADDR 0x008653D8
#define CR_RUMBLE_PORT_STRIDE 0x60
#define CR_RUMBLE_LOOP_ADDR 0x0057261F      // mov ebp, 0x8653D8 (main loop channel update)
#define CR_RUMBLE_LOOP_OPCODE 0xBD
#define CR_RUMBLE_LOOP_IMM 0x008653D8
#define CR_RUMBLE_FLAG_CHECK_ADDR 0x005726F0 // mov eax, [rumble enabled] in PlayRumble
#define CR_RUMBLE_ENABLED_ADDR 0x007FAA14
// modern rumble: the player's drivetrain (car + 0x34): engine at +0x48 (rpm in rad/s at +0x14, spec
// {idle, redline, max rpm} at +0x18, nitrous stage at +0x84 (> 0 while it fires), fuel cut flag at
// +0x88), gearbox at +0x4c (shift timer at +0x5c, the PS2 shift rumble event); per tire surface id
// (25 = rumble strip) and the tire slip vectors (valid while the flag is set)
#define CR_CAR_DRIVE_OFS 0x34
#define CR_ENGINE_LIMITER_OFS 0x88
#define CR_CAR_TIRE_SURFACE_OFS 0x3A4
#define CR_CAR_TIRE_SLIP_OFS 0x3B4
#define CR_CAR_TIRE_SLIP_FLAG_OFS 0x46C
// the car's heading (16 bit angle, car + 0x40 body + 0x3CC) and the game's angle of a 2D vector
// (cdecl, x, y -> 16 bit angle): the signed slip angle of the PS2 slide rumble event
#define CR_CAR_HEADING_OFS 0x40C
#define CR_ANGLE_FUNC_ADDR 0x0043C570

// audio: the main loop calls the sound manager update (thiscall, float dt) every frame, but it only runs
// when more than 15 ms passed since its last run (timestamp at this + 0xA4) and then uses only the
// current frame's dt. Above ~66 fps the audio clock runs slow (180 fps: a third of real time).
#define AUDIO_UPDATE_CALL_ADDR 0x005814A8
#define AUDIO_UPDATE_ADDR 0x00483B40
#define AUDIO_UPDATE_STAMP_OFS 0xA4
