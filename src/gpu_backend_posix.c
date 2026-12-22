/*
 * The render back end on macOS and other POSIX hosts: none yet.
 *
 * gpu_backend.c is the D3D11 back end for the NV2A pushbuffer executor. Here no
 * back end is registered, so the executor's CPU rasteriser draws into guest
 * memory and the toolkit's SDL2/OpenGL framebuffer window presents it, as with
 * RECOMP_GPU=0 on Windows. Render scale, the hi-res texture pack, the sprite
 * filters and the room's frame grab need a GPU back end and are not available.
 */
#include <stdint.h>
#include <stdio.h>

int mvc2_pack_count(void) { return 0; }
void mvc2_pack_rescan(void) { }
uint32_t mvc2_gpu_flips(void) { return 0; }
void mvc2_frame_grab_request(void) { }
int mvc2_frame_grab_get(uint32_t *out, int *w, int *h) { (void)out; (void)w; (void)h; return 0; }
void mvc2_render_percent(int pct) { (void)pct; }   /* the CPU rasteriser draws at the guest size */
void mvc2_gpu_vsh_set(int on) { (void)on; }

void mvc2_video_request(int scale, int hires, int sprite_filter, int smooth, int sharpen)
{
    (void)scale; (void)hires; (void)sprite_filter; (void)smooth; (void)sharpen;
}
void mvc2_gpu_backend_install(void)
{
    fprintf(stderr, "[GPUBE] no GPU back end on this platform: CPU rasteriser\n");
}
void mvc2_gpu_state_after_load(void) { }
