/* What ReFarmed has for the PC and the 3DS does without: upscaled pictures (PGXP, texture packs),
 * the second farmer's window, the second machine, online co-op, worker threads. */
#include "port.h"
#include "workers.h"

/* ---- gpu_band*.c, gpu_replay2.c, gpu_replay3.c: the CPU's own drawing at the upscale, by more threads */
int g_hd_images, g_smooth_sprites;
void band1_run(int32_t y0, int32_t y1) { (void)y0; (void)y1; }
void band2_run(int32_t y0, int32_t y1) { (void)y0; (void)y1; }
void band3_run(int32_t y0, int32_t y1) { (void)y0; (void)y1; }
void band4_run(int32_t y0, int32_t y1) { (void)y0; (void)y1; }
void gpu_replay_run(const void *j, int32_t y0, int32_t y1) { (void)j; (void)y0; (void)y1; }
void gpu_replay_run2(const void *j, int32_t y0, int32_t y1) { (void)j; (void)y0; (void)y1; }
void gpu_replay_run3(const void *j, int32_t y0, int32_t y1) { (void)j; (void)y0; (void)y1; }
/* ---- texpack.c */
unsigned g_texpack_gen;
int  texpack_glyph(int w, int h, const uint16_t *idx) { (void)w; (void)h; (void)idx; return -1; }
const TexImage *texpack_button(int g) { (void)g; return NULL; }
const TexImage *texpack_pair(int pair, int half) { (void)pair; (void)half; return NULL; }
const uint16_t *texpack_thin(const TexImage *r, int rad) { (void)rad; return r->px; }
uint64_t texpack_key(int w, int h, const uint16_t *px) { (void)w; (void)h; (void)px; return 0; }
const TexImage *texpack_find(uint64_t key) { (void)key; return NULL; }
void texpack_dump(uint64_t key, int w, int h, const uint16_t *px) { (void)key; (void)w; (void)h; (void)px; }
uint64_t texpack_key3d(uint64_t u, uint32_t pal, int bits) { (void)u; (void)pal; (void)bits; return 0; }
const TexImage *texpack_find3d(uint64_t key) { (void)key; return NULL; }
const TexHint *texpack_hints3d(int *n) { *n = 0; return NULL; }
void texpack_dump3d(uint64_t key, const char *name, int w, int h, const uint16_t *px) { (void)key; (void)name; (void)w; (void)h; (void)px; }
int g_texpack, g_texdump, g_artfix, g_texpack3d, g_texdump3d, g_btnstyle;
int  texpack_load(const char *dir) { (void)dir; return 0; }
int  texpack_load3d(const char *dir) { (void)dir; return 0; }
int  texpack_buttons(const char *dir, int style, const char *const bind[8]) { (void)dir; (void)style; (void)bind; return 0; }
void texpack_dump_to(const char *dir) { (void)dir; }
void texpack_dump3d_to(const char *dir) { (void)dir; }
void texpack_places3d(const char *dir) { (void)dir; }
int  texpack_write_png(const char *path, int w, int h, const uint16_t *px) { (void)path; (void)w; (void)h; (void)px; return 0; }

/* ---- machine.c, p2view.c */
int g_machine, g_heard, g_machine_probe, g_mirror, g_mirror_park, g_mirror_resume, g_split;
int g_view2, g_view2_run, g_view2_uploads_only;
void machine_init(void (*boot)(void)) { (void)boot; }
/* what a machine keeps (machine.c's list): the save states (savestate.c) take it */
void machine_parts(MachineAdd add) {
    mem_machine(add);
    add("cpu", &g_cpu, sizeof g_cpu);
    gte_machine(add);
    sched_machine(add);
    dma_machine(add);
    cdrom_machine(add);
    sio_machine(add);
    bios_machine(add);
    memcard_machine(add);
    spu_machine(add);
    quick_machine(add);
    cheats_machine(add);
    p2_machine(add);
    snd_thread_machine(add);
    ui_machine(add);
    add("gp0_addr", &g_gp0_addr, sizeof g_gp0_addr);
    add("hud_call", &g_hud_call, sizeof g_hud_call);
    add("held_call", &g_held_call, sizeof g_held_call);
    add("item_call", &g_item_call, sizeof g_item_call);
    add("menu_tile", &g_menu_tile, sizeof g_menu_tile);
}
int  machine_vblank(void) { return 0; }
void machine_farm_frame(CPU *c) { (void)c; }
void machine_hold(void) {}
void machine_unhold(void) {}
void machine_split_request(void) {}
int  machine_split(void) { return 0; }
int  machine_split_player(void) { return 0; }
void machine_bring_back(void) {}
void p2view_init(void) {}
void p2view_abort(void) { fatal("p2view_abort"); }
void p2view_events(CPU *c) { (void)c; }
void p2view_frame(CPU *c) { (void)c; }
const uint8_t *p2view_ram(void) { return NULL; }
void view2_gpu_write_gp0(uint32_t v) { (void)v; }
void view2_gpu_load_state(const void *src) { (void)src; }
const uint16_t *view2_gpu_vram(void) { return gpu_vram(); }
uint32_t view2_g_gp0_addr;
void view2_gpu_write_gp1(uint32_t v) { (void)v; }
uint32_t view2_gpu_read_data(void) { return 0; }
uint32_t view2_gpu_read_status(void) { return 0; }
void view2_gpu_vblank(void) {}
void view2_gpu_held_begin(int on) { (void)on; }
void view2_gpu_hud_begin(int on) { (void)on; }
void view2_gpu_menu_begin(int period) { (void)period; }
void view2_gpu_pgxp_store(uint32_t addr, uint32_t value, int ok, float x, float y, float w) { (void)addr; (void)value; (void)ok; (void)x; (void)y; (void)w; }
void view2_gpu_set_camera(const int16_t r[9], int32_t tx, int32_t ty, int32_t tz, uint32_t h, int32_t ofx, int32_t ofy) { (void)r; (void)tx; (void)ty; (void)tz; (void)h; (void)ofx; (void)ofy; }
void view2_gpu_sprite_alias(int ax, int ay, int bx, int by) { (void)ax; (void)ay; (void)bx; (void)by; }
void view2_gpu_sprite_anchor(int x, int y, float dx, float dy, float s, float z, int player) { (void)x; (void)y; (void)dx; (void)dy; (void)s; (void)z; (void)player; }
void view2_gpu_sprite_begin(int x, int y) { (void)x; (void)y; }
void view2_gpu_sprite_tag(uint32_t addr, uint32_t value) { (void)addr; (void)value; }

/* ---- netplay.c */
void netplay_host(int port) { (void)port; }
void netplay_join(const char *address) { (void)address; }
void netplay_set_delay(int frames) { (void)frames; }
int  netplay_role(void) { return 0; }
int  netplay_active(void) { return 0; }
int  netplay_start(int *bank, const char *guest_dir) { (void)bank; (void)guest_dir; return 0; }
const char *netplay_status(int *changed) { if (changed) *changed = 0; return ""; }
unsigned netplay_build_id(void) { return 0; }
void netplay_quit(void) {}

/* ---- workers.c */
int  wk_thread(int (*fn)(void *), void *arg) { (void)fn; (void)arg; return 0; }
void wk_lock(void) {}
void wk_unlock(void) {}
void wk_wait(int c) { (void)c; }
void wk_wake(int c) { (void)c; }
int  wk_cpu_count(void) { return 1; }
