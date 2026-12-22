/*
 * Stand-ins, on macOS and other POSIX hosts, for the parts of the game's glue that are Win32 through and through and
 * are not built there yet (CMakeLists.txt): the F1/Esc menus (mvc2_overlay.c), the lobby room and its panel
 * (mvc2_room.c, mvc2_panel.c), the borders (mvc2_borders.c), the freeze/crash reports (mvc2_diag.c), the first-run
 * copy (mvc2_firstrun.c) and the firewall rules (mvc2_firewall.c). Each answers as its feature does when it is off:
 * no menu open, no room, no border, no report.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* mvc2_overlay.c */
/* mvc2_overlay_active and mvc2_overlay_flip_wait: the launcher menu's (mvc2_menu_sdl.c) */
void mvc2_overlay_init(void) { }
void mvc2_overlay_log_video(const char *why) { (void)why; }
void mvc2_overlay_video_line(char *out, size_t n) { if (n) out[0] = 0; }

/* mvc2_room.c: no room (no --lobby) */
void mvc2_room_init(void) { }
int  mvc2_room_role(void) { return 0; }
int  mvc2_room_lobby_main(void) { return 0; }
void mvc2_room_frame(void) { }
int  mvc2_room_active(void) { return 0; }
const char *mvc2_room_server(void) { return NULL; }
void mvc2_room_switch(const char *addr) { (void)addr; }
int  mvc2_room_match_info(char *server, size_t n, char *token, size_t tn, uint32_t *match)
{
    (void)server; (void)n; (void)token; (void)tn; (void)match;
    return 0;
}
/* mvc2_find.c: no public room server here, so an address is used as typed. */
void mvc2_public_resolve(const char *addr, char *out, size_t n) { snprintf(out, n, "%s", addr); }
int  mvc2_room_streaming(void) { return 0; }
void mvc2_room_upload(uint32_t first, const uint32_t *in01, uint32_t count) { (void)first; (void)in01; (void)count; }
void mvc2_room_buttons_changed(const char *hex, long long t) { (void)hex; (void)t; }

/* mvc2_panel.c */
void mvc2_panel_init(void) { }
int  mvc2_panel_typing(void) { return 0; }
int  mvc2_panel_pad(uint32_t b, int playing) { (void)b; (void)playing; return 0; }

/* mvc2_borders.c */
void mvc2_border_init(void) { }

/* mvc2_diag.c */
void mvc2_diag_where(const void *addr, char *out, size_t n) { snprintf(out, n, "%p", addr); }
void mvc2_diag_log_start(const char *data_dir) { (void)data_dir; }
void mvc2_diag_flush(void) { fflush(stdout); fflush(stderr); }
void mvc2_diag_build_line(void) { }
void mvc2_diag_start(unsigned freeze_secs, int verbose) { (void)freeze_secs; (void)verbose; }
void mvc2_diag_install_crash_filter(void) { }

/* mvc2_firstrun.c: the game files are where the README says to put them */
int mvc2_first_run(void) { return 1; }

/* mvc2_firewall.c: no --open-firewall / --close-firewall here */
int mvc2_firewall_cmd(void) { return -1; }

/* ── Toolkit hooks the Windows build links that this host's toolkit does not have ──
 *
 * The file-operation counters (patch 0037) and the rumble settings live in the toolkit's Win32-only code (kernel_file.c,
 * xinput_device.c), and the window's title note in the GDI window (fb_present.c). The APU's effects gain and music-voice
 * marks and the pushbuffer thread's flush event are not in this repo's toolkit patches at all. Here they are inert:
 * the effects level stays 100%, the music voice is not told apart, and netplay sees no frame as loading. The KickOff
 * flush event is made by mvc2_kick_flush_wait (recomp_manual.c) and set by the toolkit's ack (patch 0045). */
volatile unsigned long xbox_file_watch_tid;
volatile long xbox_file_ops_all;
const wchar_t *xbox_file_watch_stream;
volatile const wchar_t *xbox_fb_title_note;
void *g_nv2a_flush_event;
void xbox_InputSetRumbleStrong(int on) { (void)on; }
void xbox_InputSetRumbleMinMs(int ms) { (void)ms; }
void apu_set_sfx_gain(float g) { (void)g; }
void apu_music_begin(void) { }
void apu_music_end(void) { }
long apu_music_voice_offs(void) { return 0; }
