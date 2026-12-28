# Post-regen patches to the generated code (src/recomp/gen is gitignored, so they are re-applied here).
# Idempotent; P0 always, P1 only with -DpcGuard. Run after scripts\regen.ps1 (regen.ps1 calls it).
param([switch]$DpcGuard, [switch]$Hoplat)
$ErrorActionPreference = 'Stop'
$enc = New-Object System.Text.UTF8Encoding($false)
function Edit-Sub($name, $marker, [scriptblock]$edit) {
  $f = Get-ChildItem (Join-Path $PSScriptRoot '..\src\recomp\gen\recomp_*.c') | Where-Object { Select-String -Path $_.FullName -Pattern "void $name\(void\)" -Quiet }
  if (-not $f) { throw "$name not found in generated code" }
  $c = [IO.File]::ReadAllText($f.FullName)
  if ($c.Contains($marker)) { "$name : already patched ($marker)"; return }
  $c = & $edit $c
  [IO.File]::WriteAllText($f.FullName, $c, $enc)
  "$name : patched in $($f.Name)"
}
function Sub1($c, $re, $rep, $what) {
  $m = [regex]::Matches($c, $re)
  if ($m.Count -ne 1) { throw "anchor '$what' matched $($m.Count) times, expected 1" }
  return [regex]::Replace($c, $re, $rep)
}
# KickOff hook (src/recomp_manual.c, recomp_kick_fast): direct calls bypass recomp_lookup_manual, so sub_002893C0 asks the override itself.
# Was a silent regex in regen.ps1 with {4} header lines; the generator emits 3, so the hook was NOT applied after a regen.
Edit-Sub 'sub_002893C0' 'recomp_kick_fast' {
  param($c)
  return (Sub1 $c '(void sub_002893C0\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3}    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern int recomp_kick_fast(void); if (recomp_kick_fast()) return; }' + "`n") 'kick_fast')
}
# Flip drain (src/recomp_manual.c, mvc2_kick_put): right after KickOff writes DMA_PUT, a segment ending a frame waits until the
# executor has drawn it, so the title cannot rewrite sprite tile pages that are still queued (Ryu's Shinku Hadoken tiling).
Edit-Sub 'sub_002893C0' 'mvc2_kick_put' {
  param($c)
  return (Sub1 $c '(loc_0028940C: ;\r?\n(?:[^\r\n]*\r?\n){4}    MEM32\(eax \+ 0x40\) = edx;\r?\n)' ('$1    { extern void mvc2_kick_put(uint32_t, uint32_t); mvc2_kick_put(eax, edx); }' + "`n") 'kick_put')
}
# KickOff flush wait (src/recomp_manual.c, mvc2_kick_flush_wait): yields while the flush bit is set, instead of the bare loop.
Edit-Sub 'sub_002893C0' 'mvc2_kick_flush_wait' {
  param($c)
  return (Sub1 $c '(loc_00289400: ;(\r?\n))' ('$1    { extern void mvc2_kick_flush_wait(uint32_t); mvc2_kick_flush_wait(eax); }$2') 'flush_wait')
}
# CRI lock (src/mvc2_cri_lock.c): the middleware's lock and unlock (sub_00208140/sub_00208160) only count, and nothing
# reads the count: on the console's one CPU its stream ring buffers are safe because its threads never run at once.
# With the guest threads on several cores (macOS, Android) a ring could be read and written at the same time, and the
# game halted in sub_00200F20 when its check found the ring inconsistent. A real lock around each ring operation there.
Edit-Sub 'sub_00208140' 'mvc2_cri_lock' {
  param($c)
  return (Sub1 $c '(loc_00208140: ;(\r?\n))' ('$1    { extern void mvc2_cri_lock(void); mvc2_cri_lock(); }$2') 'cri lock')
}
Edit-Sub 'sub_00208160' 'mvc2_cri_unlock' {
  param($c)
  return (Sub1 $c '(loc_00208160: ;(\r?\n))' ('$1    { extern void mvc2_cri_unlock(void); mvc2_cri_unlock(); }$2') 'cri unlock')
}
# A ring operation locked on its own was not enough: the game's loader runs the middleware's file server on the main
# thread (sub_001FF8C0 -> sub_002029B0 -> sub_002023C0, a read: take a chunk, use it, give it back) while the server
# thread runs the same servers (sub_00205200), and between taking a chunk and giving it back the other thread had moved
# the ring. On the console the two never overlap. So the same lock is held across each of them: the server dispatch,
# the file server, and its step. They never wait for another thread, so holding it there cannot deadlock.
Edit-Sub 'sub_00205200' 'sub_00205200_cri' {
  param($c)
  return (Sub1 $c '(void sub_00205200\(void\)\r?\n\{)' ('static void sub_00205200_cri(void);' + "`n" + 'void sub_00205200(void) { extern void mvc2_cri_lock(void), mvc2_cri_unlock(void); mvc2_cri_lock(); sub_00205200_cri(); mvc2_cri_unlock(); }' + "`n" + 'static void sub_00205200_cri(void)' + "`n" + '{') 'svm exec')
}
Edit-Sub 'sub_001FF8C0' 'sub_001FF8C0_cri' {
  param($c)
  return (Sub1 $c '(void sub_001FF8C0\(void\)\r?\n\{)' ('static void sub_001FF8C0_cri(void);' + "`n" + 'void sub_001FF8C0(void) { extern void mvc2_cri_lock(void), mvc2_cri_unlock(void); mvc2_cri_lock(); sub_001FF8C0_cri(); mvc2_cri_unlock(); }' + "`n" + 'static void sub_001FF8C0_cri(void)' + "`n" + '{') 'file server')
}
Edit-Sub 'sub_002023C0' 'sub_002023C0_cri' {
  param($c)
  return (Sub1 $c '(void sub_002023C0\(void\)\r?\n\{)' ('static void sub_002023C0_cri(void);' + "`n" + 'void sub_002023C0(void) { extern void mvc2_cri_lock(void), mvc2_cri_unlock(void); mvc2_cri_lock(); sub_002023C0_cri(); mvc2_cri_unlock(); }' + "`n" + 'static void sub_002023C0_cri(void)' + "`n" + '{') 'file read step')
}
# The playback side of the same rings: the main thread runs the middleware's stream servers itself (sub_001FF500 ->
# sub_00204080 -> sub_002038E0, which takes data from a ring, decodes it and gives the space back), as the server
# and vblank threads do through sub_00205200. Locked for the same reason.
Edit-Sub 'sub_001FF500' 'sub_001FF500_cri' {
  param($c)
  return (Sub1 $c '(void sub_001FF500\(void\)\r?\n\{)' ('static void sub_001FF500_cri(void);' + "`n" + 'void sub_001FF500(void) { extern void mvc2_cri_lock(void), mvc2_cri_unlock(void); mvc2_cri_lock(); sub_001FF500_cri(); mvc2_cri_unlock(); }' + "`n" + 'static void sub_001FF500_cri(void)' + "`n" + '{') 'main stream servers')
}
Edit-Sub 'sub_00204080' 'sub_00204080_cri' {
  param($c)
  return (Sub1 $c '(void sub_00204080\(void\)\r?\n\{)' ('static void sub_00204080_cri(void);' + "`n" + 'void sub_00204080(void) { extern void mvc2_cri_lock(void), mvc2_cri_unlock(void); mvc2_cri_lock(); sub_00204080_cri(); mvc2_cri_unlock(); }' + "`n" + 'static void sub_00204080_cri(void)' + "`n" + '{') 'stream server')
}
Edit-Sub 'sub_002038E0' 'sub_002038E0_cri' {
  param($c)
  return (Sub1 $c '(void sub_002038E0\(void\)\r?\n\{)' ('static void sub_002038E0_cri(void);' + "`n" + 'void sub_002038E0(void) { extern void mvc2_cri_lock(void), mvc2_cri_unlock(void); mvc2_cri_lock(); sub_002038E0_cri(); mvc2_cri_unlock(); }' + "`n" + 'static void sub_002038E0_cri(void)' + "`n" + '{') 'stream server step')
}
# DrawVerticesUP probe (src/recomp_manual.c, mvc2_dvup_probe): logs who draws what while the frame-trace flag exists.
Edit-Sub 'sub_002870F0' 'mvc2_dvup_probe' {
  param($c)
  return (Sub1 $c '(void sub_002870F0\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_dvup_probe(void); mvc2_dvup_probe(); }' + "`n") 'dvup')
}
# Sprite renderer probe (src/recomp_manual.c, mvc2_spr_probe): arguments of the cell layout for each sprite, while the flag exists.
Edit-Sub 'sub_001F6FD0' 'mvc2_spr_probe' {
  param($c)
  return (Sub1 $c '(void sub_001F6FD0\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_spr_probe(void); mvc2_spr_probe(); }' + "`n") 'spr')
}
# Sprite object probe (src/recomp_manual.c, mvc2_obj_probe): each drawn sprite object's position/scale/frame in draw order.
Edit-Sub 'sub_0004EDE0' 'mvc2_obj_probe' {
  param($c)
  return (Sub1 $c '(void sub_0004EDE0\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_obj_probe(void); mvc2_obj_probe(); }' + "`n") 'obj')
}
# Object-list insert probe (src/recomp_manual.c, mvc2_list_probe): head/tail inserts, RECOMP_OBJ_SPAWNLOG=1.
Edit-Sub 'sub_001E2830' 'mvc2_list_probe(0)' {
  param($c)
  return (Sub1 $c '(void sub_001E2830\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_list_probe(int); mvc2_list_probe(0); }' + "`n") 'list head')
}
Edit-Sub 'sub_001E2890' 'mvc2_list_probe(1)' {
  param($c)
  return (Sub1 $c '(void sub_001E2890\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_list_probe(int); mvc2_list_probe(1); }' + "`n") 'list tail')
}
# Tile-cache probe (src/recomp_manual.c, mvc2_tile_probe): cell key / slot / hit after the lookup in the sprite renderer.
Edit-Sub 'sub_001F6FD0' 'mvc2_tile_probe' {
  param($c)
  return (Sub1 $c '(loc_001F7242: ;\r?\n)' ('$1    { extern void mvc2_tile_probe(uint32_t); mvc2_tile_probe(eax); }' + "`n") 'tile')
}
# Animation-setter probe (src/recomp_manual.c, mvc2_anim_probe), RECOMP_OBJ_SPAWNLOG=1.
Edit-Sub 'sub_0004F1A0' 'mvc2_anim_probe(0)' {
  param($c)
  return (Sub1 $c '(void sub_0004F1A0\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_anim_probe(int); mvc2_anim_probe(0); }' + "`n") 'anim3')
}
Edit-Sub 'sub_0004F280' 'mvc2_anim_probe(1)' {
  param($c)
  return (Sub1 $c '(void sub_0004F280\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_anim_probe(int); mvc2_anim_probe(1); }' + "`n") 'anim4')
}

# "Unlock everything" (src/mvc2_unlocks.c, settings.ini [game] unlock_all). The player's own unlocks are kept: they are
# read after the game sets its defaults (sub_001DEBA0, no save yet) and after it loads the save (sub_001E04D0 calls the
# loader sub_001DFB40), everything is then switched on in memory, and the save writer (sub_001E06B0) gets the player's
# own values back just before it computes the save's checksums.
Edit-Sub 'sub_001DEBA0' 'mvc2_unlocks_after_load' {
  param($c)
  return (Sub1 $c '(    MEM8\(0x5FA260\) = LO8\(ebx\);\r?\n)(    POP32\(esp, ebx\);\r?\n    esp \+= 4; return;)' ('$1    { extern void mvc2_unlocks_after_load(void); mvc2_unlocks_after_load(); }' + "`n" + '$2') 'unlocks defaults')
}
Edit-Sub 'sub_001E04D0' 'mvc2_unlocks_after_load' {
  param($c)
  return (Sub1 $c '(    PUSH32\(esp, 0x001E0695u\); RECOMP_ABI_CALL\(0x001DFB40u, sub_001DFB40\); /\* call 0x001DFB40 \*/\r?\n)' ('$1    { extern void mvc2_unlocks_after_load(void); mvc2_unlocks_after_load(); }' + "`n") 'unlocks load')
}
# VIBRATE kept between runs (src/mvc2_vibrate.c, settings.ini [input] vibrate): put back right after the Unlock
# everything hooks above, and remembered whenever the game packs its Button Config flags (sub_001DC3D0).
Edit-Sub 'sub_001DEBA0' 'mvc2_vibrate_after_load' {
  param($c)
  return (Sub1 $c '(    \{ extern void mvc2_unlocks_after_load\(void\); mvc2_unlocks_after_load\(\); \}\r?\n)' ('$1    { extern void mvc2_vibrate_after_load(void); mvc2_vibrate_after_load(); }' + "`n") 'vibrate defaults')
}
Edit-Sub 'sub_001E04D0' 'mvc2_vibrate_after_load' {
  param($c)
  return (Sub1 $c '(    \{ extern void mvc2_unlocks_after_load\(void\); mvc2_unlocks_after_load\(\); \}\r?\n)' ('$1    { extern void mvc2_vibrate_after_load(void); mvc2_vibrate_after_load(); }' + "`n") 'vibrate load')
}
Edit-Sub 'sub_001DC3D0' 'mvc2_vibrate_packed' {
  param($c)
  return (Sub1 $c '(loc_001DC489: ;\r?\n)' ('$1    { extern void mvc2_vibrate_packed(void); mvc2_vibrate_packed(); }' + "`n") 'vibrate pack')
}
Edit-Sub 'sub_001E06B0' 'mvc2_unlocks_before_save' {
  param($c)
  return (Sub1 $c '(loc_001E0CA2: ;\r?\n)' ('$1    { extern void mvc2_unlocks_before_save(void); mvc2_unlocks_before_save(); }' + "`n") 'unlocks save')
}

# Simultaneous fighters (src/mvc2_sim.c): the set-state call sub_0005A4A0(fighter, state) asks mvc2_sim_state first,
# which may change the state (its argument slot) or drop the request.
Edit-Sub 'sub_0005A4A0' 'mvc2_sim_state' {
  param($c)
  return (Sub1 $c '(loc_0005A4A0: ;\r?\n)' ('$1    { extern int mvc2_sim_state(uint32_t, uint32_t, uint32_t); int _s = mvc2_sim_state(MEM32(esp), MEM32(esp + 4), MEM8(esp + 8)); if (_s < 0) { esp += 4; return; } MEM8(esp + 8) = (uint8_t)_s; } /* mvc2: simultaneous fighters */' + "`n") 'sim state')
}

# The team manager sub_0016CA20 sends a partner that is on screen and idle (not hit, not entering, leaving or doing its
# assist) out with state 28; in simultaneous mode mvc2_sim_keep says to leave it where it is.
Edit-Sub 'sub_0016CA20' 'mvc2_sim_keep' {
  param($c)
  $c = Sub1 $c '(loc_0016CADB: ;\r?\n)' ('$1    { extern int mvc2_sim_keep(uint32_t); if (mvc2_sim_keep(esi)) goto loc_0016CB44; } /* mvc2: simultaneous fighters stay */' + "`n") 'sim keep 1'
  return (Sub1 $c '(loc_0016CB4E: ;\r?\n)' ('$1    { extern int mvc2_sim_keep(uint32_t); if (mvc2_sim_keep(ebp)) goto loc_0016CBB3; } /* mvc2: simultaneous fighters stay */' + "`n") 'sim keep 2')
}

# sub_0009E530 runs the super-flash freeze timer of the two points only; in simultaneous mode mvc2_sim_superfreeze
# (src/recomp_manual.c) runs it for the partners too, or a partner's super would freeze its opponents for good.
Edit-Sub 'sub_0009E530' 'mvc2_sim_superfreeze' {
  param($c)
  return (Sub1 $c '(loc_0009E5BB: ;\r?\n)' ('$1    { extern void mvc2_sim_superfreeze(void); mvc2_sim_superfreeze(); } /* mvc2: simultaneous fighters */' + "`n") 'sim superfreeze')
}

# Desperation mode (src/mvc2_desperation.c): sub_0005FB50 takes a hit's damage (ebx) from the victim's (edi) health at
# loc_0005FBFC; the attacking side's multiplier is applied to it there.
# Guarding: sub_0005B0F0 (may this fighter guard, at a hit and on entering guard), sub_0005BCF0 / sub_0005BD90 /
# sub_0005C080 (back held, away from +0x220: guard) go on only for the point (+0x425 0). In simultaneous mode every
# fighter on screen guards (mvc2_sim_place: 0 for them).
Edit-Sub 'sub_0005B0F0' 'sim guard sub_0005B0F0' {
  param($c)
  return (Sub1 $c '(loc_0005B108: ;\r?\n)    SET_LO8\(ecx, MEM8\(eax \+ 0x425\)\);' '$1    { extern int mvc2_sim_place(uint32_t); SET_LO8(ecx, mvc2_sim_place(eax)); } /* mvc2: simultaneous fighters, sim guard sub_0005B0F0 */' 'sim guard sub_0005B0F0')
}
Edit-Sub 'sub_0005BCF0' 'sim guard sub_0005BCF0' {
  param($c)
  return (Sub1 $c '(loc_0005BD1C: ;\r?\n)    SET_LO8\(eax, MEM8\(esi \+ 0x425\)\);' '$1    { extern int mvc2_sim_place(uint32_t); SET_LO8(eax, mvc2_sim_place(esi)); } /* mvc2: simultaneous fighters, sim guard sub_0005BCF0 */' 'sim guard sub_0005BCF0')
}
Edit-Sub 'sub_0005BD90' 'sim guard sub_0005BD90' {
  param($c)
  return (Sub1 $c '(loc_0005BDBA: ;\r?\n)    SET_LO8\(eax, MEM8\(esi \+ 0x425\)\);' '$1    { extern int mvc2_sim_place(uint32_t); SET_LO8(eax, mvc2_sim_place(esi)); } /* mvc2: simultaneous fighters, sim guard sub_0005BD90 */' 'sim guard sub_0005BD90')
}
Edit-Sub 'sub_0005C080' 'sim guard sub_0005C080' {
  param($c)
  return (Sub1 $c '(loc_0005C0BD: ;\r?\n)    SET_LO8\(eax, MEM8\(esi \+ 0x425\)\);' '$1    { extern int mvc2_sim_place(uint32_t); SET_LO8(eax, mvc2_sim_place(esi)); } /* mvc2: simultaneous fighters, sim guard sub_0005C080 */' 'sim guard sub_0005C080')
}

Edit-Sub 'sub_0005FB50' 'mvc2_desperation_damage' {
  param($c)
  return (Sub1 $c '(loc_0005FBFC: ;\r?\n)' ('$1    { extern uint32_t mvc2_desperation_damage(uint32_t, uint32_t); ebx = mvc2_desperation_damage(edi, ebx); } /* mvc2: desperation mode */' + "`n") 'desperation')
}

# The camera follows the two fighters sub_00013E20 takes from the team order (the points); in simultaneous mode
# mvc2_sim_camera makes them the leftmost and rightmost fighter on screen, so partners scroll the screen too.
# sub_00059EA0 says whether a hit becomes a hit-grab (Captain America's Final Justice and the like). One condition
# is the victim's rotation place (+0x425) being 0, the point: with whole teams on screen a partner is grabbed too.
# sub_00045420 is the game's CPU opponent, run for every CPU fighter (+0x541), but it thinks only for the point
# (+0x425 0): mvc2_sim_place makes a CPU partner on screen think too (with mvc2_sim_controls letting its input through).
Edit-Sub 'sub_00045420' 'sim cpu partners' {
  param($c)
  return (Sub1 $c '    _fa = \(uint32_t\)\(MEM8\(esi \+ 0x425\)\) & 0xFFu;' '    { extern int mvc2_sim_place(uint32_t); _fa = (uint32_t)mvc2_sim_place(esi) & 0xFFu; } /* mvc2: simultaneous fighters */' 'sim cpu')
}

Edit-Sub 'sub_00059EA0' 'sim grab partners' {
  param($c)
  return (Sub1 $c '    SET_LO8\(edx, MEM8\(eax \+ 0x425\)\);' '    { extern int mvc2_sim_on(void); SET_LO8(edx, mvc2_sim_on() ? 0 : MEM8(eax + 0x425)); } /* mvc2: simultaneous fighters */' 'sim grab')
}

Edit-Sub 'sub_00013E20' 'mvc2_sim_camera' {
  param($c)
  return (Sub1 $c '(    MEM32\(0x334F7C\) = ecx;\r?\n)' ('$1    { extern void mvc2_sim_camera(void); mvc2_sim_camera(); } /* mvc2: simultaneous fighters */' + "`n") 'sim camera')
}

# Every frame sub_0016BF60 rebuilds the team order and points every fighter's opponent (+0x220) at the other team's
# point; in simultaneous mode mvc2_sim_retarget puts back each fighter's nearest opponent, so the whole frame uses it.
Edit-Sub 'sub_0016BF60' 'mvc2_sim_retarget' {
  param($c)
  return (Sub1 $c '(    MEM32\(0x5FAAA0\) = eax;\r?\n)' ('$1    { extern void mvc2_sim_retarget(void); mvc2_sim_retarget(); } /* mvc2: simultaneous fighters */' + "`n") 'sim retarget')
}

# A fighter's update sub_000566B0 builds its input history only for the point; mvc2_sim_controls lets a played partner
# through.
Edit-Sub 'sub_000566B0' 'mvc2_sim_controls' {
  param($c)
  return (Sub1 $c '(loc_00056708: ;\r?\n)' ('$1    { extern int mvc2_sim_controls(uint32_t); if (mvc2_sim_controls(esi)) goto loc_00056710; } /* mvc2: simultaneous fighters */' + "`n") 'sim controls')
}

# sub_0005C2F0 runs the character's command routine (special moves, vtable +0x43C entry 1) only for the point; a played
# partner runs it too.
Edit-Sub 'sub_0005C2F0' 'mvc2_sim_controls' {
  param($c)
  return (Sub1 $c '(loc_0005C304: ;\r?\n)' ('$1    { extern int mvc2_sim_controls(uint32_t); if (mvc2_sim_controls(eax)) goto loc_0005C30E; } /* mvc2: simultaneous fighters */' + "`n") 'sim specials')
}

# Netplay (src/mvc2_netplay.c, docs/ROLLBACK_NETPLAY.md). The main loop's frame call goes through mvc2_net_run_frame, which
# may run several frames (a rollback); the pad poll hands the raw pad entries to mvc2_net_pad_hook as soon as XInput has
# filled them; D3D's BlockUntilVerticalBlank returns at once while frames are re-simulated. With netplay off these are a
# plain call, a return and a test.
Edit-Sub 'sub_001F5D60' 'mvc2_net_run_frame' {
  param($c)
  return (Sub1 $c '    PUSH32\(esp, 0x001F5D7Au\); RECOMP_ABI_CALL\(0x0004A9E0u, sub_0004A9E0\);' '    { extern void mvc2_net_run_frame(void); mvc2_net_run_frame(); } /* mvc2: netplay frame driver, calls sub_0004A9E0 */' 'net frame')
}
Edit-Sub 'sub_001EC1F0' 'mvc2_net_pad_hook' {
  param($c)
  return (Sub1 $c '(    PUSH32\(esp, 0x001EC1FAu\); RECOMP_ABI_CALL\(0x001F6570u, sub_001F6570\);[^\r\n]*\r?\n)' ('$1    { extern void mvc2_net_pad_hook(void); mvc2_net_pad_hook(); }' + "`n") 'net pad')
}
Edit-Sub 'sub_00285ED0' 'mvc2_net_fast' {
  param($c)
  return (Sub1 $c '(loc_00285ED0: ;\r?\n)' ('$1    { extern int mvc2_net_fast(void); if (mvc2_net_fast()) { esp += 4; return; } } /* mvc2: no vblank wait while re-simulating */' + "`n") 'net vblank')
}
# On POSIX the main offline loop uses an absolute 60 Hz host deadline. Only its swap's vblank wait is replaced.
Edit-Sub 'sub_00285ED0' 'mvc2_offline_vblank_wait' {
  param($c)
  return (Sub1 $c '(loc_00285ED0: ;\r?\n)' ('$1    { extern int mvc2_offline_vblank_wait(uint32_t); if (mvc2_offline_vblank_wait(MEM32(esp))) { esp += 4; return; } } /* mvc2: offline host frame pacing */' + "`n") 'offline vblank')
}
# D3D KickOff (sub_002893C0) asks for a write-combine flush (NV2A 0x100410 bit 16) and spins until the GPU thread
# clears it, which it does between commands. A re-simulated frame's draws are skipped, so its kickoffs need not wait.
Edit-Sub 'sub_002893C0' 'no flush wait while re-simulating' {
  param($c)
  return (Sub1 $c '(    MEM32\(eax \+ 0x100410\) = ecx;\r?\n)(    goto loc_00289400;)' ('$1    { extern int mvc2_net_fast(void); if (mvc2_net_fast()) MEM32(eax + 0x100410) = ecx & ~0x10000u; } /* mvc2: no flush wait while re-simulating */' + "`n" + '$2') 'net kick flush')
}
# Sound command push (sub_001F03E0, eax = a 16-byte command): the game's sound layer (sub_0009A350..sub_0009B840) queues
# its requests at 0x38EE00 for the sound engine's thread. A re-simulated frame pushes again what its first run already
# sent, so mvc2_net_snd_push() drops those (the function always returns 0).
Edit-Sub 'sub_001F03E0' 'mvc2_net_snd_push' {
  param($c)
  return (Sub1 $c '(loc_001F03E0: ;\r?\n)' ('$1    { extern int mvc2_net_snd_push(uint32_t); if (mvc2_net_snd_push(eax)) { eax = 0; esp += 4; return; } } /* mvc2: a sound the first run of this frame already sent */' + "`n") 'net sound push')
}
# P1 (opt-in, -DpcGuard): the cancel DPC (sub_002C6908) must survive "the request already retired".
# The title cancels a synchronous request that is merely LATE (50 ms timeout); the request lives on the
# caller's stack and the same address is queued again, and the walk for its TD runs into the dummy tail TD.
# P0: XpCancelRequest (sub_002C4F12) must not queue a request that has already COMPLETED ([req+0x22]&8).
# Completion unlinks a request from the cancel list only when bit 0 is already set, so a request that completes between the title's 50 ms timeout
# and this call would be pushed on the list after completion; the caller then returns and the node is a dead stack frame.
Edit-Sub 'sub_002C4F12' 'mvc2_cancel_completed' {
  param($c)
  return (Sub1 $c '(loc_002C4F3A: ;\r?\n)(    SET_LO16\(eax, MEM16\(esi \+ 0x22\)\);)' ('$1    extern int mvc2_p0_off(void); { extern void mvc2_cancel_seen(uint32_t, uint32_t); mvc2_cancel_seen(esi, MEM8(esi + 0x22)); }' + "`n" + '    if ((MEM8(esi + 0x22) & 8) && !mvc2_p0_off()) { extern void mvc2_cancel_completed(uint32_t); mvc2_cancel_completed(esi); goto loc_002C4FB4; } /* mvc2: already completed */' + "`n" + '$2') 'p0 completed')
}
# Netplay read-status wait (src/mvc2_netplay.c, mvc2_net_read_poll): the loader channels (sub_000196F0) poll an
# asynchronous read's status once a frame; in a netplay session a read still in flight is waited for, so both PCs
# see it finish on the same frame.
Edit-Sub 'sub_001FEBE0' 'mvc2_net_read_poll' {
  param($c)
  return (Sub1 $c '(void sub_001FEBE0\(void\)\r?\n\{\r?\n(?:[^\r\n]*\r?\n){3,6}?    \(void\)_fa; \(void\)_fb; \(void\)_fas; \(void\)_fbs;\r?\n)' ('$1    { extern void mvc2_net_read_poll(uint32_t); mvc2_net_read_poll(MEM32(esp + 4)); }' + "`n") 'read poll')
}
# The clock (src/mvc2_netplay.c, mvc2_net_local_time): the Clock tower stages set their clock's hands from the local time
# (sub_001EC420, the game's one GetLocalTime). In a netplay session two PCs' clocks differ by a second or so, and the
# hands then differ in the state the two compare; there the time comes from the frame being run.
Edit-Sub 'sub_001EC420' 'mvc2_net_local_time' {
  param($c)
  return (Sub1 $c '    PUSH32\(esp, 0x001EC42Du\); RECOMP_ABI_CALL\(0x0020D465u, sub_0020D465\);[^\r\n]*' '    { extern void mvc2_net_local_time(void); mvc2_net_local_time(); } /* mvc2: GetLocalTime, from the frame in netplay */' 'local time')
}
if ($DpcGuard) {   # opt-in: P0 alone gave 0 crashes / 80 loaded launches; P1 can touch a stale ED, so it is not default
Edit-Sub 'sub_002C6908' 'mvc2_cancel_notfound' {
  param($c)
  $c = Sub1 $c '(loc_002C6931: ;\r?\n    ecx = MEM32\(ebx \+ 0x42C\);\r?\n    eax = MEM32\(ecx \+ 0x24\);\r?\n)' ('$1    if (eax == ecx) { extern void mvc2_cancel_selflink(uint32_t); mvc2_cancel_selflink(ecx); eax = 0; } /* mvc2: self-linked cancel node */' + "`n") 'a pop'
  $c = Sub1 $c '(    MEM32\(ebp \+ -16\) = eax;\r?\n)(    if \(CMP_EQ\(_fa, _fb\)\) goto loc_002C699B;)' ('$1    if (eax == (MEM32(esi + 4) & 0xFFFFFFF0u)) { extern void mvc2_cancel_notfound(uint32_t,uint32_t); mvc2_cancel_notfound(ecx, esi); goto loc_002C69DB; } /* mvc2: empty ED */' + "`n" + '$2') 'b empty ED'
  $c = Sub1 $c '(loc_002C6998: ;\r?\n)(    ebx = MEM32\(ebp \+ -8\);)' ('$1    if (eax == ebx) { extern void mvc2_cancel_notfound(uint32_t,uint32_t); mvc2_cancel_notfound(ecx, esi); ebx = MEM32(ebp + -8); goto loc_002C69DB; } /* mvc2: walk reached the tail */' + "`n" + '$2') 'c tail'
  return $c
}
}
if ($Hoplat) {   # diagnostic only: publish->guest completion latency probe ([HOPLAT])
Edit-Sub 'sub_002C685C' 'mvc2_done_hook' {
  param($c)
  return (Sub1 $c '(loc_002C685C: ;\r?\n)(    PUSH32\(esp, ebp\);)' ('$1    { extern void mvc2_done_hook(uint32_t); mvc2_done_hook(edx); }' + "`n" + '$2') 'hoplat')
}
}
