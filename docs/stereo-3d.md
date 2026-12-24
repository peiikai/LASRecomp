# Stereoscopic 3D

The scene from two cameras, one per eye, on Windows and Linux (Vulkan). Settings, Video, "3D". macOS and iOS (Metal) and
Android don't have it.

| Setting | larecomp.ini | What it does |
|---|---|---|
| 3D display | `stereo_mode` = `off`, `sbs`, `ou`, `leiasr` | Off, Side by side, Over-under, or woven for a LeiaSR screen. |
| 3D depth | `stereo_depth` (0-30, default 3) | How far apart the two pictures of the far distance are, in percent of the picture's width. |
| Auto convergence | `stereo_auto_convergence` (default 1) | The screen plane follows the picture's subject. |
| Screen depth | `stereo_converge_scale` (50-200, default 100) | Automatic: the plane at this percentage of the subject's distance. |
| Screen distance | `stereo_convergence` (1-200, default 22) | Automatic off: the plane's distance in the game's units (Link is about 1 high; the camera is usually 20 to 25 away). |
| Swap eyes | `stereo_swap_eyes` | The left eye's picture for the right eye and the other way round. |

## How it is drawn

- **The cameras** (`runtime/nvn/stereo.c`). The game knows one camera. Its uniform blocks are read as they are copied for
  a draw; a perspective projection, a rigid view and their product in one of the engine's block layouts is a camera, and
  every copy of its matrices, their inverses and its position in any block is replaced by the eye's version. The eyes sit
  either side of the game's camera with an off-axis projection each (no toe-in, no vertical parallax). Nothing in the
  game's memory changes.
- **The light grid** (`light_tiles_fix` in `runtime/nvn/maxwell/translate.c`). In dungeons, caves and houses a compute
  shader sorts the lights into 30 x 17 tiles of the picture. It runs once for both eyes, with the game's own camera, and
  works a tile's edges out from the field of view alone, without an eye's shifted projection. So in 3D each tile is
  widened by what either eye sees beyond the game's camera through it. Without that a torch's light ends along straight
  lines where its tiles do.
- **Meshes around the camera** (`widescreen_camera_mesh` in `runtime/hle/widescreen.c`): the darkness around a dungeon's
  room, the Mysterious Woods' fog. They are made to fit the view of the game's camera and lie right in front of it, so
  both eyes get them as that camera sees them.
- **Drawing twice** (`runtime/nvn/vulkan/record.c`, the tape). While the frame is drawn for the left eye its commands are
  also copied to a tape with the right eye's uniform blocks in place. At the present the left picture is put aside, the
  tape is planned and played again into the same images, and both pictures are drawn into the window. The plan leaves out
  what no camera touches: shadow maps, environment maps, uploads, compute work with no image. So both eyes see one set of
  shadows, from the same light, and the shadow's place on the ground is worked out from each eye's own depth.
- **Shadows and screen effects** (ambient occlusion, bloom, depth of field, tone mapping, SMAA, FSR) run once for each eye
  from that eye's own depth and colour. Images that carry over from one frame to the next are kept for each eye.
- **Convergence**. Each eye's picture has no parallax at the screen plane. With Auto convergence a 12 x 8 grid of the
  frame's own depth is read back (a frame or two late, without waiting) and the plane goes to the nearer third of the
  distances in the middle of the picture, or nearer, so that the nearest things there don't come out of the screen by more
  than a third of the depth. It eases there over about a third of a second, holds still while the target moves by less than
  2 %, and jumps at a camera cut (the camera somewhere else, turned or with another field of view from one frame to the
  next). A camera that moves in for a text box, or back out, takes the plane along at once.
  The depth is the scene's: of the buffers draws with a camera went to, the largest of a picture's shape, and of those as
  large the one with the most draws. The shadow map is square and larger, and effects are drawn into it with the camera's
  block; a dungeon's darkness comes last, with an empty buffer.
- **HUD, menus and movies** have no camera: they are the same in both eyes, at the depth of the screen. A frame with no
  camera at all (the title, a movie, loading) is drawn once and shown to both eyes.
- Generated frames (frame interpolation) are off while 3D is on.

The cost is about twice the GPU time of 2D or a little less, as shadow maps and other shared work are done once.

## LeiaSR screens

Acer SpatialLabs and Samsung Odyssey 3D screens show both pictures at once through a lens that follows the viewer's eyes.
Weaving them together is done by the Leia SR runtime those screens' software installs. ReAwakening loads it when the mode is
chosen; nothing of it is included.

- **Windows** (`runtime/nvn/vulkan/leiasr.c`): the runtime's folder is looked for in `%ProgramFiles%\LeiaSR\Platform\bin`,
  then `%ProgramFiles%\Acer\SpatialLabs\Platform\bin`, the older `Simulated Reality` folders, and the search path. The
  weaver is a Direct3D 11 one: both eyes are drawn into a texture shared with a Direct3D device, and the woven picture goes
  into a window laid over the game's. While the screen's camera sees no one the weaver shows the left eye's picture alone:
  no depth then is not a fault. `LARECOMP_LOG_LEIASR=1` logs how many eye samples had a viewer.
- **Linux** (`runtime/nvn/vulkan/leiasr_linux.c`): Leia's runtime for Linux, x86-64, 1.39 or later, through its Vulkan
  weaver. It is looked for in `SR_RUNTIME_PATH`, `/etc/leia/sr/1/active_runtime.json` and the library path.
- The menu, and everything while no runtime or screen is there, shows flat with the lens off. The 3D display row says why.

**Ghosting (crosstalk)** is a little of one eye's light reaching the other: a faint second outline beside bright edges that
are far in front of or behind the screen. What is done about it:

- The runtime corrects for it in linear light. The pictures are sRGB-encoded, so the weaver is told to convert them.
- Late latching is on where the runtime has it: the weave uses the newest eye position.
- The subject stays near the screen's own depth, where both eyes see the same place, and the HUD at it.
- Less 3D depth is less ghosting. If some is left, turn that down first.

## Switches

See [debug-hooks.md](debug-hooks.md#stereoscopic-3d).
