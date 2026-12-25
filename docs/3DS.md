# The Nintendo 3DS version

`python build.py --3ds` recompiles the game as for the PC and compiles `generated/`, most of `runtime/` and
`3ds/` with devkitARM (`3ds/Makefile`). Files of `runtime/` that belong to the PC's window, renderer, threads
and co-op are left out there; the linker's `--wrap` puts the 3DS versions of some functions in their place.

| File | |
|---|---|
| `platform_3ds.c` | start, end, buttons, the frame's timing, default options |
| `gpu_thread.c` | the pictures handed to the screens, the options of the drawing, test pictures |
| `gpu_queue.c` | the PlayStation GPU's commands, carried out by a worker on the third core |
| `c3d_renderer.c`, `psx.v.pica` | the picture drawn by the graphics chip (PICA200), behind ReFarmed's hooks for a hardware renderer |
| `snd_thread.c`, `audio_3ds.c` | sound on the third core, and its output (needs `dspfirm.cdc`) |
| `disc_ahead.c`, `disc_patch.c` | the disc image read ahead; a translation's sectors (`texto-<lang>.dat`) |
| `ui.c`, `ui_draw.c`, `ui_art.c` | the bottom screen; its art is read from the player's disc image |
| `lang/*.txt`, `lang/make_text.py` | the bottom screen's text, one file a language (build.py `--ui`, or `--lang`) |

The New 3DS models are needed: the port uses their third core and the 804 MHz clock.

On the SD card, `/3ds/hmbtn/` also gets `hmbtn.ini` (options), `saves/`, `perf.csv` (one line a second:
speed and where the time goes), `close.log` (how the last closing went) and, if the game stops moving,
`freeze.log`.

Keep in mind when changing the drawing: the emulator gives zeroed registers and does not show what the chip
does while it is fed. Everything there has to be tried on a console.

`runtime/gpu.c` runs here as on the PC with Vulkan: it keeps VRAM, the wide picture, PGXP, the edge fill and
the in-between pictures (`interp`), and gives each primitive to `c3d_renderer.c`, which keeps it until the
picture is shown and converts the textures it needs. What the chip drew is not copied back into VRAM.
`interp`, `edgefill` and `sharp` are on by default on the New 3DS models (all are in the options). With `sharp` off
the top screen is drawn 800x480 and the chip averages each four dots: steadier edges, softer far scenery.
