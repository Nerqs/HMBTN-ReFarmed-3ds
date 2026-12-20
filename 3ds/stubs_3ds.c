/* What ReFarmed has for the PC and the 3DS does without: upscaled pictures (PGXP, texture packs),
 * the second farmer's window, the second machine, online co-op, worker threads. */
#include "port.h"
#include "workers.h"

/* ---- gpu.c's extras for the upscaled picture */
int g_pgxp, g_pgxp_persp, g_pgxp_cracks, g_truecolor, g_smooth_shading, g_interp, g_gpu_route;
double g_depth_margin;
uint32_t g_gp0_addr = 0xFFFFFFFFu;
int g_hd_images, g_smooth_sprites;
int (*g_scene_3d)(void);
void gpu_set_upscale(int n) { (void)n; }
int  gpu_upscale(void) { return 1; }
void gpu_set_threads(int n) { (void)n; }
int  gpu_threads(void) { return 0; }
void gpu_interp_enable(void) {}
void gpu_smooth_scan(uint32_t addr, const uint8_t *ram, uint32_t h, int32_t ofx, int32_t ofy) {
    (void)addr; (void)ram; (void)h; (void)ofx; (void)ofy;
}
/* ---- texpack.c */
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
