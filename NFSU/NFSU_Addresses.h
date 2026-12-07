#pragma once
#ifndef GAME_UG
#define GAME_UG
#endif

// commented out old addresses, kept for reference
/*
#define JOYBUTTONS1_ADDR 0x00719780
#define JOYBUTTONS2_ADDR 0x00719784
#define THROTTLE_AXIS_ADDR 0x00719788
#define BRAKE_AXIS_ADDR 0x00719789
#define STEER_AXIS_ADDR 0x0071978A
*/
#define FE_WINDOWS_KEY_CODE_ADDR 0x007363B1
#define GAMEFLOWMANAGER_STATUS_ADDR 0x0077A920
#define CURRENT_MENUPKG_ADDR 0x72CDD0
#define FEMOUSECURSOR_BUTTONPRESS_ADDR 0x007064B0
#define FEMOUSECURSOR_CARORBIT_X_ADDR 0x007064A4
#define FEMOUSECURSOR_CARORBIT_Y_ADDR 0x007064A8
#define NUMSCANNERCONFIGS_ADDR 0x00704140
#define JOYSTICKTYPE_P1_ADDR 0x007306C4
#define JOYSTICKTYPE_P2_ADDR 0x007306C5
#define DEVICE_COUNT_ADDR 0x736504
#define GAME_HWND_ADDR 0x00736380
#define JOY2_ADDR 0x73B3EC

// functions
#define INITJOY_ADDR 0x005741C0

// injection addresses
#define ACTUALREADJOYDATA_CALL_ADDR1 0x0040A7B5
#define ACTUALREADJOYDATA_CALL_ADDR2 0x0040164C
#define ACTUALREADJOYDATA_CALL_ADDR3 0x00401921

#define EVENTGEN_JMP_ADDR_ENTRY 0x004071B8
#define EVENTGEN_JMP_ADDR_EXIT 0x004075D1

#define FENG_SENDMSG_HOOK_ADDR 0x004F7C08

#define DINPUTENUM_JMP_ADDR_ENTRY 0x00405695
#define DINPUTENUM_JMP_ADDR_EXIT 0x004056AA

#define JOYBUFFER_JMP_ADDR_ENTRY 0x00405992
#define JOYBUFFER_JMP_ADDR_EXIT 0x00405BD6
// start of the per-channel force feedback update loop inside the joystick buffer function
#define JOYBUFFER_FFB_LOOP_ADDR 0x00405A1D

#define SCANNERCONFIG_POINTER_ADDR 0x00574A22

#define INITJOY_CALL_ADDR 0x00447271

#define OPTIONSSELECTOR_VTABLE_FUNC_ADDR 0x006C3E54

#define WNDPROC_POINTER_ADDR 0x4088FC

#define STEER_HANDLER_ADDR1 0x00461213
#define STEER_HANDLER_ADDR2 0x00461229
#define REALDRIVER_STEER_OFFSET 0x28C

#define CONFIG_JOY_INDEX_ADDR 0x00736344

// console style rumble: the player's car force feedback update (ecx = car, eax = port, no stack args)
#define CR_FEEDBACK_CALL_ADDR1 0x00420D74
#define CR_FEEDBACK_CALL_ADDR2 0
#define CR_FEEDBACK_FUNC_ADDR 0x00429620
#define CR_FEEDBACK_REGCALL 1
#define CR_RACE_STATE_PTR_ADDR 0x007361F0
#define CR_CAR_VELOCITY_OFS 0x70
#define CR_CAR_SUSPENSION_OFS 0x330
#define CR_CAR_WHEEL_GROUND_OFS 0x350
#define CR_CAR_SURFACE_OFS 0x354
// the console rumble engine (same code as the PS2 build): channel 0 level of port 0, ports 0x60 apart
#define CR_RUMBLE_LEVEL_ADDR 0x0073B180
#define CR_RUMBLE_PORT_STRIDE 0x60
#define CR_RUMBLE_LOOP_ADDR 0x004479DE      // mov edi, 0x73B158 (main loop channel update)
#define CR_RUMBLE_LOOP_OPCODE 0xBF
#define CR_RUMBLE_LOOP_IMM 0x0073B158
#define CR_RUMBLE_FLAG_CHECK_ADDR 0x00574DB7 // mov eax, [rumble enabled] in PlayRumble
#define CR_RUMBLE_ENABLED_ADDR 0x006F1D44
// modern rumble: the player's drivetrain (car + 0x34): engine at +0x48 (rpm in rad/s at +0x14, spec
// {idle, redline, max rpm} at +0x18, nitrous stage at +0x84), gearbox at +0x4c (shift timer at
// +0x5c, the PS2 shift rumble event); per tire surface id (25 = rumble strip) and the tire slip
// vectors (valid while the flag is set)
#define CR_CAR_DRIVE_OFS 0x34
#define CR_CAR_TIRE_SURFACE_OFS 0x364
#define CR_CAR_TIRE_SLIP_OFS 0x374
#define CR_CAR_TIRE_SLIP_FLAG_OFS 0x408
// the car's heading (16 bit angle, car + 0x40 body + 0x374) and the game's angle of a 2D vector
// (cdecl, x, y -> 16 bit angle): the signed slip angle of the PS2 slide rumble event
#define CR_CAR_HEADING_OFS 0x3B4
#define CR_ANGLE_FUNC_ADDR 0x00564DB0
