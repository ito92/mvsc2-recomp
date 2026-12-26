/*
 * mugen_common.c -- the states every MUGEN character relies on and few define themselves: standing, crouching,
 * walking, jumping, landing, running, guarding, being hit, falling, lying down and getting up, losing.
 *
 * MUGEN itself ships these as common1.cns; this is a version of our own, written for this runtime from what the
 * states are documented to do (the same numbers, animations and GetHitVar values), not a copy of that file. A
 * character's own state of the same number wins (mugen_load.c reads these last). Walking, crouching, jumping, turning
 * and guarding start from the engine (mugen_run.c, as MUGEN does); these states carry them on.
 */
#include "mugen_int.h"

const char mugen_common_cns[] =
/* ---- standing, crouching, walking ---- */
"[Statedef 0]\n type = S\n physics = S\n sprpriority = 0\n"
"[State 0, a]\n type = ChangeAnim\n trigger1 = Anim != 0 && Anim != 5\n trigger2 = Anim = 5 && AnimTime = 0\n value = 0\n"
"[State 0, v]\n type = VelSet\n trigger1 = Time = 0\n y = 0\n"
"[State 0, s]\n type = VelSet\n trigger1 = abs(Vel X) < 2\n trigger2 = Time = 4\n x = 0\n"

"[Statedef 10]\n type = C\n physics = C\n anim = 10\n"
"[State 10, v]\n type = VelMul\n trigger1 = Time = 0\n x = .75\n"
"[State 10, e]\n type = ChangeState\n trigger1 = AnimTime = 0\n value = 11\n"

"[Statedef 11]\n type = C\n physics = C\n anim = 11\n sprpriority = 0\n"
"[State 11, a]\n type = ChangeAnim\n trigger1 = Anim = 6 && AnimTime = 0\n value = 11\n"
"[State 11, s]\n type = VelSet\n trigger1 = abs(Vel X) < 1\n x = 0\n"

"[Statedef 12]\n type = S\n physics = S\n anim = 12\n"
"[State 12, e]\n type = ChangeState\n trigger1 = AnimTime = 0\n value = 0\n"

"[Statedef 20]\n type = S\n physics = S\n sprpriority = 0\n"
"[State 20, f]\n type = VelSet\n trigger1 = command = \"holdfwd\"\n x = const(velocity.walk.fwd.x)\n"
"[State 20, b]\n type = VelSet\n trigger1 = command = \"holdback\"\n x = const(velocity.walk.back.x)\n"
"[State 20, af]\n type = ChangeAnim\n triggerall = Vel X > 0\n trigger1 = Anim != 20 && (Anim != 5 || AnimTime = 0)\n value = 20\n"
"[State 20, ab]\n type = ChangeAnim\n triggerall = Vel X < 0\n trigger1 = Anim != 21 && (Anim != 5 || AnimTime = 0)\n value = 21\n"

/* ---- jumping ---- */
"[Statedef 40]\n type = S\n physics = S\n anim = 40\n ctrl = 0\n sprpriority = 1\n"
"[State 40, x]\n type = VarSet\n trigger1 = Time = 0\n sysvar(1) = 0\n"
"[State 40, f]\n type = VarSet\n trigger1 = command = \"holdfwd\"\n sysvar(1) = 1\n"
"[State 40, b]\n type = VarSet\n trigger1 = command = \"holdback\"\n sysvar(1) = -1\n"
"[State 40, n]\n type = VelSet\n trigger1 = AnimTime = 0\n x = ifelse(sysvar(1)=0, const(velocity.jump.neu.x), ifelse(sysvar(1)=1, ifelse(prevstateno=100, const(velocity.runjump.fwd.x), const(velocity.jump.fwd.x)), const(velocity.jump.back.x)))\n y = const(velocity.jump.y)\n"
"[State 40, e]\n type = ChangeState\n trigger1 = AnimTime = 0\n value = 50\n ctrl = 1\n"

"[Statedef 45]\n type = A\n physics = N\n ctrl = 0\n velset = 0, 0\n"
"[State 45, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(45), 45, 41)\n"
"[State 45, x]\n type = VarSet\n trigger1 = Time = 0\n sysvar(1) = 0\n"
"[State 45, f]\n type = VarSet\n trigger1 = command = \"holdfwd\"\n sysvar(1) = 1\n"
"[State 45, b]\n type = VarSet\n trigger1 = command = \"holdback\"\n sysvar(1) = -1\n"
"[State 45, n]\n type = VelSet\n trigger1 = Time = 2\n x = ifelse(sysvar(1)=0, const(velocity.airjump.neu.x), ifelse(sysvar(1)=1, const(velocity.airjump.fwd.x), const(velocity.airjump.back.x)))\n y = const(velocity.airjump.y)\n"
"[State 45, e]\n type = ChangeState\n trigger1 = Time = 2\n value = 50\n ctrl = 1\n"

"[Statedef 50]\n type = A\n physics = A\n"
"[State 50, u]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(Vel X = 0, 41, ifelse(Vel X > 0, 42, 43))\n"
"[State 50, d]\n type = ChangeAnim\n trigger1 = Vel Y > -2 && Anim = [41, 43] && SelfAnimExist(Anim + 3)\n value = Anim + 3\n"

"[Statedef 52]\n type = S\n physics = S\n ctrl = 0\n anim = 47\n"
"[State 52, v]\n type = VelSet\n trigger1 = Time = 0\n y = 0\n"
"[State 52, p]\n type = PosSet\n trigger1 = Time = 0\n y = 0\n"
"[State 52, c]\n type = CtrlSet\n trigger1 = Time = 3\n value = 1\n"
"[State 52, e]\n type = ChangeState\n trigger1 = AnimTime = 0\n value = 0\n ctrl = 1\n"

/* ---- running ---- */
"[Statedef 100]\n type = S\n physics = S\n anim = 100\n sprpriority = 1\n"
"[State 100, v]\n type = VelSet\n trigger1 = 1\n x = const(velocity.run.fwd.x)\n"
"[State 100, j]\n type = ChangeState\n trigger1 = command = \"holdup\"\n value = 40\n"
"[State 100, e]\n type = ChangeState\n trigger1 = command != \"holdfwd\"\n value = 0\n ctrl = 1\n"

"[Statedef 105]\n type = A\n physics = A\n ctrl = 0\n anim = 105\n sprpriority = 1\n"
"[State 105, v]\n type = VelSet\n trigger1 = Time = 0\n x = const(velocity.run.back.x)\n y = const(velocity.run.back.y)\n"
"[Statedef 106]\n type = S\n physics = S\n ctrl = 0\n anim = 47\n"
"[State 106, v]\n type = VelSet\n trigger1 = Time = 0\n y = 0\n"
"[State 106, p]\n type = PosSet\n trigger1 = Time = 0\n y = 0\n"
"[State 106, e]\n type = ChangeState\n trigger1 = AnimTime = 0\n value = 0\n ctrl = 1\n"

/* ---- guarding ---- */
"[Statedef 120]\n type = U\n physics = U\n ctrl = 0\n"
"[State 120, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = 120 + (StateType = C) + 2 * (StateType = A)\n"
"[State 120, s]\n type = StateTypeSet\n trigger1 = StateType = S && command = \"holddown\"\n statetype = C\n physics = C\n"
"[State 120, e]\n type = ChangeState\n trigger1 = AnimTime = 0\n value = 130 + (StateType = C) + 2 * (StateType = A)\n"
"[State 120, x]\n type = ChangeState\n trigger1 = command != \"holdback\" || !InGuardDist\n value = 140\n"

"[Statedef 130]\n type = S\n physics = S\n anim = 130\n"
"[State 130, c]\n type = ChangeState\n trigger1 = command = \"holddown\"\n value = 131\n"
"[State 130, x]\n type = ChangeState\n trigger1 = command != \"holdback\" || !InGuardDist\n value = 140\n"
"[Statedef 131]\n type = C\n physics = C\n anim = 131\n"
"[State 131, s]\n type = ChangeState\n trigger1 = command != \"holddown\"\n value = 130\n"
"[State 131, x]\n type = ChangeState\n trigger1 = command != \"holdback\" || !InGuardDist\n value = 140\n"
"[Statedef 132]\n type = A\n physics = N\n anim = 132\n"
"[State 132, g]\n type = VelAdd\n trigger1 = 1\n y = const(movement.yaccel)\n"
"[State 132, l]\n type = ChangeState\n trigger1 = Vel Y > 0 && Pos Y >= 0\n value = 52\n"
"[State 132, x]\n type = ChangeState\n trigger1 = command != \"holdback\" || !InGuardDist\n value = 140\n"

"[Statedef 140]\n type = U\n physics = U\n"
"[State 140, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(140 + (StateType = C) + 2 * (StateType = A)), 140 + (StateType = C) + 2 * (StateType = A), 0)\n"
"[State 140, c]\n type = CtrlSet\n trigger1 = Time = 0\n value = 1\n"
"[State 140, e]\n type = ChangeState\n trigger1 = AnimTime = 0 || Anim = 0\n value = ifelse(StateType = C, 11, ifelse(StateType = A, 50, 0))\n"

"[Statedef 150]\n type = S\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 150, a]\n type = ChangeAnim\n trigger1 = 1\n value = 150\n"
"[State 150, e]\n type = ChangeState\n trigger1 = HitShakeOver\n value = 151 + 2 * (command = \"holddown\")\n"
"[Statedef 151]\n type = S\n movetype = H\n physics = S\n anim = 150\n"
"[State 151, v]\n type = VelSet\n trigger1 = Time = 0\n x = GetHitVar(xvel)\n"
"[State 151, e]\n type = ChangeState\n trigger1 = HitOver\n value = 130\n ctrl = 1\n"
"[Statedef 152]\n type = C\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 152, a]\n type = ChangeAnim\n trigger1 = 1\n value = 151\n"
"[State 152, e]\n type = ChangeState\n trigger1 = HitShakeOver\n value = 153\n"
"[Statedef 153]\n type = C\n movetype = H\n physics = C\n anim = 151\n"
"[State 153, v]\n type = VelSet\n trigger1 = Time = 0\n x = GetHitVar(xvel)\n"
"[State 153, e]\n type = ChangeState\n trigger1 = HitOver\n value = 131\n ctrl = 1\n"
"[Statedef 154]\n type = A\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 154, a]\n type = ChangeAnim\n trigger1 = 1\n value = 152\n"
"[State 154, e]\n type = ChangeState\n trigger1 = HitShakeOver\n value = 155\n"
"[Statedef 155]\n type = A\n movetype = H\n physics = N\n anim = 152\n"
"[State 155, v]\n type = VelSet\n trigger1 = Time = 0\n x = GetHitVar(xvel)\n y = GetHitVar(yvel)\n"
"[State 155, g]\n type = VelAdd\n trigger1 = 1\n y = const(movement.yaccel)\n"
"[State 155, l]\n type = ChangeState\n trigger1 = Vel Y > 0 && Pos Y >= 0\n value = 52\n"
"[State 155, e]\n type = ChangeState\n trigger1 = HitOver\n value = 132\n ctrl = 1\n"

/* ---- losing, drawing ---- */
"[Statedef 170]\n type = S\n ctrl = 0\n anim = 170\n velset = 0, 0\n"
"[Statedef 175]\n type = S\n ctrl = 0\n anim = 175\n velset = 0, 0\n"
"[Statedef 190]\n type = S\n ctrl = 0\n velset = 0, 0\n"
"[State 190, e]\n type = ChangeState\n trigger1 = Time > 60 || !SelfAnimExist(190)\n value = 0\n ctrl = 1\n"
"[Statedef 191]\n type = S\n ctrl = 0\n velset = 0, 0\n"
"[State 191, e]\n type = ChangeState\n trigger1 = Time > 60\n value = 0\n ctrl = 1\n"

/* ---- being hit: standing and crouching ---- */
"[Statedef 5000]\n type = S\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 5000, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(GetHitVar(animtype) >= 3, 5030, ifelse(GetHitVar(groundtype) = 2, 5010, 5000) + GetHitVar(animtype))\n"
"[State 5000, f]\n type = ChangeState\n trigger1 = HitShakeOver && HitFall\n value = 5030\n"
"[State 5000, e]\n type = ChangeState\n trigger1 = HitShakeOver\n value = 5001\n"
"[Statedef 5001]\n type = S\n movetype = H\n physics = S\n"
"[State 5001, a]\n type = ChangeAnim\n trigger1 = Time = 0 && SelfAnimExist(Anim + 5) && Anim < 5030\n value = Anim + 5\n"
"[State 5001, v]\n type = VelSet\n trigger1 = Time = 0\n x = GetHitVar(xvel)\n y = 0\n"
"[State 5001, s]\n type = VelSet\n trigger1 = Time >= GetHitVar(slidetime)\n x = 0\n"
"[State 5001, e]\n type = ChangeState\n trigger1 = HitOver\n value = 0\n ctrl = 1\n"

"[Statedef 5010]\n type = C\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 5010, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(GetHitVar(animtype) >= 3, 5030, 5020 + GetHitVar(animtype))\n"
"[State 5010, f]\n type = ChangeState\n trigger1 = HitShakeOver && HitFall\n value = 5030\n"
"[State 5010, e]\n type = ChangeState\n trigger1 = HitShakeOver\n value = 5011\n"
"[Statedef 5011]\n type = C\n movetype = H\n physics = C\n"
"[State 5011, a]\n type = ChangeAnim\n trigger1 = Time = 0 && SelfAnimExist(Anim + 5) && Anim < 5030\n value = Anim + 5\n"
"[State 5011, v]\n type = VelSet\n trigger1 = Time = 0\n x = GetHitVar(xvel)\n y = 0\n"
"[State 5011, s]\n type = VelSet\n trigger1 = Time >= GetHitVar(slidetime)\n x = 0\n"
"[State 5011, e]\n type = ChangeState\n trigger1 = HitOver\n value = 11\n ctrl = 1\n"

/* ---- in the air ---- */
"[Statedef 5020]\n type = A\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 5020, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5030), 5030, 5000)\n"
"[State 5020, e]\n type = ChangeState\n trigger1 = HitShakeOver\n value = 5030\n"
"[Statedef 5030]\n type = A\n movetype = H\n physics = N\n"
"[State 5030, a]\n type = ChangeAnim\n trigger1 = Time = 0 && Anim < 5030 && SelfAnimExist(5030)\n value = 5030\n"
"[State 5030, v]\n type = VelSet\n trigger1 = Time = 0\n x = GetHitVar(xvel)\n y = GetHitVar(yvel)\n"
"[State 5030, g]\n type = VelAdd\n trigger1 = Time > 0\n y = GetHitVar(yaccel)\n"
"[State 5030, f]\n type = ChangeState\n trigger1 = HitFall && (Vel Y > -4 || AnimTime = 0) && Time > 0\n value = 5050\n"
"[State 5030, r]\n type = ChangeState\n trigger1 = !HitFall && HitOver\n value = 5040\n"
"[State 5030, l]\n type = ChangeState\n trigger1 = !HitFall && Vel Y > 0 && Pos Y >= 0\n value = 52\n"
"[Statedef 5040]\n type = A\n movetype = H\n physics = A\n"
"[State 5040, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5040), 5040, 41)\n"
"[State 5040, e]\n type = ChangeState\n trigger1 = Time > 4\n value = 50\n ctrl = 1\n"

"[Statedef 5050]\n type = A\n movetype = H\n physics = N\n"
"[State 5050, a]\n type = ChangeAnim\n trigger1 = Time = 0 && SelfAnimExist(5050)\n value = 5050\n"
"[State 5050, d]\n type = ChangeAnim\n trigger1 = Vel Y > 0 && Anim = 5050 && SelfAnimExist(5060)\n value = 5060\n"
"[State 5050, g]\n type = VelAdd\n trigger1 = 1\n y = GetHitVar(yaccel)\n"
"[State 5050, r]\n type = ChangeState\n trigger1 = CanRecover && command = \"recovery\" && Vel Y > -1 && Alive\n value = 5210\n"
"[State 5050, l]\n type = ChangeState\n trigger1 = Vel Y > 0 && Pos Y >= 0\n value = 5100\n"

/* ---- down ---- */
"[Statedef 5100]\n type = L\n movetype = H\n physics = N\n"
"[State 5100, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5100), 5100, ifelse(SelfAnimExist(5110), 5110, 0))\n"
"[State 5100, p]\n type = PosSet\n trigger1 = Time = 0\n y = 0\n"
"[State 5100, v]\n type = VelSet\n trigger1 = Time = 0\n x = Vel X * .5\n y = 0\n"
"[State 5100, s]\n type = EnvShake\n trigger1 = Time = 0 && GetHitVar(fall.envshake.time) > 0\n time = GetHitVar(fall.envshake.time)\n ampl = 4\n"
"[State 5100, d]\n type = LifeAdd\n trigger1 = Time = 0\n value = -GetHitVar(fall.damage)\n kill = GetHitVar(fall.kill)\n"
"[State 5100, f]\n type = VelMul\n trigger1 = 1\n x = .85\n"
"[State 5100, b]\n type = ChangeState\n trigger1 = Time >= 3\n value = 5101\n"
"[Statedef 5101]\n type = L\n movetype = H\n physics = N\n"
"[State 5101, v]\n type = VelSet\n trigger1 = Time = 0\n y = -3\n"
"[State 5101, a]\n type = ChangeAnim\n trigger1 = Time = 0 && SelfAnimExist(5101)\n value = 5101\n"
"[State 5101, g]\n type = VelAdd\n trigger1 = Time > 0\n y = .4\n"
"[State 5101, f]\n type = VelMul\n trigger1 = 1\n x = .9\n"
"[State 5101, l]\n type = ChangeState\n trigger1 = Vel Y > 0 && Pos Y >= 0\n value = 5110\n"
"[Statedef 5110]\n type = L\n movetype = H\n physics = N\n"
"[State 5110, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5110), 5110, 0)\n"
"[State 5110, p]\n type = PosSet\n trigger1 = Time = 0\n y = 0\n"
"[State 5110, v]\n type = VelSet\n trigger1 = Time = 0\n x = 0\n y = 0\n"
"[State 5110, k]\n type = ChangeState\n trigger1 = !Alive\n value = 5150\n"
"[State 5110, e]\n type = ChangeState\n trigger1 = Time >= const(data.liedown.time)\n value = 5120\n"
"[Statedef 5120]\n type = L\n movetype = H\n physics = S\n"
"[State 5120, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5120), 5120, 0)\n"
"[State 5120, b]\n type = NotHitBy\n trigger1 = 1\n value = SCA\n time = 1\n"
"[State 5120, e]\n type = ChangeState\n trigger1 = AnimTime = 0 || Anim = 0\n value = 0\n ctrl = 1\n"
"[Statedef 5150]\n type = L\n movetype = H\n physics = N\n velset = 0, 0\n"
"[State 5150, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5150), 5150, ifelse(SelfAnimExist(5110), 5110, 0))\n"
"[State 5150, p]\n type = PosSet\n trigger1 = Time = 0\n y = 0\n"

/* ---- recovering ---- */
"[Statedef 5200]\n type = S\n movetype = H\n physics = S\n"
"[State 5200, e]\n type = ChangeState\n trigger1 = Time > 4\n value = 0\n ctrl = 1\n"
"[Statedef 5210]\n type = A\n movetype = I\n physics = N\n"
"[State 5210, a]\n type = ChangeAnim\n trigger1 = Time = 0\n value = ifelse(SelfAnimExist(5210), 5210, 41)\n"
"[State 5210, v]\n type = VelSet\n trigger1 = Time = 0\n x = Vel X * .5\n y = -4.5\n"
"[State 5210, b]\n type = NotHitBy\n trigger1 = Time < 10\n value = SCA\n time = 1\n"
"[State 5210, g]\n type = VelAdd\n trigger1 = 1\n y = .35\n"
"[State 5210, e]\n type = ChangeState\n trigger1 = Time > 10\n value = 50\n ctrl = 1\n"

/* ---- the game sets these up: a character's start of a round ---- */
"[Statedef 5900]\n type = S\n"
"[State 5900, e]\n type = ChangeState\n trigger1 = 1\n value = 0\n ctrl = 1\n"
;
