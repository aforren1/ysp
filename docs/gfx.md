# ysp/gfx.h design notes

This note explains why `ysp/gfx.h` has its current form and records what
was measured. The manual in the header tells you how to use it. The plan
that asked for the header is section 4.3 of [rig_spec.md](rig_spec.md).

The numbers come from three machines:

- **The laptop**: Windows 11 25H2, an i7-1360P with an Intel Iris Xe
  (driver 32.0.101.7088) that drives a 1920 x 1200 panel at 60 Hz, and an
  NVIDIA RTX A500 with no outputs. ANGLE is the copy in Docker Desktop's
  Electron folder, `2.1.23876 git hash: fffbc739779a`, unless a section
  names `2.1.25848` (the copy in Electron v38.8.6).
- **The Linux desktop**: Debian 12, an i5-14500 with its Intel UHD 770,
  and an AMD Radeon RX 6600; Mesa 22.3.6.
- **The Mac mini**: Apple M2, ANGLE from Electron 43.8.3. It checked the
  row order (a scissored clear of GL's row 0 read back as the IOSurface's
  first row, `tests/adapt/screen_metal_test.c`), and the bindings' window
  tests drew frames on it. No gfx timing comes from it.

The software renderers are ANGLE on D3D11 WARP and on Vulkan SwiftShader,
and Mesa llvmpipe. No photometer, spectroradiometer, photodiode or Bits#
was used, so no number here is a measurement of light.

## What the GPU and ANGLE report

Queries made before the design, offscreen:

| Question | Answer |
|---|---|
| The panel's link | `IDXGIOutput6::GetDesc1`: 8 bits per color, SDR (G22, P709), 270 cd/m2. EDID primaries R (0.600, 0.370), G (0.356, 0.550), B (0.155, 0.110), white (0.3135, 0.3291): a narrow gamut. |
| 10-bit swapchain | `R10G10B10A2_UNORM`: a flip-model swapchain is made; the sRGB color space can present and use an overlay. |
| ANGLE's 10-bit and float surfaces (spec 13) | On the D3D11 device: config 101 is RGBA 10/10/10/2, config 76 is RGBA16F. A client-buffer pbuffer on an `R10G10B10A2` texture works: a clear of 513/1023 reads back as 513 through D3D. |
| So, 10-bit output here | The GPU side works. The link is 8 bits per color, so the driver truncates or dithers. Which one cannot be found without a photometer. `ygfx_open()` refuses `YGFX_OUT_10`. |
| Float targets | `EXT_color_buffer_float`, `EXT_float_blend`, `OES_texture_float_linear` on Iris Xe (D3D11), WARP, SwiftShader, NVIDIA (Vulkan) and Mesa 23.2 llvmpipe. A float32 clear of 0.123456789 reads back as 0.123456791. |
| Float to 8-bit and 10-bit codes | Every code k written as k/255 or k/1023 reads back as k, on all four ANGLE renderers. |
| Program binaries | One format, ANGLE's own (0x93A6), valid for one ANGLE build on one adapter and driver. There is no portable binary for GL ES 3.0. |
| Software GL for CI | ANGLE on D3D11 WARP and on Vulkan SwiftShader; Mesa llvmpipe through EGL's surfaceless platform. No window and no Khronos header. |

## The row order of the back buffer

ANGLE's pbuffer on a D3D11 texture (`EGL_ANGLE_d3d_texture_client_buffer`)
puts GL's row 0 at D3D's row 0, which is the top of the screen. A clear of
GL's upper half read back through D3D as the bottom rows. So on DXGI_FLIP
and COMPOSITION the output stage writes the rows the other way, and a
headless context keeps GL's own order. A visible check in an 800 x 600
window confirmed it: a rect placed at the top-left showed at the window's
top-left through GDI, with the same codes as `ygfx_read_output()`
(140, 115, 102 for 0.55, 0.45, 0.40).

ysp/screen.h's METAL backend draws through ANGLE's pbuffer on the
drawable's IOSurface (`EGL_ANGLE_iosurface_client_buffer`, ANGLE's Metal
back end), and that pbuffer also puts GL's row 0 at the IOSurface's row 0,
the top: a scissored clear of GL's row 0 read back as the IOSurface's
first row (the Mac mini). So the output stage writes the rows top-down on
METAL too. On macOS, gfx frames are drawn by the bindings' window tests
(Python through the wheel, and `test_mex_vis_gfx.m` and
`test_mex_vis_window.m` in MATLAB R2026b: docs/bindings.md, "macOS: the
main thread"). No gfx timing has been measured on macOS.

## Coordinates

The convention lives in one function, `ygfx__place()`, and its helpers.
Screen pixels have the origin at the top-left corner, x right, y down;
positive angles turn +x toward +y, which is clockwise on the screen. A
stimulus has a `place`, the screen point x, y are measured from (nine
choices, the center by default), and an anchor, the point of its own box
that sits at x, y and that it turns about (`ax`, `ay`, the center by
default, as in Phaser). The pattern is defined about the box's own center,
so the anchor moves a pattern without changing it. The test checks that a
gabor placed by its center and by its top-left corner gives the same bits.

SDL3 reported a pixel density of 1.000 and a display content scale of
1.000 for a window on this panel, so mouse coordinates are pixels here.

**Centimeters.** `YGFX_CM` (2) is the third unit, for a definition that
gives every size in cm ([experiment_format.md](experiment_format.md) gap
G14, decision D23). px per cm is the drawable's width x 10 /
`view.width_mm`. `view.width_mm` is the drawable's width in mm already
(ysp/rigfile.h, VIEWING GEOMETRY), so the factor is exact for a window
too: the acceptance rig's 1024 px over 320 mm is 32 px per cm.
`view.distance_mm` is not read. A gfx in `cm` without `view.width_mm`
above 0 is refused, as `deg` is without its geometry (D23: a run without
the rig's `view` does not start). Units past `YGFX_CM` are refused, so
such a value cannot draw as pixels with no message. The origin, the axes
and `ori` are those of pixels and degrees.

**The simulated display's size.** ysp/screen.h's SIM backend has no
pixels, so its mode reports no size, and `ygfx_open()` takes
`desc.width` and `height`, or 800 x 600. `ygfx_open_screen()` has the
screen's desc, so on SIM it passes `sd->window_w` and `window_h` as the
size when the gfx desc gives none (each axis alone); a screen with a mode
ignores both. `ygfx_open()` on a screen opened apart cannot see the
window size: there it is `desc.width`, `height` or 800 x 600. ysp-vis
opens its gfx that way, so it keeps the open option `size` of a SIM
screen and puts it in `desc.width` and `height`. The alternative, a size
in `yscr_caps.mode` for SIM, would cover both calls, but SIM's code-slot
check and the patch read `caps.mode`, and `ygfx_open_screen()`'s
`gd->width` would not win over the window.

## Local coordinates come from gl_FragCoord

An earlier form interpolated each fragment's point in the stimulus frame
from the quad's vertices. Against a CPU reference in double, its errors
were large on the software renderers and grew with spatial frequency:

| Renderer | Grating max error, interpolated | Grating max error, from gl_FragCoord |
|---|---|---|
| Iris Xe (D3D11) | 1.7e-5 (gabor 1.6e-4) | 1.7e-5 (gabor 1.2e-6) |
| WARP | 1.1e-3 | 1.2e-5 |
| SwiftShader | 2.1e-2 | 1.4e-4 |
| llvmpipe | 3.2e-5 | 1.2e-5 |

A rasterizer snaps vertex positions to its subpixel grid, and the
interpolated coordinates move with the snapped vertices. So the vertex
shader hands the fragment shader the stimulus's exact center (flat), and the
fragment shader computes its point from `gl_FragCoord`, which is the exact
pixel center. The quad only has to cover the stimulus. Shapes with no
aperture are clipped to the box in the shader, so snapping cannot move an
edge either.

## Shaders on GL ES 3.0

GL ES 3.0 has no portable binary, so the runtime takes text: the user's
body wrapped by `ygfx_shader_wrap()`, which the pack tool calls too, so
the two cannot disagree. ANGLE compiles it when the pack loads. The
compiler's log names the body's own lines: the wrapper puts `#line 1`
before the body, and the test checks that an error on the body's line 3
is reported as `0:3` (ANGLE `0:3:`, Mesa `0:3(`). A program binary cache
A program binary cache cuts the open from seconds to tens of ms ([The
program cache](#the-program-cache)).

### A user shader's texture

`stim.tex` of a USER stimulus (`ygfx_user_desc.tex`) goes to unit 0 as
`ysp_tex0`, or to `ysp_utex0` for an R16UI texture, as an IMAGE's
texture does. The texture is in the draw's command, so the feedback check
refuses a draw into the target that the body samples (`YGFX_ERR_ORDER`),
and runs split where the texture changes. A texture id that is not this
gfx's is refused (`YGFX_ERR_ARG`), and so is a video texture (its planes
need the video program). This answers docs/rig_spec.md 15.6: a USER
shader can sample a render target (PsychoPy's `VSHD_Distortion.py` and
the panorama demo need it).

Without `stim.tex`, `ysp_tex0` stays unbound for a USER draw, and the
manual says its value is undefined. Binding a 1 x 1 texture there would
cost a bind per run for a body that has no use for it.

The graded mask (rig_spec 15.6, `face_jpg.py`): a body multiplies a
carrier by `ysp_bilinear(ysp_tex0, ...)` of any image, which is tile 6 of
`gfx_gratings`. MASK_TEX stays a distance shape.

### The shader contract version

`YGFX_SHADER_CONTRACT` (2) names the SHADER CONTRACT. The pack stores it
with each shader entry (docs/pack.md, SHADER) and the player refuses a
shader built for another version, so a pack never runs a body under a
wrapper that means something else. The number changes when what the
wrapper does to a body changes: the names it gives the body, their
meaning, the blend. A change to the wrapper's text that keeps its meaning
(a comment, a reordered declaration) keeps the number; the player then
logs that the wrap hash differs. The contract is 2 because a body that
samples `ysp_tex0` needs the binding of `stim.tex` above: a player of
contract 1 would run such a body and read garbage.

The test pins the FNV-1a 64 of the wrapper's text for one body per mode.
A change to the text fails the test with the new hashes printed, which
forces the decision: raise the contract or not, then update the pins.

## The stimulus block and the batch

### Compile time and the batch length

With a batch of 256 stimuli, an open that compiled eight programs took
7.4 to 8.7 s through ANGLE on D3D11 (12 to 20 s on WARP). Per program,
measured:

| Stim block in the shader | Compile and link per program |
|---|---|
| `vec4[16]` (one stimulus) | 27 to 48 ms |
| `vec4[256]` (16 stimuli) | 69 to 88 ms |
| `vec4[1024]` (64 stimuli) | 226 to 265 ms |
| `vec4[4096]` (256 stimuli) | 940 to 1280 ms |
| an array of 256 structs | not timed per program; the open of eight took 7.4 to 8.1 s, as with `vec4[4096]` (7.6 to 8.7 s) |

The polygon loop made no difference (835 to 1126 ms without it). The time
grows with the length of the dynamically indexed uniform array. Batch
length against open time and CPU time per frame (bench, 1000 gabors,
CPU in `begin()` to `end()`). The bench's open is a separate run whose
program count was not recorded, so its 18.8 s at 256 does not compare
with the eight programs' 7.4 to 8.7 s:

| Batch | `ygfx_open()` | 1000 gabors, CPU mean |
|---|---|---|
| 16 | 0.8 s | 387 us |
| 64 | 2.2 s | 508 us |
| 256 | 18.8 s | 132 us |

16 is kept: a whole frame of 1000 stimuli stays under 0.5 ms of CPU, and
the open stays under 1.5 s.

### One uniform block, four free floats

The per-stimulus uniform block stays at 256 bytes (16 vec4). ANGLE's
compile time on D3D11 grows with the length of the dynamically indexed
array (the batch table above), so a longer block would make
`ygfx_open()` slower for every user. Strokes, the miter limit and the
tint use four floats that the basic stimuli leave free; the rest is
derived in the shader or kept on the CPU:

| Float | Use |
|---|---|
| `look.w` | the stroke band's center offset, px (the CPU tests `visible`, so the shader does not need it) |
| `shape.w` | the band's half width, px; 0 is a fill |
| `dir.a` | the miter limit; its sign is the polygon's orientation; 0 is ROUND |
| `color.a` | IMAGE: the tint's alpha |

The tint's rgb goes into `color.rgb` (color and ADD images) or into `dir`
on the CPU (modulation images). The source rectangle goes into `p[0..3]`,
which an IMAGE does not use otherwise. A group never reaches the shader:
`ygfx__place()` composes it into the stimulus's center, axes and pixels
per unit.

## Strokes

A stroke is the band between the offsets a1 < a2 of the boundary. Its
coverage is F(d - a2) - F(d - a1), with F the fill coverage under the
stimulus's edge profile. This is the hard band convolved with the
profile's kernel. The shortcut F(|d - c| - s/2) gives a band that reaches
1 at every width; the true band does not when s is narrower than the edge.
The test checks this: a 1 px band under a Gaussian edge of SD 2 px peaks at
0.197 (2 erf(0.25 / sqrt 2)), not 1.

A round join is the SDF's own offset, so one SDF value serves both
offsets. A mitered RECT or CROSS uses the box's Chebyshev distance, whose
offsets keep sharp corners. A mitered convex POLYGON uses the max of its
edges' line distances. Past the miter limit, a bevel plane per corner cuts
the corner; the bevel depends on the offset level, so a band needs the SDF
at both levels. For a polygon, one loop gives both levels, because only the
bevel terms depend on the level. A right angle's miter is sqrt 2 times the
width, so RECT and CROSS bevel only below a limit of 1.414. MITER on a
curve, a rounded rect or a concave polygon is refused
(`YGFX_ERR_ARG`): a concave corner's miter is not the max of line
distances.

## The edge model against truth

The pixel checks compare the GPU with the CPU form of the same function.
They cannot see where that function is not the Euclidean distance, or
where a profile of the distance is not a blur of the shape. Both happen,
by design, and the manual's EDGES says so. Coverage is F(d): the profile
of the signed distance to the nearest boundary point.

- **F(d) is a blur only on a straight edge.** At a vertex of interior angle
  a, the Gaussian blur of the hard shape is a / 360 of the step and F(0) is
  0.5: 0.25 off at a right angle, 0.333 at 60 degrees, 0.083 at 150
  degrees. Above 1/255 of the step within 3.75 SD of a right-angled vertex.
  On a disc of radius R, F(d) is about 0.2 SD / R above the blur at the
  boundary: 0.448 at R = SD, 0.115 (2), 0.041 (5), 0.020 (10), 0.010 (20),
  0.004 (50).
- **MITER's field is a bound outside corners.** It is the largest distance
  to the edges' lines: Euclidean inside a convex shape, below the Euclidean
  distance outside a corner. A soft outer edge there is up to 0.083 of the
  step too high for a right angle (at 1.17 SD along the bisector), more at
  sharper corners. This does not depend on the edge width: it scales with
  it.

The analytic numbers came from double-precision integrals (the disc's
exact blur is the noncentral chi-square CDF with 2 degrees of freedom).
The test `gl_edge_truth` measures them on the GPU against references that
share none of the header's arithmetic: the exact blur of a rect (a product
of erf), the blur of a disc by a 2000-panel Simpson integral, and the
Euclidean distance by brute force over a rect's four edge segments. Each
measured deviation must be at most the analytic value plus the renderer's
tolerance and at least 0.9 (vertex, disc) or 0.5 (MITER corner, sampled
off its worst point by the pixel grid) of it.

| Check (GAUSSIAN, SD 2 px) | Analytic | Iris Xe | WARP | SwiftShader | llvmpipe |
|---|---|---|---|---|---|
| 90 deg vertex on a pixel center, F(d) minus the blur | 0.2500 | 0.2500 | 0.2500 | 0.2500 | 0.2500 |
| disc, R = 5 SD, F(d) minus the blur | 0.0406 | 0.0406 | 0.0406 | 0.0406 | 0.0406 |
| disc, R = 20 SD | 0.0100 | 0.0100 | 0.0100 | 0.0100 | 0.0100 |
| MITER rect fill, F(field) minus F(Euclidean d) | 0.0830 | 0.0800 | 0.0800 | 0.0800 | 0.0800 |

A user who needs a soft edge that is exactly a blur uses a straight edge,
or for a sharp rect the exact separable blur (EXACT_BLUR, [Exactness as
measured](#exactness-as-measured)).

## Open time and the SDF's call sites

Calling the SDF from three places in the aperture (a fill, a band at one
level, a band at two levels) made `ygfx_open()` take 3.2 to 5.0 s on the
Iris Xe (five runs) and 3.9 s on WARP: ANGLE's D3D11 path inlines a
function at every call site, and this one holds two polygon loops. One
function gives both levels and has one call site: 1.31 to 1.43 s on the
Iris Xe (five runs) and 1.40 s on WARP, for eight built-in programs and
the output stage.

## MASK_TEX

`ygfx_sdf_from_mask()` runs Felzenszwalb and Huttenlocher's exact
squared Euclidean distance transform twice (to the nearest inside texel,
to the nearest outside texel) and puts the boundary halfway between the
two texel centers. The test compares it with a brute-force search on 20
random masks: equal in every texel. Against an analytic disc of radius 24
texels, the largest difference is 0.49 texel; a binary mask places its
boundary only to within half a texel's diagonal (0.71). The shader samples
the texture by the same four-texelFetch bilinear as images, so an R32F
mask needs no `OES_texture_float_linear`. A box of another aspect ratio
than the texture's is refused: a non-uniform fit would scale the distance
differently along each axis. `ygfx_hit()` returns false for a mask,
because the distances are on the GPU only.

## Images

### Sprites and tint

Nearest sampling reads one texel by `texelFetch` at an integer address
clamped to the source rectangle, so no neighbor can contribute. Linear
sampling interpolates by hand from four `texelFetch` whose addresses are
clamped to the rectangle. The alternative, the sampler's own linear
filter with the sample point clamped half a texel inside, was not kept:
the hand form is exact for any rectangle, it needs no padding, and its
weights are float on every renderer. The test measured the hand form
within 8.4e-7 of a double reference on all four renderers. There are no
mipmaps: draw sprites at 1:1 or larger.

The color image program filters straight-alpha RGBA and RG texels as
premultiplied, then divides back, so a straight-alpha sprite drawn linear
at 16x gets no dark fringes. `image_desc.premultiplied` states a
premultiplied texture.

The tint multiplies linear light. For a modulation image it multiplies
`dir` and the amplitude, which `dir` and `contrast` already do; the manual
says so.

### Encoded textures from a pack

A pack's TEXTURE entry loads as stored: the stored bytes are
`texture_desc.enc`, unchanged, and the pack tool refuses at build every
encoding that `ygfx_texture()` would refuse (the tool's half is in
docs/pack.md 4.9). The rules:

- Linear values carry no encoding (all 0), the only form that every use
  takes: modulation, ADD, coverage and a shader's `ysp_tex0` read raw
  values, and an encoded texture draws as a color image only.
- Gray (R8, RG8) may state a transfer, matrix RGB and primaries DEVICE.
  Gray has no chromaticity of its own; its light is the display's white at
  each level. Other primaries on gray are refused. The alternative, the
  tool linearizing 8-bit sRGB to 8-bit linear, merges the dark codes: the
  256 sRGB codes become 183 linear codes (codes 0 to 6 all 0, 7 to 17 all
  1). To R16F it would keep them, at twice the GPU memory and four times
  the pack size (R16F is stored as f32).
- sRGB codes in RGB need their primaries named in the source description
  (`bt709`: converted through the calibration's chromaticities; `device`:
  the transfer decoded, the RGB shown as the display's). An untagged PNG
  does not say which, so the tool stops rather than guess.

For gray, the video program's RGB branch spreads the texture's level to
rgb and takes alpha from g, by the channel count that every IMAGE block
carries (`ysp_misc.x`). An encoded texture refused as a modulation, ADD,
coverage or shader texture says why: those uses read linear values.

### Rows bottom first

A renderer that writes GL's row order, bottom first, needs its texture
upright: `ygfx_import_desc.rows` (a `ygfx_rows`) says which. The name and
the enum are `ygfx_desc.rows`'s, which says the same of framebuffer 0. The
need came from the filly renderer probe ([filly_probe.md](filly_probe.md),
findings 8 and 9, section 5).

| Choice | Why |
|---|---|
| `BOTTOM_UP` says texel row 0 is the image's bottom; `AUTO` (0) and `TOP_DOWN` are top first | A zeroed desc draws top first |
| Both import kinds, every format, each NV12 plane | Only the row of each `texelFetch` turns over (row `H - 1 - y` for the image's row `y`; the CbCr plane's `H` is `ceil(h / 2)`). The source rectangle, the clamps and the bilinear weights are the top-first image's, so the image is bit for bit the same texels uploaded top first: no filtering change, no half-texel shift |
| The turn only in programs made with `YSP_ROWS_UP` | A turn chosen per fragment in the image programs cost 4 % of a linear 1080p image and 10 % of a linear encoded one ([Images with rows bottom first](#images-with-rows-bottom-first)). The variants (image color, modulation, add, video, and their instanced forms) compile at the first `BOTTOM_UP` texture; every other image runs the top-first code |
| Refused as a mask, a glyph atlas or a user body's `ysp_tex0` | Those read texels as stored; a turned mask would be drawn upside down without a message |

The variants add 544 bytes to the handle (the program ids and the GL
backend's larger program table).

### Shared textures

| Choice | Why |
|---|---|
| `ygfx_texture_shared()`, `ygfx_shared_desc`, `ygfx_native` | The texture a renderer in a sharing context draws into: immutable RGBA8 storage made by the gfx through its own GL calls (no raw GL, no reset), its GL name and sized format given |
| `GL_RGBA8` with an encoding, or `GL_SRGB8_ALPHA8` (`srgb`) | filly writes sRGB codes into RGBA8 (through its own sRGB view); the gfx decodes them in float. A renderer that writes linear values on GL ES or WebGL (no texture views) needs the GPU to encode: an sRGB texture, read back through the GPU's decode, so its `enc` is all 0. Float formats are not offered: no renderer was measured writing one |
| Backend version 5: `texture_src.srgb`, `texture_native` | The core has no GL of its own; open takes versions 3 to 6, refuses a newer table, and reads `texture_native` from a version 5 or later table only |
| Double buffering by `ygfx_texture_rebind()` | Two shared textures and a rebind each frame: no GL call. A texture's row order goes with its texels, so a top-first texture rebound to a bottom-first one shows it upright |

The sRGB decode is the driver's: llvmpipe's was 1.19e-3 off the formula
for some codes (0.3 of a code step), where `GL_RGBA8` with `TRC_SRGB` is
the gfx's float math (the transfers within 7.5e-7, [Pixel accuracy:
video](#pixel-accuracy-video)). Prefer RGBA8 and an encoding when a
renderer can write codes.

Not built: a D3D11 texture made by the gfx for a renderer on another API
on Windows. ANGLE gives no D3D11 resource for a GL texture it made, so
the gfx would have to make the texture on `yscr_native()`'s device and
share it by an NT handle (with a keyed mutex), then import it. The host can
do this itself and import the texture with `YGFX_IMPORT_D3D11` and
`rows`.

## Groups

A group is one level of transform, composed on the CPU in
`ygfx__frame_px()`: S = group place point + (x, y) + R(group ori) *
scale * (P - group anchor point), with P the member's anchor in the group's
box. Scale multiplies what is in units (positions, sizes, sigma, shape
parameters, dot positions; sf is divided by it). It does not multiply what
is in px: `edge_width`, `stroke`, `dot_size` and `check`. A px value sets
the stimulus's spatial-frequency content at the panel, so a zoom must not
change it. Pixi's `container.scale` zooms everything. The test draws each
member in a group and the same stimulus placed alone from the composed
values: the largest difference is 6.0e-8 of full scale on every renderer.

## Render targets

A target pass splits the scene pass: the frame's commands are recorded in
segments, played in call order, each with its own frame block (17 fixed
slots: the scene and 16 passes). Nothing is allocated per pass. A target
holds scene-space linear values; the CLUT and dither run once, in the
output stage, which the test checks code for code against direct drawing.
A target is drawn with its rows top first, so it reads back and samples
with no flip; its local y axis keeps its sign in GL's axes.

OVER accumulates alpha: (ONE, ONE_MINUS_SRC_ALPHA) for color and for
alpha, because a target drawn as a premultiplied image needs the coverage
it accumulated. The scene's alpha is never read. The test draws the same
frame through the built-in backend and through a copy that puts a blend
that keeps the destination's alpha back after each apply: the scene's rgb
and the output codes are bit-identical. The control shows that the copy
took effect: in a target cleared to alpha 0, the two blends give a
different alpha at every texel drawn.

A pass into a target first unbinds that target's texture from every
texture unit, through the cached bindings, so it costs nothing when none
matches. WebGL refuses a draw whose program has a sampler on a unit that
holds the bound framebuffer's texture (`GL_INVALID_OPERATION: Feedback
loop formed between Framebuffer and active Texture`), whether or not the
shader reads the sampler; GL ES calls it undefined only when the texture
is sampled, so ANGLE and Mesa draw. The scene target's texture stays
bound after the output stage samples it, so without the unbind the
gallery's pages in Chrome lost their draws. The native tests cannot see
the fault, because no GL ES driver refuses the draw.

### Setup passes

`ygfx_begin_setup()` and `ygfx_end_setup()` run target passes outside a
screen frame, so a page of text, artwork or a blur layer is rendered at
setup instead of in an ITI frame. A pair of calls, not a flag on
`ygfx_begin()`: the pair needs no `yscr_frame` and cannot be confused
with a frame's `end()`.

- `begin_setup()` makes the GL context current (as `yscr_begin()` would),
  then runs `begin()`'s bookkeeping with a frame of time 0 and index 0;
  the frame block is written as in a frame, so a pass sees the same
  uniforms layout.
- Inside: target passes (16, not nested: the frame's rules and code),
  draws into them, `ygfx_blur_apply()`.
- Refused (`YGFX_ERR_ORDER`): a draw into the scene, `ygfx_end()`,
  `ygfx_begin()`, a second `begin_setup()`, `begin_setup()` inside a
  frame, `end_setup()` without one.
- `end_setup()` is `end()` without the scene's segments, the output stage,
  the present, the frame count and the clipped event (the clipped count
  still adds to `ygfx_clipped()`). It uploads the uniforms into the next
  ring slot, as a frame does; a ring slot is rewritten in full by every
  frame, so the next frame cannot see it. Nothing is allocated.

The gallery's page 7 renders its cached page and its glow layer in setup
passes.

## The GL epoch

`ygfx__sync()` runs on entry to every function that issues GL, when
ysp/screen.h defines `YSCR_HAS_GL_EPOCH`. When `yscr_gl_epoch()` has
moved (a present callback ran), it drops the GL state cache. When
`yscr_gl_generation()` has moved, the context is new: the call returns
`YGFX_ERR_LOST` and the handle closes without deleting anything,
because the old names could name the new context's objects. The test
installs a present callback that unbinds the program, the vertex array,
the uniform ranges and the textures and disables blending: the next frame
is the reference, code for code. The control makes the same changes with
no epoch: 901 output values differ.

## The vector program

### One vector program, always compiled

The vector kinds, compounds, effects, dashes, trim and paint share one
built-in program. A stimulus's uniform block is 16 vec4 (256 bytes), and
the bound range is 4096 bytes. So the blocks after a stimulus's own block
can hold its data (polygon vertices, path points, primitives, effects,
paint stops and matrices, up to 247 vec4) at no compile cost: the shader
reads them with the same index arithmetic. A stimulus that uses such
"extension blocks" draws alone, as one instance; one that fits its block
batches. `desc.max_draws` counts blocks. There is no
`desc.vector` flag: the program compiles at every open, which the open
time pays for.

The block: vec4 0 the placement; 1 (half extents, px per unit, quad
margin); 2 (opacity, gate, offset, band center); 3 (rgb, band half width);
4 (dash, gap, dash offset, length); 5 (kind, profile, edge width, flags);
6 (trim start, trim end, cap, primitive count); 7 (second point's offset,
compound onion, point count); 8 (effect and paint offsets, path half
width); from 9 the data. A primitive is 4 vec4. Flags: DASH, TRIM, SMOOTH,
S (arc length needed), PAINT, FX, RBLUR.

Each function returns the distance, its gradient and the arc length s
together. The gradient serves the smooth operations' normalization and
the effects' offsets; s serves dashes and trim. The CPU has the same
functions in double (`ygfx__vfield()`), which the test compares and
`ygfx_hit()` uses.

Other choices of the vector program: smooth operations are
gradient-normalized only; there is no CSG stack; the ellipse's iteration
count follows its aspect ratio; one shadow offset; a stimulus with
extension blocks does not batch; the Gaussian reach is 5 SD; ADD's gamut
check is the one the basic kinds use.

### Compile time and GPU time on ANGLE's D3D11 path

A first vector program took 6 s to open and 4.5 ms of GPU for a
full-screen RRECT. What was found, by compiling variants in a harness
(`vharness.c`: compile time and GPU time of one GLSL file):

- **Loops that the compiler cannot bound are kept; loops it can bound are
  unrolled.** A field loop over a constant 56 primitives became 56 copies.
  The loop bounds come from the frame block (`ysp_axes.y` = 16,
  `.z` = 3), which the compiler cannot see as constants.
- **A nested loop makes FXC flatten.** An inner loop over a path's two
  points made both compile and GPU time about 8 times worse. The field is
  one flat loop (`for t < n * npts`).
- **The quadratic Bezier's closed form** (a cubic solve and Newton steps)
  was the largest single cost. QBEZIER is drawn as a polyline of chords
  from the CPU, within 0.005 px of the curve, not exact to 4e-5 px.
- **ANGLE compiles programs in parallel** when the program statuses are
  read only after every link has started. A probe with four programs went
  from 7.3 s to 3.0 s. The backend has deferred `pipeline_make` and a
  `pipeline_finish` that reads the status; `ygfx_open()` starts every
  built-in program, then finishes each.
- A trick that turned branches into 0-or-1 loops (`YSP_IF`) made the
  compile slower and was removed.

### Trigonometry precision

D3D's `sin` and `cos` are coarse, and `atan` on D3D and SwiftShader is not
exact. So:

- the CPU computes every angle's sine and cosine (arc ends, pie edges, the
  star's sector) and puts them in the block;
- the star and the regular polygon fold a point into their sector by a
  power of a unit complex number, not by a `sin` and `cos` per pixel. A
  point that a coarse `atan` puts in the next sector is reflected back
  across the tip line. Removing that reflection passes on llvmpipe and
  SwiftShader but fails on both D3D11 renderers (a star's soft error
  7.3e-5 against a 5e-5 tolerance; 3.5e-5 against brute force where the
  guarded form gives 4.3e-6);
- an arc's s is measured from the middle of its sweep
  (`clamp(sw / 2 + atan(pv, pu), 0, sw)`), so the `atan` branch cut is
  outside the arc. From the arc's start, SwiftShader put s off by the full
  sweep at angle 0.

### Polyline interiors

A polyline as a union of boxes and join polygons is the Euclidean distance
outside, but inside it is only a bound near each inner corner. For the
Bezier's chords, that bound was 1.1 px off. With ROUND joins the field is
the distance to the center line, minus the half width, which is exact; a
BUTT or SQUARE end adds the half strip past the last segment. The chords
then measure 0.0050 px from the curve. MITER and BEVEL keep the box form:
a bound inside near each turn.

### The quadratic smooth minimum, normalized

A raw smooth union has a gradient below 1 in the blend, so its soft edge
is up to 2.2 times wider there (0.19 to 0.20 of the step at a settled
neck, from the design's CPU numbers). After a smooth operation the field
is divided by its gradient's length: 0.015 at a settled neck. Where two
parts first connect, the field has a saddle with a zero gradient and no
first-order fix: 0.122 measured. A non-smooth fold of exact fields has a
unit gradient already, so the test cannot see the division there.

### Exactness as measured

Against references that share none of the header's arithmetic (brute-force
distance to a dense boundary sample, a supersampled blur, the erf
product). Deviation in units of the edge's step; Gaussian edge.

| Shape or operation | Distance | Measured | Predicted |
|---|---|---|---|
| RRECT, ARC, PIE, CAPSULE, NGON, STAR, POLYGON fillets, ELLIPSE 2:1 and 9:1 | exact | 4.9e-6 (float) | float only |
| QBEZIER | chords, 0.0050 px | 1.3e-3 | |
| UNION, reflex 90 degree crease (an L of two rects) | a bound inside | 0.0822 | 0.0830 |
| MITER corner, outside | a bound | 0.0800 | 0.0830 |
| SMOOTH_UNION normalized, settled neck | first order | 0.0150 | 0.012 to 0.015 |
| SMOOTH_UNION normalized, at the moment of connection | first order | 0.1220 | 0.12 to 0.15 |
| F(d) against the blur, 90 degree vertex | | 0.2500 | 0.25 |
| F(d) against the blur, disc of R = 5 SD, 20 SD | | 0.0406, 0.0100 | 0.0406, 0.0100 |
| drop shadow (F of the moved field) against the blur, at a corner | | 0.2484 | 0.25 |
| EXACT_BLUR | exact | 1.7e-7 | 0 |

Not measured separately: INTERSECT and SUBTRACT outside a convex crease,
XOR, POLYLINE MITER and BEVEL inside a turn (each a bound, about 0.083 at
90 degrees by the same geometry as the union's crease).

### ELLIPSE's perimeter

ELLIPSE's pack computes its quarter perimeter (for dashes, trim and snap)
as E(e) by the arithmetic-geometric mean, pi / (2 M(a, b)) (a^2 - sum
2^(n-1) c_n^2), which converges quadratically: five steps reach double
precision up to 20:1. A 1024-point Gauss-Legendre quadrature with a
`sin`, a `cos` and a `sqrt` per point cost 23 us a draw (MSVC) to 36 us
(gcc -O2); the mean costs 0.02 us a call, so the value needs no cache.

| Check | Result |
|---|---|
| against a 2-million-panel Simpson rule in long double, aspects 1 to 20, scales 0.5 to 1000 | within 8.8e-16 (relative); the quadrature 6.0e-15 |
| the float the pack stores, against the quadrature's, the same 40 cases | equal in all 40 |
| the test's check, against a 20000-panel Simpson rule in double | 7.6e-15 (tolerance 1e-12) |
| every value of the full test (kinds, truth, dashes on ELLIPSE) | equal to the quadrature's |
| 1000 ELLIPSE packs (gcc -O2, the guard, three rounds) | quadrature 35.6 to 38.1 ms; mean 0.053 to 0.071 ms |

### Paths

**A repeated point.** The pack skips a point equal to the one before it
(compared in px, after the scale): a pen at rest repeats its sample, and a
segment of zero length has no direction for the MITER and BEVEL joins and
the BUTT and SQUARE ends. A path whose points are all one is refused ("a
path with no length"), as a Bezier with no length is.

- QBEZIER's chords: with the end points equal and an odd chord count, the
  two chords about t = 0.5 meet at one point, a chord of zero length. The
  same skip removes it.
- POLYGON refuses a repeated vertex: VERTEX paint ties a color to each
  vertex number, and a skip would move the colors.
- Curve sets (text, ysp/outline.h): a curve of zero length gives no
  crossing in the winding count (`ygfx__cset_cross()`: its three control
  values lie on one side of the ray), so they need no skip.

**The quad on the path's box.** The pack moves the packed frame's origin
to the center of the path's box: the points, and a LINEAR, RADIAL or
ANGULAR paint's points, are packed from there, and the placement (block
vec4 0) moves there along the stimulus's turned axes
(`ygfx__place_at()`). The quad, the draw order's box (`ygfx__cmd_box()`)
and `ygfx_bounds()` are then the path's box; `ygfx_hit()` moves its point
into the packed frame. A quad symmetric about the stimulus center would
pay for the empty mirror half of a path off to one side, as
`trial_copying`'s ink chunks are ([Paths on their own
box](#paths-on-their-own-box)). The vector program's text does not depend
on it. An element template keeps its origin: an element's center comes
from the template's anchor (block 1 of the range), which does not carry
the offset. A template's data must fit its block (3 points), so this
costs little.

### Trim

Without `YGFX_STIM_TRIM`, a trim of (0, 0) is the whole path, as (0, 1)
is. With the flag (`ygfx_shape_desc.trim_set`, or the enum row
`trim_set`), only (0, 1) and wider is the whole path, and (0, 0) is a trim
of zero length at the start, so a bound `trim_end` channel can start at
0. A trim of zero length draws nothing with BUTT and the cap's dot or
square with ROUND or SQUARE. The task examples asked for it
([examples_findings.md](examples_findings.md) F17; `trial_copying`).

A flag, not a new field, so `ygfx_stim` keeps its layout. `trim_set` in
`ygfx_shape_desc` sits in the padding after `dash_snap`, so the desc's
size and its other offsets stay (GCC 12.2, x86-64). With the flag, a
shape with no length (CROSS, a mask, a compound) and the default trim
(0, 0) is refused, as any trim on it is: set the flag only with a trim.

### Choices of the vector program

- QBEZIER is chords within 0.005 px (compile time).
- The vector program misses four of its cost bars ([The vector
  program: cost](#the-vector-program-cost)).
- Dash ends with ROUND caps use the capsule distance across s and the
  boundary; on curves this is the design's "(1 + a / R) stretch".
- Dashes and trim on CROSS, masks and compounds are refused (no length).
- MITER and BEVEL in the vector program are on POLYLINE only; MITER on
  RECT, CROSS and POLYGON is the shape program's.
- CAPSULE's w is the full length, ends included (it fits its box).
- POLYLINE and QBEZIER take their width in shape_p[0], in units.
- A glyph record has no w, h: the run's scale and the atlas rectangle
  give the box.
- Trim and dash offset compare within tolerance, not bit for bit (s is a
  float that the offset changes).
- A USER stimulus with a MASK_TEX aperture loses p[28..31] to the mask's
  rectangle.

### Scope

The vector program stays inside rig_spec 4.3's "no vector drawing
library": closed-form distance functions, a bounded fold (56 primitives),
bounded paths (224 points). No SVG, no fill rules, no general path
rasterizer. Artwork goes through the pack tool, also as MSDF.

## Kind-specialized vector programs

### The idea

The vector program is one program for every kind, compound, dash, paint
and effect. FXC inlines every kind's function at the call site in the
fold loop, so each pixel pays for code that its stimulus cannot reach. A
specialized program is the same text with defines that remove that code.
It computes the same values for its case, so its pixels are equal to the
generic program's pixels.

The defines:

| Define | Effect | Default (generic) |
|---|---|---|
| `YSP_VK` | the kinds in `ysp_prim_()`, bit k for kind k | all |
| `YSP_ONE` | one kind: no kind test | 0 |
| `YSP_V1` | one primitive: no fold loop and no operations | not set |
| `YSP_WS` | the arc length as a constant (0 or 1), not from the flags | not set |
| `YSP_ALONG` | dashes and trim | 1 |
| `YSP_PAINT` | paint | 1 |
| `YSP_FX` | effects | 1 |

A tier is a set of these defines. PLAIN is one primitive with no dashes,
trim, paint or effects. ALONG is one primitive with dashes or trim, and
no paint or effects. FOLD is a compound of one kind with no paint.

The program cache needs no change: its key hashes the full program text,
and the defines are in the text. Each specialized program has its own
entry.

### Program switches and the area rule

A program switch through ANGLE costs CPU time. When kinds split across
programs, the batches split too. On the laptop, an extra program switch, with the draw that it
splits off a batch, costs 7 to 24 us of CPU; GPU time breaks even at
128 x 128 px stimuli and wins at 256 x 256 px
([Program switches: cost](#program-switches-cost)).

So the rule: a draw takes a specialized program only when its quad
covers 65536 px or more (256 x 256). A smaller stimulus keeps the
generic program and batches, so the 1000-stimulus scenes of
[Program switches: cost](#program-switches-cost) keep one program. An element array (instances) always keeps the
generic program: its instanced program comes from the generic one.

Per frame, the extra switches are at most one into each specialized
program per run of large stimuli of that case. A typical trial screen
with a few large shapes adds 0 to 3 switches.

## Defaults that draw nothing

No constructor makes a nonempty stimulus that draws nothing by a zero
default or a zero field:

| Constructor | Zero default or field | Result |
|---|---|---|
| dots | aperture 0 = RECT, w 0 | no aperture (the manual's default); an explicit RECT or CIRCLE of no area, or dot_size 0 with dots, refused |
| dots, glyph runs | count 0 | legal, draws nothing, returns OK |
| shape POLYGON | w, h 0 with vertices | the box is the vertices' own (they are from its center) |
| shape CIRCLE, RECT, CROSS, LINE, ANNULUS; grating, noise, user | w (or LINE's width, CROSS's arm, ANNULUS's ring) 0 | refused with a message naming the field |
| image | w, h 0 with no gfx to take the texels' size from | refused |
| gabor | sigma 0 | refused with a message |
| vector kinds, compounds, paths | w, h, widths 0 | refused |
| instances | a refused `ygfx_instances()` | draws nothing |

Every `return 0` in the packing names its reason in `ygfx_error()` (a
missing texture, buffer or pipeline; a src rectangle outside its texture;
a mask's format or aspect; MITER where it does not apply).

Other parts of the same API:

- The range rule holds on DIST atlases with `texture_desc.sdf_range`
  (twice the padding); only the outer reach is checked (inside, a DIST
  atlas holds true distances). A glyph run or a src rectangle on a DIST
  atlas with no range is refused. A whole-texture DIST mask without a
  range is not checked.
- `first` on the glyph and dot descs draws a run from any record of a
  shared buffer, bit-equal to a buffer of its own.
- `shape_p[4]` on the grating, noise and user descs sets an aperture's
  parameters at construction, bit-equal to setting them by hand.

## The program cache

### What ANGLE does with a binary

A probe on the Docker ANGLE build found one binary format on each
renderer. A binary with one byte flipped still linked, and half a binary
under a valid header ended the process
([Program binaries on ANGLE](#program-binaries-on-angle)).

GL_RENDERER carries the adapter and the driver version ("Direct3D11
vs_5_0 ps_5_0, D3D11-32.0.101.7088"), GL_VERSION the ANGLE build and git
hash. ANGLE does not check what it is given, so an entry carries its own
check, and the driver sees no byte that has not matched it.

EGL_ANDROID_blob_cache exists too. It was not used: ysp/screen.h owns the
EGL display, the blob cache is set once per display, and its corruption
handling is ANGLE's. `glGetProgramBinary` is core GL ES 3.0 and keeps the
key, the check and the fallback in this header.

### The entry and the key

The key is FNV-1a 64 of the vendor, renderer, version and GLSL strings,
the binary format, and the vertex and fragment text. The 48-byte header
holds the key, a second hash of the same material (a multiply-xorshift
hash), the material's length, the binary's format and size, and FNV-1a 64
of the binary. A load is used only when every field matches. A forced
collision (a test seam sets every key to 0) shows the second hash at work:
each program finds another program's entry, rejects it, compiles, and the
frame is bit-identical.

A cold open, a warm one, a flipped byte in each payload, another driver
identity and a binary of another ANGLE build under a valid header all draw
the same frame bit for bit; the damaged and foreign entries are rejected
and compiled. The whole GL suite runs with an in-memory cache, so every
pixel check also runs on loaded binaries. `PROGRAM_BINARY_RETRIEVABLE_HINT`
is set only when a cache is given.

### The default folder

The header reads and writes no file unless the caller gives a cache.
`ygfx_default_cache_dir()` gives the folder to use, and the examples use
it. It is a one-line wrapper of ysp/rt.h's `yrt_user_dir(YRT_DIR_CACHE,
"progcache", ...)`, so a rig profile (`YRT_DIR_CONFIG`) and the program
cache follow one set of rules:

| Platform | Folder | Read with |
|---|---|---|
| Windows | `%LOCALAPPDATA%\ysp\progcache` | `GetEnvironmentVariableW`, converted to UTF-8 |
| Linux | `$XDG_CACHE_HOME/ysp/progcache`, else `$HOME/.cache/ysp/progcache` | `getenv` |
| macOS | `$HOME/Library/Caches/ysp/progcache` | `getenv` |

The function makes no folder: the file cache makes it at the first store.
`GetEnvironmentVariableW` and not `SHGetKnownFolderPath`, because the
second needs shell32 and ole32 at link time; the variable is set for each
interactive user. A relative value is refused (the XDG specification says
to ignore one).

### Why there is no fallback

The function fails, and the caller uses no cache, when the variable is
missing, the path does not fit, on the web, and on POSIX when a part of
the path that exists can be written by all users or belongs to another
user (root excepted). It never falls back to `/tmp` or another shared
folder. The entry hash finds damage, not attack: it is not keyed, so
anyone who can write the folder can put an entry there with a correct
hash, and the GL driver parses that binary inside the experiment's
process. The owner check also refuses a folder that another user made
under `/tmp` before the first run.

### The describe line

`ygfx_describe()` names the folder of a `ygfx_file_cache` and gives hits
and misses:

```
... origin top, program cache C:\Users\me\AppData\Local\ysp\progcache: 14 hit / 0 miss (0 rejected)
```

It says `(caller)` for a cache of the caller's own and `off` for none. When
the backend has no program binaries (the null backend of `--sim`, WebGL),
`(unused: no binary format)` follows the folder. A rejected entry is also
a miss. The counts are those of the open; `ygfx_program_stats()` gives
the later builds too.

`gfx_bench`, `gfx_gallery`, `gfx_text`, `gfx_layout`, `gfx_hello`,
`gfx_trial`, `gfx_load`, `gfx_rdk` and `gfx_rdk_bench` use the default
folder when `--cache` is not given, and `--no-cache` turns the cache off.
Each prints the describe line. A run with `--sim` says `(unused: no binary
format)`.

## Opening

### The open in two calls

`ygfx_open_start()` does the first half of `ygfx_open()`: the desc's
checks, the backend, the buffers and textures, and every built-in program
submitted with `pipeline_src.deferred`. `ygfx_open()` on the started
handle does the rest: `pipeline_finish` on each program (the link status),
the cache's stores and the open record. Called from ysp/screen.h's
`desc.on_context`, the 14 programs compile on ANGLE's threads while
`yscr_open()` settles (docs/screen.md, "Compiles during settling", for
the hook and its measurements).

- The start copies the desc. `ygfx_open()` on a started handle uses the
  copy and may get NULL, so a hook may pass a desc on its stack. What the
  desc points to (the cache, the calibration, the ring) must live until
  `ygfx_open()` returns.
- Between the two calls the handle is not open: `ygfx_is_open()` is false
  and every call but `ygfx_open()` and `ygfx_close()` returns
  `YGFX_ERR_CLOSED`. No program has a link status yet, so a draw then
  would use programs nobody checked.
- The start submits only on a backend that reports
  `caps.parallel_compile`; the GL backend reports it when the context
  lists `GL_KHR_parallel_shader_compile` (ANGLE on D3D11 hardware and
  WARP, Mesa llvmpipe: all have it). Without it, `glLinkProgram()` may
  compile at once, and a 2 s compile in the hook would hold the warm-up
  and settling; the start then makes nothing and `ygfx_open()` does the
  whole open after settling. The describe line ends with
  `open_start=parallel` or
  `open_start=serial(no GL_KHR_parallel_shader_compile)`; a blocking open
  adds nothing.
- Program binaries from the cache load in the start too (16 to 40 ms for
  14 on the Iris Xe; ANGLE reports the link status of a binary at once),
  so with a warm cache `ygfx_open()` has nothing left to do.
- A start whose screen then fails to open (strict settling) leaves GL
  objects in a context that is gone. `ygfx_close()` checks the screen:
  when it is closed or its GL generation moved, it frees the memory and
  deletes nothing. `ygfx_open()` on such a handle fails with "the screen
  closed after ygfx_open_start()".
- `ygfx_program_stats().open_ns` is the two calls' time together, not the
  settling between them.
- `caps.parallel_compile` is the last field of `ygfx_backend_caps`. A
  backend that does not set it gets the blocking open.

### Priming

`ygfx_prime()` draws once with every program the gfx has made so far: the
10 built-in programs, the 3 specialized vector programs, the instanced,
video, text and blur programs made so far, the caller's pipelines and the
output stage. Each draw is a quad of zero size (the stimulus block is
zeros), so no fragment runs and nothing is shown. Then it reads one pixel,
which waits for the GPU.

It moves 2.5 to 12.9 ms per program out of the first trials ([What the
first use costs](#what-the-first-use-costs)): ANGLE makes a program's D3D
shader objects at its first draw, from a cache entry too. The frame
budget is 16.7 ms, and the first frame of a trial is the one a task
cannot afford to lose. A first frame after a long setup is ysp/screen.h's
matter: docs/screen.md, "The first frame after a gap".

### What the text's first frame costs

The text program is made at the first `ygfx_cset_make()`, and ANGLE makes
its D3D shader objects at its first draw. So `ygfx_text_make()` calls
`ygfx_prime()` when its set made a program. It compares the program counts
of `ygfx_program_stats()` before and after, so a second text, which makes
no program, does not prime.

On the laptop, the prime moved the first frame's CPU time from 10.1 to
11.0 ms to 0.76 to 1.30 ms, and added the draw of every program made so
far to the make ([The text's first frame](#the-texts-first-frame)).

### Limits read at open

The open reads `GL_MAX_UNIFORM_BLOCK_SIZE` with `glGetInteger64v` (GL ES
3.0 core) and clamps it to `INT32_MAX`; it needs only 64 KiB. The value is
64-bit: Firefox's WebGL2 reports 2^31, which Emscripten's
`glGetIntegerv` stores in 32 bits as `INT32_MIN`, so a 32-bit read
refused the open ("uniform buffer alignment 4 or size -2147483648 not
supported"). A native driver clamps the value; Emscripten does not. No
test reproduces Firefox's value: the tests run on a real GL, which reports
64 KiB or more and fits in 32 bits.

### Costs read the real clock

On ysp/rt.h's virtual clock `yrt_now_ns()` stands still between waits,
so the program cache's open and store times and a text's build time would
read 0 in a `--sim` run. They are costs, so they read `yrt_real_ns()`,
the real counter on either clock. `gfx_text --sim` prints a real build time
([Text build time on the simulated clock](#text-build-time-on-the-simulated-clock)). Shader time stays on `yrt_now_ns()`: it is a
stimulus time.

## Calls for a trial

Three calls that every trial example had written out (docs/response.md,
"The first trial (v0.4.0)", has the decisions and the line counts):

- `ygfx_open_screen()`: OPEN START's hook, `ygfx_open()` and
  `ygfx_prime()` in one call. The trial examples in `examples/response/`
  (not `trial_two_keyboards.c`) open this way, so they get the
  overlapped compile.
- `ygfx_show_until_key()`: an instruction or break screen. It is a frame
  loop in the header because an instruction screen is not timed and every
  program wrote the same loop; a timed screen stays in the program's loop.
- `ygfx_text_make()`, with `ysp/outline.h` included first: text from a
  font file by its advances, wrapped at spaces and centered. Not shaping:
  `pack/layout` (Skribidi) does that, and it is not a header. The call is
  in this header, behind the include of `ysp/outline.h`, because
  `ysp/outline.h` is pure computation and this header builds on
  `ysp/screen.h` and `ysp/color.h` only.

### Font paths

`ygfx_text_make()` does not open a font path that does not fit its 511
bytes (`YGFX_ERR_IO`, "no font file opened"): a path cut by `snprintf()`
would open another file, its first 511 bytes. The error message lists the
paths tried in 400 bytes; `ygfx__tried_add()` appends to the list by
length and `memcpy()`, and a path that does not fit is cut and ends in
"...". gcc sees the lengths, so `-Wformat-truncation` (at -O1, -Os and
-Og) has nothing to warn about, with no pragma. CI's `gcc-O1` entry
(`linux-extra`) builds the tree at -O1, where the warning showed.

## Video

### What ANGLE imports

A probe on the Iris Xe: an NV12 texture on ANGLE's D3D11
device, imported plane by plane with `eglCreateImageKHR(EGL_D3D11_TEXTURE_ANGLE,
{EGL_D3D11_TEXTURE_PLANE_ANGLE, p})` and `glEGLImageTargetTexture2DOES`:
plane 0 an R8 texture, plane 1 RG8, read back exactly; slice 1 of a
2-slice array made with D3D11_BIND_DECODER through
EGL_D3D11_TEXTURE_ARRAY_SLICE_ANGLE, exactly. RGBA8 and BGRA8 textures
import with no attributes. The imported textures cannot be rendered to
(the framebuffer is incomplete); ysp_gfx only samples them.

### The conversion

Y' at the image point; chroma at the stated siting in its own plane
(texel-edge coordinates c = L / 2, plus 0.25 across for LEFT, both ways
for TOP_LEFT), bilinear by four texelFetch clamped to the plane, or
replicated; the matrix and range from constants the CPU puts in the
block; R'G'B' clamped; the transfer; the primaries' 3x3. At 1:1 the
weights are ysp/video.h's sixteenths: CENTER takes 9/16, 3/16, 3/16, 1/16;
LEFT takes the co-sited sample whole and the mean of two between them.

TRC_DEVICE: at open (and at each `ygfx_set_lut()`) a 256 x 3 table holds,
per gun, the linear value the CLUT maps to each code k / 255, inverted on
the CPU. The output stage then writes code k back: all 256 codes through
a nominal calibration's CLUT came out as they went in.

The video program is compiled the first time an encoded texture is made
or imported, so an open without video compiles nothing more.

Chroma costs 8 `texelFetch` a pixel for NV12 and 16 for I420 (the hand
bilinear, kept for exactness), and DEVICE 3 more. The fetches are not the
cost: the sampler's own bilinear (one `textureLod` a plane at 1:1) was no
faster ([Video: cost](#video-cost)). Seven vec4 constants read per
fragment from the dynamically indexed uniform array were. They come from
the vertex shader as flat inputs, and the hand bilinear is the only path,
with its float weights at every scale.

### Shared D3D11 textures

The shared-handle cases are ysp/video.h's SHARED path: the producer
writes on its own device's immediate context; ANGLE's device opens the
texture by its handle; the consumer acquires key 1 before `ygfx_end()`
and releases key 0 after the frame. The test cannot show what happens
without the keyed mutex: the producer's write finishes long before ANGLE
samples. The order above is the documented contract, not a measured need.

## Instances

### Elements and the template

A template stimulus (one uniform block) and an array of 32-byte
`ygfx_inst` records, all float so `ygfx_bind.field` binds any of them,
drawn in one instanced draw. draw() copies the records into the frame's
element staging; end() uploads them in one call into one of three element
buffers (the ring of the uniform blocks) and draws with two vec4
attributes, the glyph runs' layout. The template's block is followed by
two more: the anchor in the pass's GL px and the center's offset from it,
px per unit, the field mask, and the palette.

The vertex shader computes each element's center and axes and hands the
fragment shader flat replacements for the placement, look, color or dir
and misc. A built-in body sees the template's frame at p / k (k the
element's scale) and every distance is multiplied by k: a uniform scale is
exact for any SDF, and what is in px (edge width, stroke, offset) is added
after, so it does not scale. A user body sees its own px and ysp_size
scaled, as a group of that scale gives it.

D3D's `sin` and `cos` are coarse ([Trigonometry
precision](#trigonometry-precision)), so an element's angle comes from
a polynomial in degrees: the turn reduced to a quarter, then degree-9 and
degree-8 Taylor terms. Run in float on the CPU, as the shader runs it,
from -720 to 720 degrees in steps of 0.001 degree: within 4.3e-7 of
double.

The palette holds 16 entries. A template has no extension blocks; USER
is a template too, and the user's shader sees the same local coordinates
whether drawn as an element or alone.

### Timeline bindings and the hit test

A template field moves every element (a `ygfx_bind` on the instanced
stimulus, which holds the template's fields); `ygfx_bind.field =
&items[k].gate` moves one element, with no binding kind of its own.
`ygfx_hit_index()` builds element i as its own stimulus (the template in
a one-point group at the element's anchor, scaled and turned there) and
runs the existing hit test on it, from the highest index down, skipping
gate 0: the topmost element under a pixel, by the same field the GPU
draws.

## The draw order

### What interleaving cost

On the laptop, 1000 stimuli of four kinds in turn took 5.52 ms of GPU
and 2.24 ms of CPU in call order, against 0.47 ms and 0.12 ms grouped by
kind ([The draw order: interleaved kinds](#the-draw-order-interleaved-kinds)).

So batching by call order gave interleaved kinds about one draw each, and
about 5 us of GPU a draw through ANGLE's D3D11 backend.

### The rule

In end(), within each pass, a draw joins the latest earlier batch of its
kind (the same program, textures and blend, room for one more) when its
bounds meet none of the batches between. The commands and their blocks
are then written in the new order to a second staging, the members of a
batch next to each other, and the two are swapped; nothing is allocated
in the frame. The bounds: the draw's own quad, center +- (half size +
margin) along its turned axes, plus 1 px; every fragment a draw writes is
in its quad (soft edges, strokes, offsets and effects grow the margin).
Instanced draws, dot fields and glyph runs place their pieces anywhere:
their bounds are the whole pass, so nothing passes them. A draw looks
back at most 64 batches.

Two draws with disjoint bounds write no common pixel, and blending reads
only the pixel it writes, so their order cannot change a value, for any
blend: ADD (the gabors) moves too, and the result is bit-identical. Target
passes
keep their order: each is its own segment. A group needs no barrier: it
is composed into each draw's block on the CPU and sets no GL state.

## Color: what ysp/color.h does

The calibration (`ycol_cal`, the .yspcal bytes), its calls, the cone
table and PAINT's and VIDEO's color math are ysp/color.h's; docs/color.md
has the design and the stages. ysp/gfx.h keeps the CLUT and transfer
textures, the output stage, dithering, every shader, the per-draw gamut
check and `ygfx_clipped()`. A calibration that is not sealed is refused at
open (ysp/color.h's context checks the CRC); derive() and save() seal it.

OKLAB works on absolute XYZ, the black included: the shader adds the
row's w for OKLAB as for DKL_POLAR. A black without light changes no
pixel.

The CPU form of OKLAB back to RGB (the clip sampling of a gradient) keeps
Ottosson's printed 10-digit inverse of M2, as the shader does; ysp/color.h
inverts M2 exactly, 2.4e-7 away in linear RGB.

## Curve sets

A curve set is one font or one artwork set in the form of Lengyel's Slug
algorithm (JCGT 6(2), 2017): quadratic Bezier curves and bands. ysp/gfx.h
draws it; the pack tool's outline builder writes it. This header implements
the algorithm from the paper. No code comes from the reference shaders.

### Curve sets: the format

The format's version is 1. This section is the contract between the
outline builder and ysp/gfx.h. `ygfx_cset_check()` checks a set against
it on the CPU, without GL.

**Two arrays.** A set is two flat arrays:

- `texels`: `n_texels` texels of four little-endian IEEE f32 values each.
- `words`: `n_words` little-endian uint32 values. `n_words` is a multiple
  of 4.

ysp_gfx uploads them as one RGBA32F and one RGBA32UI texture. The texture
layout is not part of the format. The pack stores the two arrays as they
are.

**Coordinates.** Glyph coordinates are in em units (font units divided by
unitsPerEm). Artwork coordinates are in the artwork's own units. y points
down. The origin is the glyph's origin, the pen position on the baseline,
so an ascender has negative y. A curve run's `size` converts set units to gfx
units.

**Words 0 to 7, the set header.**

| Word | Value |
|---|---|
| 0 | `0x43505359` ("YSPC" as little-endian bytes) |
| 1 | the format version, 1 |
| 2 | G, the number of glyph table entries, below 2^24 |
| 3 to 7 | 0 (reserved) |

**Words 8 to 8 + G - 1, the glyph table.** `words[8 + g]` is the word offset
of glyph g's record, or 0 when the set does not hold glyph g. A curve run item
that names an absent glyph draws nothing.

**A glyph record** starts at a word offset `o` that is a multiple of 4 and
is past the table:

| Word | Value |
|---|---|
| o to o + 3 | the bbox x0, y0, x1, y1 as f32 bits; it contains every control point of the glyph's listed curves |
| o + 4 | `nh | (nv << 16)`: the horizontal and vertical band counts; both 0 means an empty glyph |
| o + 5 | flags: bit 0 even-odd fill (else nonzero), bit 1 backward lists, bit 2 resolved (below); the other bits 0 |
| o + 6 | first: the glyph's first curve texel |
| o + 7 | n: the number of the glyph's texels, `first` to `first + n - 1` |
| o + 8 on | band descriptors, 4 words each: the nh horizontal bands, then the nv vertical bands |

A non-empty glyph has `x1 > x0`, `y1 > y0`, `nh >= 1` and `nv >= 1`. A band
descriptor is `(fwd_offset, fwd_count, bwd_offset, bwd_count)`. Each offset
is the absolute word index of a list of `count` words. Without flag bit 1,
`bwd_offset` and `bwd_count` are 0. A list can start at any word, and two
bands can share a list.

**A list entry** is a curve reference: the index `r` of the curve's first
texel, with `first <= r` and `r + 2 <= first + n`.

**Curves.** Curve r has the control points `p0 = (T[r].x, T[r].y)`,
`p1 = (T[r].z, T[r].w)` and `p2 = (T[r + 1].x, T[r + 1].y)`. A contour of k
curves takes k + 1 consecutive texels, because curve j + 1 starts at the
texel that holds curve j's p2. The last texel of a contour holds the
contour's start point again (bit for bit) in x, y, and 0 in z, w. Contours
must be closed. There is no contour table: bands list curves.

- A line is a quadratic with `p1 = p0`, bit for bit. This is exact in f32,
  and the shader needs no special case for it.
- All values are f32. An f16 curve texture failed for Arabic, Devanagari
  and CFF glyphs (docs/text_probe.md).

**Bands.** Horizontal band k of a glyph, k = 0 to nh - 1, covers y from
`lo_k = y0 + k h` to `hi_k = lo_k + h`, with `h = (y1 - y0) / nh`, in double.
A curve is in band k when its y range meets `[lo_k - h / 256, hi_k + h / 256]`.
Use the range of the three control points, or the curve's exact y extent.
The margin of h / 256 covers the shader's f32 rounding when it selects a
band. Vertical bands are the same with x and y interchanged.

**Sort order.** The shader stops at the first curve that cannot cross its
ray, so the order is part of the format:

- a horizontal band's forward list: descending `max(p0.x, p1.x, p2.x)`;
- a vertical band's forward list: descending `max(p0.y, p1.y, p2.y)`;
- backward lists: ascending `min` of the same coordinates;
- ties: any order.

**Fill rules.** Nonzero or even-odd, per glyph (flag bit 0). Contour
direction matters for nonzero only, as in SVG. ygfx_cset_winding()
counts +1 inside a contour that turns clockwise on the screen.

**Resolved glyphs.** Flag bit 2 states that the glyph's contours do not
overlap and that its winding is 0 or 1 everywhere (+1 inside a contour
that turns clockwise on the screen). The outline builder sets it after it
resolves overlaps. The shader can then use a method that is exact only on
such glyphs. `ygfx_cset_check()` accepts the bit and does not verify it,
because that needs a sweep of every glyph. A bit set on a glyph that is
not resolved gives wrong coverage near the overlaps. It cannot make the
shader read outside the textures or stop.
A set without bit 2 draws every glyph with the rays.

**Glyphs added at run time.** The builder appends the glyph's texels and
words, then sets its table entry. `ygfx_cset_add()` uploads what is new.
The textures get their size at `ygfx_cset_make()` from `cap_texels` and
`cap_words`.

**What the check refuses.** `ygfx_cset_check()` returns
`YGFX_ERR_FORMAT`, with a message that names the glyph and the word, when:

- the magic, the version or a reserved word is wrong;
- the table does not fit in the words, or G is 2^24 or more;
- a texel is not finite;
- a record offset is not a multiple of 4, is not past the table, or does
  not fit in the words;
- the bbox is not finite or not ordered, or the curves pass it;
- reserved flag bits are set, or only one band count is 0;
- the texel range does not fit in the texels;
- a descriptor or a list does not fit in the words, or a backward list has
  no flag;
- a reference is outside its glyph's texels;
- a list is not sorted.

The check does not find contours that are not closed. It takes one pass over
both arrays.

**Test vector.** A square from 0 to 1 em with a square hole from 0.25 to
0.75 em, nonzero, 2 x 2 bands. The outer contour turns clockwise on the
screen, the hole the other way. Texels (x, y, z, w):

```
0: 0 0 0 0           1: 1 0 1 0           2: 1 1 1 1
3: 0 1 0 1           4: 0 0 0 0           5: 0.25 0.25 0.25 0.25
6: 0.25 0.75 0.25 0.75                    7: 0.75 0.75 0.75 0.75
8: 0.75 0.25 0.75 0.25                    9: 0.25 0.25 0 0
```

Words (60):

```
0x43505359 1 1 0 0 0 0 0 12 0 0 0
0 0 0x3f800000 0x3f800000 0x00020002 0 0 10
36 6 0 0  42 6 0 0  48 6 0 0  54 6 0 0
0 1 7 8 5 3   1 2 6 7 5 3   2 3 5 6 8 0   1 2 6 7 8 0
```

`tests/adapt/gfx_test.c` builds this set with the test builder
(`tests/adapt/gfx_cset_build.h`) and compares every word.

## Curve runs

### Curve runs: what the shader does

One program, made at the first curve set. The vertex shader reads the
glyph's record from the word texture, builds the item's map from em to
the pass's GL px (the run's placement, the item's ori and scale about the
glyph box's center), and emits the turned glyph box grown by 0.75 px (half
a pixel's diagonal, rounded up). The fragment shader computes the pixel's
em point from `gl_FragCoord` through that map's inverse, relative to the
glyph box's center (so a glyph far from the origin keeps every bit near
the pixel), and then one of two methods:

- **Exact area (V3).** When the glyph is resolved (flag bit 2) and the map
  is axis-aligned (no turn, or quarter turns), the pixel is a rectangle in
  em. Its coverage is the area of glyph intersect pixel over the pixel's
  area: by Green's theorem the sum over curves of the integral of
  clamp(x, 0, W) d clamp(y, 0, H) in pixel-corner coordinates. Only curves
  in the bands the pixel's rows meet count, each band integrating its own
  part of the rows. A curve right of the pixel adds W times its clamped
  rise (no root); one left of it nothing (the early exit); one over the
  pixel is cut where it turns in x or y, and on each monotone piece the
  part inside the rows splits into left (nothing), middle (two Gauss
  points, exact for the cubic integrand) and right (W times the rise).
  With backward lists the integral of clamp(x) - W counts the curves left
  of the pixel instead: a closed contour's rise sums to 0.
- **Rays (V1, after Lengyel).** Two rays from the pixel center along em +x
  and +y through their bands. The paper's rule finds the crossings: the
  signs of the three control values give which roots lie on the curve
  (above: v > 0, so an endpoint on the ray counts once), and the roots come
  from the form without cancellation (q / a and c / q). A row where both
  endpoints are on one side and the control point on the other has two
  roots, or none when the discriminant is negative (see [Two-root
  rows](#two-root-rows)). A crossing within 1 px adds the exact box coverage of the
  half-plane bounded by the curve's tangent there (the CDF of the pixel
  square's projection on the normal, a trapezoid), so a straight edge at
  any angle is exact; farther ones add a step. Each ray's weight is the
  largest `cos x (1 - |d| / half-support)` of its crossings, where cos is
  between the ray and the edge's normal: a ray counts most where it
  crosses an edge steeply, and a weight falls to 0 where the coverage
  saturates. The fill rule maps each ray's fractional winding, and the two
  mix by weight; below a total weight of 1/64 the mix fades to their mean,
  where both rays see the same integer winding.

The two rays run as one function called twice. In one loop, so that
ANGLE's D3D11 compiler would inline the body once, they were 33 % slower
on the Iris Xe (10.2 against 6.9 ms on a 12 px page).

### Two-root rows

In a row where both endpoints of a curve lie on one side of the ray and
the control point on the other, the curve can turn back before it
reaches the ray. Then the discriminant is negative. Clamping it to 0 gives
one double root in the paper's form, (b +- sqrt D) / a, but two
different roots in the form without cancellation (q / a and c / q), and
their crossings do not cancel. So a two-root row with a negative
discriminant has no crossing, in the shader, the CPU winding and the
test's CPU form. Fonts whose curves have their extrema at on-curve points
(TrueType's recommendation) rarely meet this; CFF conversions and artwork
do. The test circle is turned by 22.5 degrees, so that its curves have
extrema inside them, and test points lie on every endpoint row.

### The probe's 0.49 difference between renderers

The probe saw Slug differ between the Iris Xe and the software renderers
by up to 0.49 on 20 to 50 pixels per turned condition. This implementation
does not: the Iris Xe, WARP and SwiftShader agree within 6.5e-5 on all
1.5 million compared pixels but one. To find the cause, the test ran the
paper's ramp in three forms:

| em point | window | Iris Xe against WARP | Iris Xe against SwiftShader |
|---|---|---|---|
| interpolated from the vertices | `fwidth` | max 3.4e-3, 99 pixels above 1e-3 | max 0.478, 26156 pixels above 1e-3 |
| from `gl_FragCoord` | `fwidth` | max 1.2e-4 | max 5.9e-3, 1731 pixels |
| interpolated | exact (from the map) | max 3.4e-3, 99 pixels | max 0.478, 25959 pixels |
| from `gl_FragCoord` | exact | max 1.6e-5 | max 1.6e-5 |

The cause is the interpolated em coordinate: each rasterizer snaps the
vertices and interpolates differently, as for local coordinates ([Local
coordinates come from gl_FragCoord](#local-coordinates-come-from-gl_fragcoord)). The weights' floor of 1/65536 was not the cause: the
continuous combination gave the same differences. ysp_gfx computes em from
`gl_FragCoord` through the item's exact map and takes the window from the
map.

The one pixel left (0.087 on SwiftShader, both methods' rays): its ray
passes a glyph's corner within rounding, so it takes the corner's jump on
one renderer and not on the other. The test allows 3 such pixels.

### The rays alone, on a program of their own

`crun_desc.rays` draws a run by the rays even where the exact area applies.
A flag in the one program saved too little: on the laptop's 12 px page,
6.0 ms against 7.5 ms for the exact area, and 5.3 ms for a program
compiled without it ([Curve runs: the rays alone](#curve-runs-the-rays-alone)).

The exact area's registers stay reserved in a program that has it, so
`.rays` takes a second program, made at the first `ygfx_crun()` with
`.rays` (about 150 ms on ANGLE's D3D11; the program cache keeps it). It
draws the same bits as the program the test compiles without the exact
area.

Which to pick: the exact area wherever text is read or measured. `.rays`
saves 2.2 ms (29 %) on a 12 px page, at the rays' error everywhere: a mean
edge error of 0.029, 0.019, 0.009 and 0.004 at 8, 12, 24 and 48 px per em,
and up to 0.56 at corners, against 1.8e-5.

The exact area doubles the text program: it compiles in 430 to 450 ms on
ANGLE's D3D11, about 155 ms without the exact area. The program cache
covers warm opens.

### The rays program for turned runs

The `.rays` program draws the same bits as the exact-area program
wherever the exact area does not apply, so gfx picks it by itself for
such runs. The rule, at draw:

- the run is aliased; or
- the run has no `YGFX_I_ORI`, and its turn (with its group's) is 0.01
  degrees or more from a quarter turn; or
- the run has `YGFX_I_ORI`, its items on the CPU, and every item's turn
  plus the run's is 0.01 degrees or more from a quarter turn.

The shader takes the exact area only within about 6e-5 degrees of a quarter
turn (its test is 1e-6, relative), so the margin of 0.01 degrees keeps
every item that could take it on the exact-area program. Items in a buffer
are on the GPU only, so a buffer run with `YGFX_I_ORI` stays there. The
rays program is made at `ygfx_crun()` for runs that are turned, aliased,
grouped, have `YGFX_I_ORI` or ask for `.rays`; a run made before it
exists stays on the exact-area program, which draws the same bits. The
check costs one `fmod` per item, in the loop that already validates each
item's glyph.

### Batched runs

A curve run without `YGFX_I_COLOR` is one block. Blocks 2 and 3 hold the
palette only, so a run without one does not need them, and the default
`max_draws` holds 1024 such runs a frame. As a draw of its own, each run
cost the submission of one instanced draw, with its own block range and
item offset, and 500 one-word texts a frame missed frames ([Text runs
batched](#text-runs-batched)).

- Runs drawn one after another in a pass share one instanced draw, up to
  16 (`ygfx__text_batch()` in `ygfx_end()`), when each is one block and
  they have the same program, set, blend and aliased flag, and their
  items follow each other in one buffer. Items copied at each draw always
  do; runs from one buffer do when their ranges meet. A run's item count
  is in its block (vec4 4, w). The vertex stage finds an instance's run
  as the first whose count the instance index does not reach, at most 16
  reads of the stim block. The fragment stage reads the set's texture
  width, the cap, e and the aliased flag from the first block, which is
  why those must agree.
- The aliased flag is compared because two `.rays` runs, one aliased,
  take the same program.
- The reorder does not move a run (an instanced draw's bounds are the
  whole pass).
- Not done: runs with a palette (3 blocks) stay a draw each; a text with
  a colored span has one.

### Static text in a target

A reading page is static: draw it once into a target, then composite it
at 1:1 on whole px. The composite is exact (`texelFetch`, times 1). The
run in the target is exact too, because the text program works in px with
y down: the pack writes the run's placement in y-down px (block slots 24
to 27), the vertex shader builds the glyph in them and flips only the
scene's quad, and the fragment shader turns `gl_FragCoord` into y-down px
exactly (H - y at a pixel center). A target pass and the scene then
compute every bit alike. A target pass has rows top first, so em points
from a mirrored `gl_FragCoord` would round differently in f32.

Over gray an RGBA16F target has rounded alpha before the blend; the scene's
own draw blends with f32 alpha. Use an RGBA32F target (36.9 MB at 1920 x
1200, against 18.4 MB) when the page lies over a non-black field and the
values must match the drawn run.

Fill the target in a setup pass ([Setup passes](#setup-passes)) or in a
frame: `begin_target` is refused outside a frame and outside a setup
pass.

## Paint records

Color emoji from COLR fonts ([emoji_colr_survey.md](emoji_colr_survey.md),
"Decisions"). The layout library flattens each color glyph into layers
([layout.md](layout.md#color-glyphs)); the pack stores them
([pack.md](pack.md#18-color-glyphs-tool-v0110-2026-11-18)); this header
draws them. The manual is the header's PAINT RECORDS.

### How paint records fit

| Question | Choice | Why |
|---|---|---|
| A layer | An item of a curve run: glyph the layer's outline, `color` the texel index of its paint record (`YGFX_I_PAINT`) | A color glyph is a stack of glyphs of the font's set; a run already stacks its items in order and batches. No new stimulus kind, no new item layout, no new binding table |
| Where paints live | Texels of the run's own set that no glyph references | The curve set format allows them (a glyph's lists reference its own texels only), so the format stays version 1, the set keeps one RGBA32F and one RGBA32UI texture, the program one more read of the sampler it has, and the backend interface does not change. `ygfx_cset_add()` uploads new records as it uploads new curves |
| The program | A third text program, made at the first `YGFX_I_PAINT` run and primed with the others | A per-fragment branch in a shared program cost 13 to 14 % (the row turn, [Images with rows bottom first](#images-with-rows-bottom-first)), and the exact area's registers stay reserved ([The rays alone, on a program of their own](#the-rays-alone-on-a-program-of-their-own)). The monochrome programs' text does not contain the paint code, so their compiled code, their cache entries and their cost do not depend on it |
| The record's form | Header (kind, stops), the parameters, offsets four to a texel, colors | A solid is 2 texels; a linear gradient with n stops 2 + ceil(n / 4) + n; a radial 3 + ceil(n / 4) + n. The vertex stage reads the header and parameters once per item and hands them on as three flat vec4s; the fragment stage reads the stops |
| A gradient's space | The pixel's em point, the one coverage computes | Transforms are baked into the outline, and each gradient carries its own 2x3 map from that point, so an elliptical radial (a radial under a non-similarity) costs nothing more, and the paint moves, turns and scales with its item |
| Radial gradients | Start radius 0, the end circle the unit circle about the start point, t >= 0 with abs(q - t d) = t | The survey's radials: concentric with start radius 0, and 15 of Noto's two-point with the focal point inside; one form for both, with a root that does not cancel. Other radials are refused by the pack tool |
| Blending | OVER, premultiplied, linear light, stops mixed premultiplied | As every color stimulus; COLR asks for premultiplied interpolation. A browser blends sRGB-encoded values, so translucent layers and antialiased edges between layers differ from Chrome's rendering of the same emoji; opaque interiors do not |
| Robustness | The vertex stage draws nothing for a record not wholly in the set (B7.x holds the set's texel count), of a kind it does not know, or of 0 or more than 16 stops; an index that is not an integer is no record | A pack is untrusted input: no texel past the set is read |
| Refused on a paint run | `YGFX_I_COLOR` (the same field), `.rays`, `.aliased` | A turned paint run stays on the paint program, whose rays branch is the rays program's code: a turned solid paint equals the monochrome run bit for bit |

### Exactness of paint records

- Coverage is CURVE RUNS': a solid paint against a monochrome run of the
  same color, at a fraction of a pixel and turned by 17 degrees: 0 of
  512,000 scene values differ (Mesa llvmpipe, RGBA32F scene).
- Records, stops and t are f32. A gradient's error against its record
  evaluated in double, at every pixel center inside a 128 px square
  (linear with 3 stops and alpha; concentric radial; two-point radial with
  4 stops and a hard edge): max 4.7e-7 of full scale on Mesa llvmpipe.
  Against the exact gradient (the two-point record's parameters rounded
  from double): max 5.9e-7. Not measured on a GPU: the test reads an
  RGBA32F scene on llvmpipe only.
- Records out of the set, of an unknown kind, of 17 stops, without room
  for their stops, or at a fraction of a texel draw nothing (checked).

## Noise

### The noise hash

NOISE, the noise dither and the Gaussian table's index all draw from one
integer hash. The candidates were measured on a single hash, on the 2D
constructions the stimuli use, and on the GPU: XQO (skeeto/hash-prospector
issue 23, Unlicense), the best-known `lowbias32` constants (issue 19),
triple32 and pcg_hash (Jarzynski and Olano 2020), with pcg_hash nested for
2D as `hash(x ^ hash(y ^ hash(seed)))`. The construction was the weak part.

#### Candidates

| Name | Source | Operations |
|---|---|---|
| pcg_hash | Jarzynski and Olano 2020 | 2 multiplies, a data-dependent shift |
| XQO | hash-prospector issue 23 | 2 multiplies (one a square), 3 shifts |
| triple32 | hash-prospector README (Chris Wellons, public domain) | 3 multiplies, 4 shifts |
| lowbias32 | hash-prospector README, the first constants `[16 7feb352d 15 846ca68b 16]` | 2 multiplies, 3 shifts |
| lowbias32, best | issue 19, comment 1120105785 (TheIronBorn, 2022-05-07): `[16 21f0aaad 15 735a2d97 15]`, bias 0.10704, the best in the thread (the `d35a2d97` and `f35a2d97` variants score 0.1133 and 0.1073) | 2 multiplies, 3 shifts |

Excluded: the CRC32C-based functions of January 2026 in issue 19 (bias
0.021 to 0.051). They need a hardware CRC32 instruction; GLSL ES 3.0 has
none, and a software CRC would cost more than these hashes and complicate
the CPU twin.

#### A single hash: avalanche

Reynolds' method over all 2^32 inputs: for each input bit and output bit,
the count of inputs where flipping the input bit flips the output bit,
against 2^31 (WSL, gcc -O3, 8 threads, 2 minutes a hash).

| Hash | Linf | RMS |
|---|---|---|
| pcg_hash | 331871348 | 16645540.6 |
| XQO | 836260 | 121867.6 |
| triple32 | 167788 | 44857.9 |
| lowbias32 (first constants) | 2023972 | 372660.5 |
| lowbias32 (best constants) | 1211488 | 229873.3 |

The pcg_hash, XQO and triple32 rows reproduce the numbers quoted in issue
23 exactly. pcg_hash's worst bit pair flips 15 % away from even. Over all
2^32 inputs the sampling floor of the RMS is about 2^15 (32768): triple32
sits near it. Issue 19's scores (0.107 for the best lowbias32) are
hash-prospector's own bias estimate, which was not recomputed here; by the
exhaustive counts the best lowbias32 lies between XQO and the first
lowbias32.

#### The constructions, as streams

PractRand 0.96 (CC0; built and run locally in WSL, not in the
repository), `RNG_test stdin32 -tlfail`, to 16 GB or the first FAIL. The
streams are what a stimulus draws:

- frames: the 32-bit key of every check of a 1920 x 1200 field, row by
  row, frame after frame with the seed 0, 1, 2, ... (a new noise frame
  each trial);
- seeds: for each check in turn, its key under 256 consecutive seeds (one
  check's values across trials);
- dither: the dither's key of every pixel, frame after frame (the frame
  index changes, the seed is 99);
- counter: the hash of 0, 1, 2, ... (the hash alone).

The constructions: the nest, `hash(cx ^ hash(cy ^ hash(seed)))`;
"lin1" and "lin2", `hash(cx A + cy B + seed C)` with odd constants, one or
two rounds; "xor-mul", `hash(cx A ^ cy B ^ hash(seed))`; and "index",
the header's: `k = hash(seed)`, `m = hash(k ^ 0x9E3779B9)`,
`hash((cx + (cy << 16)) (k | 1) ^ m)`.

| Hash | Counter | Nest: frames, seeds, dither | lin1 | lin2 | xor-mul: frames, seeds, dither | Index: frames, seeds, dither |
|---|---|---|---|---|---|---|
| pcg_hash | 128 MB (Gap-16) | 256 MB (BDayS), 16 GB, 512 MB (BDayS) | 128 MB (Gap-16) | 1 GB (FPF, too even) | 16 GB, 1 GB (BDayS), 16 GB | 16 GB, 16 GB, 16 GB: no failure |
| XQO | 1 GB (FPF, too even) | 256 MB, 16 GB, 512 MB | 1 GB (FPF) | 1 GB (FPF) | 8 GB, 1 GB, 8 GB | 16 GB, 16 GB, 16 GB: no failure |
| triple32 | 1 GB (FPF, too even) | 256 MB, 16 GB, 512 MB | 1 GB (FPF) | 1 GB (FPF) | 16 GB, 1 GB, 8 GB | 16 GB, 16 GB, 16 GB: no failure |
| lowbias32, first | 256 MB (Gap-16, BRank) | 64 MB, 1 GB, 256 MB | 1 GB (FPF) | 1 GB (FPF) | not run | not run |
| lowbias32, best | 256 MB (Gap-16, BRank) | 256 MB, 256 MB, 256 MB | 1 GB (FPF) | 1 GB (FPF) | 8 GB, 1 GB, 8 GB | not run (out: the counter) |

Lengths are where the first FAIL came (16 GB: none). The "FPF, too even"
failures at 1 GB are a bijection's: distinct inputs through a permutation
never repeat, and at 2^28 words the missing birthday repeats show. They
say nothing about the hash; the constructions whose inputs can repeat do
not show them. Both lowbias32 variants fail a plain counter at 256 MB
(Gap-16, BRank), despite their low avalanche bias: bryc's point in issue
19, that the best single score need not combine best, holds here.

#### The weak part was the nesting

Every hash failed the nest at 256 MB in the frames stream (BDayS, too many
repeats). The cause is the construction: row cy of a frame is
`hash(cx ^ K)` with `K = hash(cy ^ hash(seed))`. Two rows whose K agree
above bit 10 hold the same 2048 values, in another order (cx XOR the two
keys' difference). With 1200 rows that happens in a frame with
probability 1 - exp(-1200^2 / 2 / 2^21) = 29 %. Counted over 10000 seeds:

| Hash | Frames with two rows that are copies | The same, a frame or the pair of consecutive frames |
|---|---|---|
| pcg_hash | 28.3 % | 73.7 % |
| triple32 | 29.2 % | 74.5 % |

A copy XORs the column index by a number below 2048: by 1, it swaps
neighbors. The dither's nest has the same flaw.

xor-mul removes the row copies, but `cx A ^ cy B` is not injective: 896
pixel pairs of a 1920 x 1200 field share it and so are equal in every
frame (a random 32-bit key gives 618 equal pairs per frame, each pair
different every frame), and two frames whose seed keys differ by `cx A ^
cx' A` share a whole column. The seeds stream fails at 1 GB for every hash.

The index construction is injective over any 65536 x 65536 window (the
index cx + 65536 cy), and the seed enters as an odd multiplier and an
offset, so no two seeds' frames are shifts or copies of each other. It
passes every stream to 16 GB, with each of the three hashes, pcg_hash
included.

#### Spatial checks

Over 64 frames of 1920 x 1200 (uniform values; expected 0 within 1 /
sqrt(n) = 8.2e-5 for the lags, 1.4e-3 across seeds):

| Hash, construction | x lag 1 | y lag 1 | diagonal | consecutive seeds |
|---|---|---|---|---|
| pcg_hash, nest | -7.8e-5 | -7.3e-5 | +1.0e-4 | -1.2e-4 |
| pcg_hash, index | -1.8e-5 | +2.4e-4 | -1.0e-5 | -2.5e-3 |
| XQO, index | +2.2e-5 | +2.6e-5 | -5.7e-6 | +2.2e-3 |
| triple32, index (the header's) | -6.5e-5 | +9.4e-5 | +8.2e-5 | -1.4e-5 |

The 2D power spectrum of 1024 x 1024 fields, 8 seeds averaged, white
normalized to 1: the largest deviation of a radial bin (32 bins; the
expected scatter of one bin is 0.0126), the mean of the axis rows, the
largest single frequency (of 2^20; for an average of 8 periodograms about
3.5 is expected):

| Hash, construction | largest bin deviation | axes | largest frequency |
|---|---|---|---|
| pcg_hash, nest | 0.010 | 0.971 | 3.85 |
| pcg_hash, lin1 | 0.043 | 1.005 | 16.9 (a spike: the lattice of the linear form) |
| pcg_hash, index | 0.007 | 0.976 | 3.62 |
| XQO, index | 0.015 | 1.011 | 3.72 |
| triple32, index (the header's) | 0.010 | 0.991 | 3.48 |

All flat but pcg_hash under lin1. Only pcg_hash under the index shows a
lag above 3 SD (y, +2.4e-4); triple32 shows none.

#### GPU cost

On the Iris Xe, full-screen NOISE at 1 px checks took 0.39 to 0.54 ms
over an empty frame with UNIFORM, and the noise dither frame 0.64 to
0.83 ms, for every hash and construction
([Noise: the hashes' GPU cost](#noise-the-hashes-gpu-cost)).

No hash or construction is distinguishable from another through the
spread: the fragment cost is not the hash's arithmetic on this GPU. The
index form computes its two seed keys per fragment (they are uniform; a
compiler may hoist them).

#### The decision

The construction is the index form: it is the only one that passes every
stream, and it costs the same. The hash is triple32: with the index form
all three pass, so the single hash decides, and triple32 has the lowest
avalanche bias (Linf 5 times XQO's, 2000 times pcg_hash's) and passes a
counter to the bijection limit, where pcg_hash fails at 128 MB. XQO was as
good on every stimulus test; triple32 wins on the single hash alone.

The hash sets every NOISE pattern, the noise dither's pattern,
`ygfx_noise_gauss()`'s values (the same construction) and a user shader's
`ysp_hash()`; `ygfx_hash2()` and the shaders' `ysp_hash2()` expose it.
`ygfx_noise_value()` and the GPU agree at every check on the three
renderers. The test pins digests (uniform `5f8bf9f7`, Gaussian draws
`30886f1e`; the Gaussian table `19ac94b1` does not depend on the hash);
all five builds give them. The noise dither's mean check has a tolerance
of 4 SD (0.01 of a code over 32768 draws): this pattern reads -0.0029.

### Gaussian noise

NOISE takes `dist = YGFX_GAUSSIAN`. The GPU computes no transcendental:
the check's hash (the same as UNIFORM's) picks, by its top 16 bits, one of
65536 equally likely values, a table made on the CPU at open:

- the standard normal's quantiles at the centers of 65536 equal-probability
  bins, Phi^-1((i + 0.5) / 65536), by Acklam's rational approximation
  (relative error under 1.15e-9);
- scaled in double so that the 65536 values have variance 1, then rounded
  to float; the upper half is the lower half negated, bit for bit, so the
  mean is 0;
- a 256 x 256 R32F texture (256 KB); 0.3 ms to build (gcc -O2).

`ygfx_noise_value(..., YGFX_GAUSSIAN)` reads the same table: the CPU
twin is exact. What is not exact is the table's relation to the true
normal: the quantiles are within 1.15e-9 of Phi^-1 before rounding, and
the distribution is discrete (65536 levels) and ends at 4.33 SD (P(|z| >
4.33) = 1.5e-5 for the true normal). A C library whose `log` differs in
the last bit could change a table entry; the test pins the table's hash
(MinGW gcc C99 and C11, g++, MSVC C and C++, glibc in WSL and emcc all give
`19ac94b1`).

| Check | Result |
|---|---|
| the table against quantiles found by bisection on `erfc` (the test's own, scaled the same way) | 6.0e-8 (relative; float rounding) |
| order, symmetry, variance | strictly increasing, symmetric bit for bit, 1.000000000 |
| 10^6 checks: mean, SD, beyond 3 SD | -0.0002, 0.9987, 0.00262 (normal: 0.00270) |
| Kolmogorov-Smirnov against Phi, 10^6 checks | D = 0.00095 (1 % critical value 0.00163) |
| GPU against `ygfx_noise_value()`, every check, Iris Xe, WARP, SwiftShader | 0 wrong |

contrast is the noise's SD. A Gaussian field leaves the gamut where
contrast times the value passes the background's room; the per-draw
gamut check counts those draws. `ygfx_noise_gauss()` (CPU only,
Box-Muller) stays, and is not what NOISE draws.

### Gradient noise (SIMPLEX)

NOISE takes `dist = YGFX_SIMPLEX`: 3D simplex noise summed over octaves
(fBm), with the feature scale in units (px or deg), octaves, lacunarity,
gain, a seed, and a third coordinate z to bind for evolution. Simplex
noise's patent (US 6867776) expired in 2022.

#### The lattice and the keys

- The lattice: Perlin's simplex in 3D (skew 1/3, unskew 1/6, four
  corners, radial falloff (0.6 - d^2)^4, the sum times 32).
- Gradients: the 12 cube edges in 16 slots, picked by a corner's key's top
  4 bits.
- Keys: the index construction ([The noise hash](#the-noise-hash)). A z
  layer gets `k = hash(cz ^ S)`,
  `m = hash(k ^ 0x9E3779B9)`; a corner's key is
  `hash((cx + cy 2^16) (k | 1) ^ m)`; S is the seed's hash plus the octave.
  Two hashes per z layer (two layers a pixel) and one per corner.
- fBm: octave k has cells of scale / lacunarity^k and weight gain^k; the
  weights sum to 1.

#### Integer or float: the harness first

The same simplex as two user shaders, one in integers and one in f32,
was measured first
([Noise: integer or float simplex](#noise-integer-or-float-simplex)).

The integer form costs at most 1.37 times f32 per octave, under the bar
of 1.5, so the header has it, with an exact CPU twin.

#### The integer form

Lattice coordinates are Q14 (1/16384 of a cell), from the pixel's index:
`((2 i + 1) r) >> 1` with r the octave's Q14 cells per px, an integer the
CPU computes (round(16384 lacunarity^k / scale px)). Every quantity is
unsigned with a bias of 2^28 (so floor division and shifts are those of
non-negative numbers), and every product stays below 2^31. The falloff
runs in Q16 (t >> 12, then two squarings >> 16), the sum in Q30. An
octave's value in Q12 (`sum >> 13`, a floor) times its Q12 weight is
summed; the field is that sum over 2^24, exact in a float. z comes from
the CPU in Q14 (modulo 2^30) in two 16-bit halves, so it is exact in the
block's floats. The block: p[0..7] each octave's r, p[8..23] its z, p[24..31]
its weight, misc.w the octave count.

`ygfx_simplex_value(g, s, ix, iy)` runs the same integers on the CPU.

| Check | Iris Xe | WARP | SwiftShader |
|---|---|---|---|
| GPU against `ygfx_simplex_value()`: 6 fields, 227000 pixels (1 to 8 octaves; lacunarity 1, 1.7, 2, 3; gain 0.4 to 1; z 0, 3.37, -2.25; cells 2 to 200 px) | 0 wrong | 0 wrong | 0 wrong |
| a turned field (30 degrees, 3 octaves): largest value; mean | 0.853; 0.0061 | the same | the same |
| refusals (scale 0, 9 octaves, lacunarity 9, gain 1.5, a POLYGON aperture, a cell below 1/32 px) | 6 of 6 | 6 of 6 | 6 of 6 |

The integer form against the same noise in double (the same lattice,
keys and gradients, real arithmetic) at 262144 lattice points, one
octave: within 1.4e-3 of full scale. That is the CPU twin's distance from
an ideal f32/f64 simplex; the twin itself is exact. Q12 coordinates and a
Q12 falloff gave 2.2e-2 (the falloff's fourth power lost the most), Q12
coordinates with a Q16 falloff 2.4e-3.

#### What the field is

From `ygfx_simplex_value()`, 1024 x 1024 fields, cell 32 px, lacunarity
2, gain 0.5:

| Octaves | SD | min, max |
|---|---|---|
| 1 | 0.425 | -0.978, 0.978 |
| 2 | 0.317 | -0.947, 0.946 |
| 3 | 0.278 | -0.929, 0.913 |
| 4 | 0.261 | -0.868, 0.909 |
| 6 | 0.249 | -0.839, 0.862 |
| 8 | 0.246 | -0.826, 0.855 |

The mean is 0 within 1e-4. contrast scales the field: for an SD of c, set
contrast to c / SD.

Radial power spectrum, power per octave band of frequency (4 seeds; the
peak band = 1):

| Band, cycles/px (lattice 1/32 = 0.031) | 1 octave | 4 octaves |
|---|---|---|
| 0.002 to 0.004 | 0.013 | 0.013 |
| 0.004 to 0.008 | 0.054 | 0.052 |
| 0.008 to 0.016 | 0.276 | 0.267 |
| 0.016 to 0.031 | 1 | 1 |
| 0.031 to 0.063 | 0.732 | 0.929 |
| 0.063 to 0.125 | 0.0077 | 0.237 |
| 0.125 to 0.25 | 0.0022 | 0.059 |
| 0.25 to 0.5 | 0.0015 | 0.012 |

One octave peaks at 0.020 cycles/px (0.64 of the lattice frequency) and
spreads over about four octaves of frequency: gradient noise is not
band-limited, and the fBm sum widens it. A stimulus that needs a stated
band takes filtered noise or gratings.

Isotropy: the power of 12 angle sectors of the ring 0.5/32 to 2/32
cycles/px is 0.926 to 1.105 of their mean (4 octaves: 0.935 to 1.091);
the axes 1.05, the diagonals 1.02. The cube-edge gradients make the field
slightly anisotropic, as 3D simplex noise with these gradients is.

Correlation with distance (one octave, cell 32 px): 0.57 at 8 px, 0.02 at
16 px, 0 beyond, in x and y alike. With z (evolution): 0.98 at 0.05
cells, 0.92 at 0.1, 0.60 at 0.25, 0.07 at 0.5, 0 at 1.

## Capture

A trial can keep the frames it showed: every Nth frame, or the frames the
caller marks, as files or through a callback, each with its frame index
and flip record. The manual's CAPTURE section is the reference; this
section says why it has this form, and [Measurements](#measurements) says
what it costs.

### Capture's design

- **The copy is the output stage's codes.** `ygfx_end()` reads the
  rectangle of framebuffer 0 after the output stage and before the
  present, so the copy is what the CLUT and dither made, and the same
  bytes as `ygfx_read_output()` (tested bit for bit). The screen's patch
  and codes, which `yscr_flip()` draws later, are not in it.
- **No wait on the frame thread.** `glReadPixels` into a bound pixel pack
  buffer returns before the copy, and a fence (`glFenceSync`) marks its
  end. A later `ygfx_end()` polls the fence with a zero timeout and no
  flush (the present flushes), then maps the buffer
  (`glMapBufferRange`). Both are GL ES 3.0 core; WebGL 2 has the fence but
  not the map, so the five calls load apart from the required table and
  capture answers `YGFX_ERR_NOT_IMPLEMENTED` without them.
- **The map is the cost.** On ANGLE's D3D11 backend the map is where the
  pixels come to the CPU: 2.6 ms mean, 5.1 ms p99 for 1920 x 1200 on the
  frame thread (below). The copy's call and the fence cost nothing
  measurable. So `ygfx_end()` maps at most one buffer per frame, the
  oldest; after a stall the backlog spreads over the next frames instead
  of one frame paying for all. `desc.manual` maps nothing in a frame:
  the copies wait in their buffers until `ygfx_capture_pump()` between
  trials.
- **The writer reads the mapped buffer.** The buffer stays mapped until
  the writer is done with it, so the frame thread copies no pixels
  itself. The writer is ysp/rt.h's pump at below normal priority: it
  must never take a core from the frame loop, and a pump already gives a
  ring that copies nothing, a lock-free done counter for the frame thread
  to poll, and a drain at stop. Its ring holds every slot, so a submit
  cannot fail.
- **Drop, never block.** A buffer is busy from its copy until the writer
  is done. A chosen frame with no free buffer is not copied: it counts in
  `stats.dropped` and pushes `YGFX_EV_CAPTURE_DROP` (the frame index), so
  the data file says which frames are missing.
- **The flip record.** A record comes with the `yscr_begin()` after its
  flip, in `yscr_frame.done`; `ygfx_begin()` matches it to a buffer by
  frame index. A copy waits for its record up to 30 frames before it goes
  to the writer, so the file's comment carries the onset. A frame filled
  by hand (`done` is NULL) and a headless gfx get no record and do not
  wait; `ygfx_capture_stop()` writes what is left without one
  (`stats.no_record`).
- **Rows.** GL reads bottom first unless the swap path turned the rows
  (DXGI_FLIP and COMPOSITION, "The row order of the back buffer"). The
  writer and the callback get the top row and a signed stride, so nothing
  turns the rows in memory.
- **No allocation in the frame.** `ygfx_capture_start()` allocates the
  state and makes the buffers; the frame work moves pointers and calls GL.
  The writer opens files on its own thread.
- **Threads.** With `YRT_NO_THREADS` there is no pump, so capture is
  always manual there, as ysp/device.h's manual mode is its threadless
  form. A wasm build without `-pthread` has the pump's code but cannot
  start it: start then fails and says so, and `desc.manual` works.
- **The backend.** Version 4 and later carry `capture_make`, `_read`,
  `_poll`, `_unmap` and `_free`. `ygfx_open()` takes version 3 tables too
  and reads no capture call from them. The null backend keeps its buffers in
  memory (black frames), so capture runs on SIM, in CI and in the tests.
- **Names and messages.** `ygfx_capture_start()` and
  `ygfx_capture_stop()` begin and end an activity on an open gfx, so they
  are start and stop, not open and close (README.md, Conventions). Each
  capture call goes through the same message wrapper as the frame calls,
  so a failure always leaves `ygfx_error()`; `ygfx_image_write()` has no
  gfx and writes its message into the caller's `err` buffer. The frame's
  predicted onset is `ygfx_capture_frame.predicted_ns`. The writer thread
  is ysp/rt.h's pump, opened with `yrt_pump_open()` and closed (drained)
  with `yrt_pump_close()`.

### The file format

One writer, `ygfx_image_write()`, for capture and for the examples'
screenshots. It writes PPM (P6) only: a stored PNG measured slower (14.7
to 18.5 ms a 1920 x 1200 frame against 8.0 to 11.4 ms, [Measurements:
the file writer](#the-file-writer)), and every tool the files go to opens
PPM. The PNG's extra time was its two checksums (CRC-32 by slicing by 4,
and Adler-32) over 6.9 MB. No compression: include/ysp takes no new
dependency, and a deflate of its own was not built or timed. PPM keeps up
with every frame at 60 Hz on one writer.

The comment is the frame index, the predicted onset, the rectangle and the
record (onset, planned, target, residual, dropped, flags, path, tier), one
PPM `#` line for each line of it.

examples/outline/font.c keeps its own PGM writer: it includes only
ysp/outline.h, and `ygfx_image_write()` would pull in ysp/gfx.h and SDL.

## Errors: a message for every failure

The repository conventions (README.md, Conventions) hold for this
header:

- **Every failing call on a gfx writes `ygfx_error()`.** Each public call
  runs inside a wrapper: it hides the first byte of the message, runs the
  call, and keeps the message the call wrote, or writes "ysp_gfx: <call>:
  <code's text>", or puts the byte back after a success. Without it, a
  call that returned a bare code (`ygfx_draw()` outside `begin..end`, a
  full draw queue, `ygfx_begin_target()` out of turn, a bad texture id in
  an update) left an older failure's message, and a caller that printed
  it read the wrong reason. The makers of textures, targets, buffers,
  pipelines and curve sets do the same when they return a 0 id. The cost
  is one more call and two byte writes per call, also per `ygfx_draw()`;
  `snprintf()` runs only on failure. It measured under the run-to-run
  spread ([Errors: the message's cost](#errors-the-messages-cost)), so the
  hot calls keep the same wrapper as the others.
- **The const calls keep their codes.** `ygfx_describe()`,
  `ygfx_hit_index()` and `ygfx_simplex_value()` take a const gfx: they
  read it and return the code.
- **No time field.** The desc and the stimuli hold no time, by design
  (NOTHING READS A CLOCK): a frame gets its time from `yscr_frame`, in
  `int64_t` ns. `ygfx_programs.open_ns` and `store_ns` are `int64_t` ns.
  Rates (`sf`, the drift `tf_hz` in USAGE) are not times.

`ygfx_open_start()` is an open variant (README, Lifecycle verbs).

## Parameter tables

### The enum table

The experiment loader checks a stimulus's keys and the designer builds
its panels from the parameter tables ([rig_spec.md](rig_spec.md),
principle 8; gap G6 of [experiment_format.md](experiment_format.md)).
`ygfx_params()` lists the bindable floats. `ygfx_enum_params()` lists the
fields that are not floats (`shape`, `edge`, `aperture`, `place` and the
others) and their values, in the same row type, `ygfx_param`, whose last
field is `values`. The float tables have `values` NULL.

22 rows, indexed by `YGFX_E_*`:

| Rows | Type | Field |
|---|---|---|
| `place`, `anchor` | enum, `center=0` to `bottom_right=8` | `place`; `anchor` sets `ax` and `ay` |
| `shape` | enum, all 18 `ygfx_shape_kind` values | `shape`, SHAPE |
| `aperture` | enum, `rect=0` to `mask_tex=7` | `shape`, GRATING, NOISE, USER |
| `aperture` | enum, `rect=0,circle=1,no_aperture=6`, default `no_aperture` | `shape`, DOTS |
| `edge`, `stroke_align` | enum | `edge`, `stroke_align` |
| `join`, `cap`, `blend` | enum | SHAPE; `blend` also TEXT |
| `square`, `dist` | bool, enum | both `wave`: GRATING, NOISE |
| `octaves` | i32, 1 to 8 | `gn_octaves` |
| `dash_snap` | bool | `dash_snap` |
| `modulation`, `linear`, `add`, `premultiplied`, `coverage`, `aliased`, `rays` | bool | a `YGFX_STIM_*` flag: IMAGE, and TEXT for the last two |
| `trim_set` | bool | the `YGFX_STIM_TRIM` flag: SHAPE |

Names are the desc fields, so `aperture` and `square` are the keys a
definition writes, not the stimulus fields (`shape`, `wave`) that hold
them. `aperture` has two rows because a dot field takes three apertures
and has another default. No kind reads two rows of one name; a loader
looks a key up with the stimulus's kind.

`ygfx_enum_get()` and `ygfx_enum_set()` read and write a row on a
stimulus. The loader then needs no knowledge of the field widths, the
flag bits or the nine anchor points: it finds the row by name and kind,
the value by name in `values`, and calls `ygfx_enum_set()`, which refuses
a kind that the row does not take and a value that it does not list. The
`offset` of a flag row is that of `flags` and of `anchor` that of `ax`;
the doc names the flag.

Not in a table: the desc pointers (`fx`, `paint`, `prims`, `path`,
`palette`, `items`, `vertices`) and the enums of the structs they point to
(`ygfx_paint.kind` and `.space`, `ygfx_prim.shape` and `.op`). The
definition format (version 1) has no key for them.

### The desc table

`ygfx_desc_params()` (the gfx's own desc) returns `yscr_param`,
ysp/screen.h's row type, with `values` filled
([conventions.md](conventions.md), "Parameter tables"):

| Row | values |
|---|---|
| `units` | `px=0,deg=1,cm=2` |
| `dither` | `none=0,ordered=1,noise=2` |
| `output` | `out_8=0,out_10=1,out_mono_pp=2,out_color_pp=3` |
| `stereo` | `mono=0,side_by_side=1,row_interleaved=2,frame_sequential=3` |
| `cones` | `ss2=0,ss10=1` (ysp/color.h's `ycol_cones`) |

`output` and `stereo` list every value of the C enum and `max` is the
last one, although `ygfx_open()` refuses some of them; the doc says what
opens. The list follows the C enum, as `backend`'s in ysp/screen.h does.
`output`'s names keep `out_`: the enum's suffix after `OUT_` is `8` or
`10`, and a name never starts with a digit, so that a loader can tell a
name from a number.

## Sub-frames

The design is [dpx.md](dpx.md#sub-frames-in-yspgfxh). The manual is the
header's SUB-FRAMES and OUTPUT STAGE; the screen's side is
[screen.md](screen.md#sub-frames-v0210). No PROPixx was attached:
everything below ran on the Linux desktop's GPUs, and the light of a
sub-frame is not measured (see
[dpx.md](dpx.md#what-a-propixx-and-a-photodiode-must-measure)). How to tag
objects or regions at a frequency in sub-frames (each sub-frame's value
from its onset t_k) is in
[frequency_tagging_design.md](frequency_tagging_design.md#propixx-sub-frames);
the example `gfx_tagging` runs it
([how-to](frequency_tagging_design.md#24-run-the-example-c-today)).

### How sub-frames fit

| Question | Choice | Why |
|---|---|---|
| The layout | Plain data, `yscr_subframes` (ysp/screen.h): a rectangle, a channel, an onset and a length per sub-frame, with the period and the latency | gfx.h must not include ysp/dpx.h, and screen.h needs the same values for its records. `ygfx_subframes_quad()` carries a copy of ysp/dpx.h's QUAD table; `test_gfx` compares the two for 5 sizes and 6 periods, both modes |
| Where a sub-frame draws | Into the one scene, with a scissor on the rectangle and the rectangle's offset added to each stimulus's placement on the CPU | A viewport moves the vertices but not `gl_FragCoord`, and every stimulus program computes its local coordinates from `gl_FragCoord` and its center (Local coordinates come from gl_FragCoord). A viewport would put the offset into every program's text and cache entry; the CPU path is two adds a draw (`place_at`, the instanced and the text paths) and changes no program |
| QUAD12X channels | A color write mask (one of R, G, B) per sub-frame, with the scissor, through backend call `pass_region` (backend version 6) | The scene's alpha is never read, so it is not kept per channel. Blending reads the destination, and with the mask a one-channel sub-frame blends against its own channel only |
| Units | With a layout, desc.units' px per unit scales by the rectangle's width over the scene's (0.5), everywhere, setup passes too; PX stays scene px | The projector shows a quadrant on the whole screen: a degree on the screen is half as many scene px. A PX stimulus is in scene px, which the projector shows 2 x 2 |
| The output stage | Once per frame, after all sub-frames. The 8-bit program has no M16, C48 or QUAD12X NOISE code; those use a second program (`output_x`) | With the new branches in the one program, the empty frame on the RX 6600 went from GPU p50 0.13 to 0.19 ms to about 0.20 ms, p99 0.317 to 0.333 ms. A variant with the 8-bit program's text and the new code around it was back at the old numbers, so the text was the cause. With the second program, the 8-bit output costs what it did without sub-frames (p99 0.316 to 0.317 ms both) |
| NOISE at QUAD12X | The hash key takes the channel (dither code 3, a third key bit), only with one-channel sub-frames | The R, G and B sub-frames of a pixel are three images. One key for the three gives one offset to all three, so the noise is correlated across sub-frames. ORDERED keeps one pattern in all sub-frames, as the design says |
| The grey CLUT | `ygfx_set_lut_grey()`: one table to the three CLUT rows and the transfer table | At QUAD12X each channel is shown as grey light, so there is one transfer function, the grey mode's |
| M16 | The red channel's 16-bit code, high byte in R, low byte in G, B 0; the dither at 16 bits | ydpx_m16_encode()'s layout; the test compares every pixel, through the identity and through a CLUT |
| C48 | A full-size scene; each output column pair is the mean of two scene pixels in linear light, then 16 bits per channel, the even column the high bytes, the odd column the low bytes | A w/2 scene makes a scene pixel twice as wide as high, so every stimulus would need anisotropic coordinates. The mean in linear light is the box filter the half resolution implies, and it is what Psychtoolbox's Color++ mode 2 does: `Bits++_Color++_BilinearFormattingShader` averages the pair before `icmTransformColor`. The test compares against ydpx_c48_encode() of the mean |
| The scene for M16 and C48 | R32F for M16, RGBA32F for C48; open refuses M16 and C48 where GL_EXT_float_blend is missing, with the reason | An RGBA16F scene has an 11-bit significand: near 1 a step is 2^-11, 32 codes of 16 bits. 64 consecutive codes from 0.9 (58982 + 0.25 to 59045 + 0.25) came out as 3 outputs from a half-float scene and as 64 from RGBA32F. The test checks the scene a user gets, not the test's private RGBA32F flag. Refusing is the choice over opening at 11 bits: a 16-bit output with 11-bit values is a wrong stimulus that the describe line would not show. The 32-bit scene's cost is under [The 32-bit scene](#the-32-bit-scene) |
| Time | `ygfx_subframe(k, &fk)` gives fk.onset = f.onset + latency_ns + onset_ns[k], fk.period = dur_ns[k], fk.index = f.index * n + k, and writes a frame block for sub-frame k; a target pass inside sub-frame k gets the same block | "Nothing reads a clock" holds: t_k is a function of the frame and the layout. Only user shaders read the frame block (`ysp_time`, `ysp_seed`); no built-in stimulus does, and the output stage's dither keys on the input frame's index. `ysp_time.x` is float seconds since open: 2^-12 s (0.24 ms) steps from 2048 s (34 min) to 4096 s, against 0.69 ms QUAD12X slots, so a phase should come from fk.onset (int64 ns) on the CPU into `ysp_param()`, as the manual says for every frame. 12 frame blocks more |
| Targets | A target pass or a blur inside a sub-frame returns to that sub-frame at its end | Static content goes into a target at setup or once a frame and is drawn as an image in each sub-frame, PsychProPixx's reuse without its n textures |
| Limits a frame | 96 `subframe()` calls (`YGFX_MAX_SUBFRAME_CALLS`, 8 per sub-frame at QUAD12X) and 16 target passes (`YGFX_MAX_PASSES`, blur passes included); past them refused, the frame unchanged. The pass array holds 1 + 2 x 16 + 96 segments, the most both limits allow | Target passes inside sub-frames add segments, so the array is sized for both limits together, not for one call a sub-frame. Each call is cheap, so a caller may switch between sub-frames several times a frame; 96 covers 5 stimuli a sub-frame drawn in separate calls at QUAD4X and 8 calls a sub-frame at QUAD12X. 129 segments of 68 bytes are 8.8 kB of the handle |
| Queries | `ygfx_resolve()`, `_bounds()`, `_local()`, `_hit()`, `ygfx_hit_index()` and `ygfx_inst_resolve()` answer in a sub-frame's px from its top-left (the same box for every k), at the px per unit in force; `ygfx_center()` and `ygfx_size()` stay the scene's | Mixing the halved px per unit with the scene's w and h would resolve a centered stimulus to the scene's center, which no sub-frame has. A sub-frame's own px is where its draws land, the same for every k, so a hit test needs no k. The projected screen shows the box at 2 x |
| Image size | `ygfx_image()` with w or h 0 takes the texture's px at the px per unit in force when it runs; not recomputed at draw time | Computing at draw time changes what a stimulus's w means after it is made, and the bindings read w back. In degrees, an image made before `set_subframes()` shows one texel per projected screen px; made after, one per scene px (2 x 2 on the screen). The manual says so; give w and h for an order-free size |
| A layout of one | `n < 2` is none, for gfx and for the screen (ysp/dpx.h gives n = 1 for RGB240 and RGB180) | A layout of one given to the screen would make its records carry n = 1 while gfx draws the whole scene |
| Refused | A rectangle outside the scene; rectangles of different sizes or another aspect than the scene's; one-channel and RGB sub-frames mixed; an onset or length not known; one-channel sub-frames with M16 or C48 (their channels are bytes of one value); a backend before version 6; a draw into the scene before the first `subframe()` | Each would draw a frame the device does not show as the code says |

Sub-frames take 7,744 bytes of the handle (x86-64, gcc 12): 96 more
segments (each 20 bytes larger for the scissor box and the mask), 12 more
frame blocks, and the layout; the handle is 32,576 bytes.

### The 32-bit scene

M16 reads the red channel only, so its scene is R32F: 32 bits a pixel,
red's 24-bit significand (near 1 a step is 2^-24, 1/256 of a 16-bit
code), at RGBA16F's blend rate. A blended 128-bit pixel costs 2.3 to 2.9
times a 64-bit one on the RX 6600 ([The cost of the 32-bit
scene](#the-cost-of-the-32-bit-scene)). The codes are those of RGBA32F:
the code-for-code check against `ydpx_m16_encode()` and the 64 consecutive
codes give the same results on both. `ygfx_read_scene()` gives green and
blue 0 and alpha 1 under M16. C48 keeps RGBA32F: it needs three channels,
and GL ES has no 3-channel float format to render into. A 16-bit unsigned
normalized format (EXT_texture_norm16) would hold the codes but clamps
each draw's value to 0 to 1 before the blend, which drops an ADD
stimulus's negative half; it was not tried.

A target or a blur of format 0 is RGBA32F under M16 and C48. An RGBA16F
target gives static content 11 bits: 64 consecutive M16 codes from 0.9
drawn through a default target come out as 64 distinct codes, and as 3
through a target that asks for RGBA16F (the test's control). An RGBA32F
target costs more to draw as an image: static content at held clocks,
n = 1, 0.21 to 0.23 ms with M16 (the R32F scene's saving pays for the
target), 0.34 to 0.40 ms against 0.20 to 0.23 ms with C48. A caller for
whom 11 bits do asks for RGBA16F. These costs are at held clocks with
n = 1 (a full-screen target) and n = 4 (a quadrant): 0.04 to 0.17 ms more
with C48. At 8-bit output the scene and targets of format 0 are RGBA16F.

**An RGBA32F target with linear filtering.** `target_desc.linear` sets
the GL filter. With RGBA32F and no OES_texture_float_linear, LINEAR
filters make the texture incomplete, and every read of it, texelFetch too,
gives (0, 0, 0, 1) (ES 3.0, 3.8.13 and 2.11.9): static content would draw
black, which format 0 under M16 or C48 could meet. A target there gets
NEAREST filters. The built-in programs interpolate a target by hand from
texelFetch (`ysp_bilinear`), so every built-in draw is unchanged; only a
user shader's `texture()` sees NEAREST. Refusing, as `ygfx_texture()`
does for a linear 32-bit float texture, would refuse a target that an
8-bit gfx would make. Mesa samples the incomplete texture anyway, so the
fault does not show on the Linux desktop; the test reads the filters back
from GL.

**Memory.** An RGBA32F target holds 16 bytes a pixel, twice RGBA16F.
Under M16 and
C48 a blur of format 0 at 1920 x 1080 with supersample 2 holds a 3840 x
2160 layer (132.7 MB), a 1920 x 2160 scratch target (66.4 MB) and a 1920
x 1080 result (33.2 MB): 232.2 MB, against 116.1 MB with RGBA16F. A
full-screen target of format 0 is 33.2 MB. Ask for RGBA16F where 11 bits
do.

### Frame-counted windows

A flip record, `f.index` and every frame count in the player, the
timeline and the script count input frames, T each (8.33 ms at 120 Hz).
Nothing counts sub-frames, so no window shrinks. A count of sub-frames
(fk.index) is T / n: 2.08 ms at QUAD4X and 0.69 ms at QUAD12X. These
count frames and would cover 4 or 12 times less time if they were driven
by sub-frame:

- rig_spec.md: the script's `wait_frames(n)` (n frames).
- timeline.md: an event's lead, `lead x period`, and the frame an event
  lands on: evaluated once per input frame, so an event lands on an input
  frame, never inside one. An event meant for sub-frame k needs its time
  from t_k.
- player.md, version 2: the `_frames` columns and `target_frames`
  (frames shown), sig.h's `late_frames`, and its window of 4 frames. The
  waits `PL_OUT_WAIT_NS` and `PL_RECORD_LAG_NS` are in ns and rounded to
  frames of the display, so they keep their time.

A response changes the stimulus from the next input frame at the
earliest: the decision step stays T plus the latency, at any n.

## Bindings

`ysp/gfx.h` is bound in `ysp-vis` with `ysp/screen.h` and `ysp/video.h`
(Python `ysp.gfx`, MEX `ysp_gfx`; [bindings.md](bindings.md#display-stimuli-movies-ysp-vis)),
with the stimuli a PsychoPy or Psychtoolbox user needs. The
host-independent part is `bindings/share/ysp_vis_gfx.h`;
`bindings/python/ysp_vis/vis_gfx.c` and `bindings/mex/ysp_vis_gfx.inc`
turn host values into it. The references are [the Python
README](../bindings/python/ysp_vis/README.md#stimuli-yspgfx) and [the MEX
README](../bindings/mex/README.md#ysp_gfx).

Enums have one spelling each
([bindings.md](bindings.md#one-way-enums)). Python takes and gives the
members of `ysp.gfx`'s classes (`Units`, `Dither`, `Output`, `Align`,
`Shape`, `Aperture`, `Edge`, `Dist`, `StrokeAlign`, `Join`, `Cap`,
`Blend`, `TextureFormat`, `StimKind`, `TextAlign`, `TextDir`) and
`ysp.color`'s `Space` and `Cones`; a stimulus attribute takes no int. MEX
takes and gives the lower-case names. `Aperture` is one set for gratings,
noise and dot fields; a dot field refuses `ANNULUS`, `LINE`, `POLYGON`
and `CROSS` with the reason. `Align` is shared with `ysp.video`
(`Movie.draw(place=, anchor=)`).

### What is bound

- **Stimuli** as objects the binding owns: shapes (rect, circle, annulus,
  line, polygon, cross, rrect, arc, pie, capsule, ngon, star, ellipse,
  qbezier, polyline), gratings, gabors, noise (uniform, binary, Gaussian,
  simplex), images of textures (from NumPy arrays or MATLAB matrices,
  8-bit values linear or sRGB), dot fields and instances. A `ygfx_stim`
  holds pointers (a path, the elements, a palette, a group) that must stay
  valid while it is drawn; each one points into memory the binding owns.
  A maker fills the constructor's desc with what the constructor reads
  (the box, the shape and its parameters, the vertices, the path, the
  texture), so what it derives is the C path's: `h` 0 is `w`, a polygon's
  box is its vertices' extent, a star's inner ratio 0 is 0.5, a gabor's box
  is 8 sigma. The rest is set by name after it, so `contrast=0` is 0, not
  the desc's default 1.
- **Parameters by name**, from the header's tables (`ygfx_params()`,
  `ygfx_enum_params()`): every float field, the enums by their names
  (`edge=Edge.GAUSSIAN`; MEX `'edge', 'gaussian'`), the vectors (`color`, `dir`, `tint`, `src`,
  `shape_p`, `trim`), `anchor` as a name or `(ax, ay)`, and the shape
  parameters by their meaning per kind (`radius`, `inner`, `sweep`,
  `points`, ...). A name the kind does not read is refused, so a typo is
  an error, not a field that nothing reads. `params(kind)` lists them.
- **Units and color**: the gfx's units (`px`, or `deg` with the viewing
  geometry); colors are linear device RGB, or any ysp/color.h space
  through the gfx's color context (`space=`, a hex sRGB color,
  `color()` and `dir()`), which needs a calibration (`cal=`, the bytes of a
  .yspcal file or a `ysp.color.Calibration`).
- **Batching**: draw lists (one call draws N stimuli in order), bulk sets
  and gets of a list (`L.set("x", xs)`: one call for N values), groups,
  and instances, whose elements are a float32 view in Python (NumPy writes
  them, no call per element) and `'elements'` in MEX. `frame(*items)` is
  begin, the bindings, the draws and end in one call, so a frame is three
  calls (screen begin, gfx frame, screen flip) whatever the stimulus count.
- **Timeline bindings** to channels of a `ysp.timeline.Timeline` (or a
  `ysp_timeline` handle) through the owner's table: a stimulus's float
  field (`color` takes three channels), a list (a channel per item or one
  for all), a group's field, or elements of instances. The gfx writes them
  with `ygfx_apply()` in its begin, so a tweened stimulus costs no host call
  per frame; with `timeline(tl)` it also evaluates the timeline at the
  screen frame's predicted onset. The gfx pins each timeline once and gives
  the pin back when its last binding goes, at unbind, and at close.
  Binding a field again replaces its binding.
- **The open started while the screen settles**: `Screen(gfx={...})` and
  `ysp_screen('open', ..., 'gfx', struct(...))` set the screen's
  `desc.on_context` to a hook in C that calls `ygfx_open_start()`, so the
  built-in programs compile during the settling (OPEN START); `Gfx(screen)`
  finishes the open. The gfx primes its programs at open (`prime=False`
  skips it) and uses the per-user program cache unless `cache=False`.
- **Hit tests** (`ygfx_hit()`, `ygfx_hit_index()`; a list's topmost
  visible item), bounds and anchors, **capture** to PPM files (no
  callback: the writer is ysp/rt.h's thread, and nothing calls the host),
  and the reads (`read_scene`, `read_output`) for tests.

One gfx per screen stays: its output stage writes every pixel of the frame,
so a second gfx would draw over the first. Nothing needed more.

- **Sub-frames and the LUT**: the
  QUAD4X and QUAD12X layouts by n, `subframe(k)` with t_k, a record's
  sub-frame onsets, `set_lut` (grey too) and the output option
  (`mono_pp`, `color_pp`). A layout of the caller's own is not bound, and
  without render targets a binding draws static content again in each
  sub-frame.

### What is not bound, and why

- Text: bound ([Text](#text), below). Curve sets and curve runs
  as objects of their own are not: a text makes and holds its own.
- Compounds, effects (`fx`), paint (gradients), MSDF glyph runs, user
  shaders, render targets, setup passes and blur: each needs
  memory or GL objects with a lifetime of its own (a primitive array, a
  pipeline, a target that a stimulus samples), and no experiment so far
  needed them.
- Video textures, planes and imports: ysp.video's.
- Image files: ysp/gfx.h reads none (and ysp/pack.h decodes none); a host
  reads the file (PIL, `imread`) and gives the pixels to `texture()`.
- `on_frame` of capture: a host function on the writer thread.

### Lifetime

A Python stimulus, list, group or texture holds its `Gfx`, so the C gfx
outlives them; when the gfx or its screen closes, a set, a draw or a hit
test raises `ClosedError`, and a read gives the last value. In MEX,
closing a gfx (or its screen, or the last clear) frees its objects and
their handles, so a kept handle is refused (`ysp_gfx:handle`). `free`
refuses a stimulus a list holds, a group or texture a stimulus uses
(`ysp_gfx:busy`); a binding goes with its object. GL frees inside a frame
wait for its end. The instances' `elements` view owns its memory, as the
timeline's views do (timeline.md, "A view owns what it shows").

### Text

`Gfx.font()` and `Gfx.text()` in Python, `ysp_gfx('font')` and
`('text')` in MATLAB and Octave. The host-independent part is
`bindings/share/ysp_vis_text.h`; `bindings/python/ysp_vis/vis_text.c` and
`bindings/mex/ysp_vis_text.inc` turn host values into it. The references
are [the Python README](../bindings/python/ysp_vis/README.md#text-yspgfx)
and [the MEX README](../bindings/mex/README.md#text-in-ysp_gfx).

**The layout is pack/layout's, not `ygfx_text_make()`'s.** The header's
own text lays out by advances (no shaping, no kerning, no bidi) and makes a
curve set per text; the binding takes the layout that the pack tool and the
player use ([layout.md](layout.md): Skribidi with HarfBuzz 14.6.0, pinned
and patched), so a text in Python or MATLAB is shaped, ordered and broken
as the same text in a pack, and every script the fonts hold works. The
glue (`ylay_`) gives each block as curve-run items over ysp/outline.h
curve sets; the binding uploads new glyphs with `ygfx_cset_add()` after
each layout, as `examples/layout/gfx_layout.c` does.

**One module, the layout linked in.** The layout stack is built as static
libraries by `tools/vendor_vis.py --layout` (`tools/vis_layout/CMakeLists.txt`,
MSVC `/MD` for the wheel and MATLAB, Octave's MinGW gcc for Octave) and
linked into the core. HarfBuzz builds without exceptions and RTTI, so
neither module imports a C++ runtime (`dumpbin /dependents`: no
`msvcp140.dll`; the Octave file links without `-lstdc++`). The cost in
size, against a build without text (MSVC 19.44, MinGW gcc of Octave
10.1):

| File | Without text | With text | Added |
|---|---|---|---|
| `ysp/_vis.pyd` (Python, abi3) | 3,376,128 | 4,874,752 | 1.50 MB |
| the wheel (compressed) | 5,101,792 | 5,759,470 | 0.66 MB (13 %) |
| `ysp_vis.mexw64` (MATLAB) | 3,332,608 | 4,830,720 | 1.50 MB |
| `ysp_vis.mex` (Octave, stripped) | 4,525,568 | 6,501,888 | 1.98 MB |

ANGLE's two DLLs are 8.6 MB beside these. Text as a separate optional
module was not built: it would save at most these 1.5 to 2 MB, and a text
must reach the gfx's curve sets, its object list, its lifetime and the
frame's draw path, which a second module would take through another
shared table (Sharing one implementation, [bindings.md](bindings.md)).
The vendored sources are not in the wheel; `tools/vendor_layout.py`
fetches them by commit and checks them file by file. Their license files
ship beside the module.

**No bundled font.** The default is the system's sans font (Segoe UI,
else Arial: the files `ygfx_text_make()` takes on Windows, the only
platform). A bundled file (Noto Sans and DejaVu Sans allow it) would be
another pin and another license for a default that every Windows machine
has; a text's `stamp` records the SHA-256 of the fonts it used, so a data
file says which glyphs a participant saw.

**A text is a stimulus.** A text is a `yv_stim` of its own kind whose
`ygfx_stim` is its first run (one font at one size); a text with more
runs (a fallback font, a span of another size) draws the others as copies
of it with their run's set, items and size. Every run has the block's
box, so they stay in register whatever the transform, and lists, bulk
sets, timeline bindings (`x`, `y`, `ori`, `opacity`, `color`, `visible`,
...) and hit tests take a text unchanged. Its own parameters (`text`,
`font`, `size`, `width`, `align`, `line_height`, `dir`, `lang`, `spans`)
lay it out again: between frames, never bound to a channel; a refused
change restores the old parameters and layout. The box is the laid-out
block, or the wrap box when `width` is set, placed by `place` and
`anchor`. Spans with a color use the run's palette (`YGFX_I_COLOR`):
entry 0 is the text's color, synced at each draw, so binding `color`
still works.

**Boxes for reading experiments.** `glyphs()` gives each glyph's
character index, line and ink box (the curve set's glyph box times the
size, at the pen); `words()` the runs of characters between white space,
across from the leftmost glyph's pen to the next pen on the line to the
right of its last glyph (the layout's advance, kerning included), down
the line's box; `lines()` each line. All are screen px, axis-aligned,
through the inverse of `ygfx_local()`. In a real window the drawn ink lay
inside the glyph and word boxes (`test_text_window.py`).

**More font sets.** `YGFX_MAX_CSETS` is 8 in the header, and a binding's
text needs a set per font file of each fallback list. The core defines it
as 32 before it includes ysp/gfx.h (the header allows it: `#ifndef`); 32
sets cost an array of 32 small records in `ygfx_gfx`.

### Text: what is not bound, and why

- OpenType feature switches and a language per span: `ylay_style` and
  `ylay_span` take neither; HarfBuzz's defaults
  apply (kerning, ligatures, marks).
- Color glyphs are bound: a COLR
  font in a text's font list draws its emoji in color, each run of layers
  drawn with `YGFX_I_PAINT` (`bindings/share/ysp_vis_text.h`,
  `yv_paint_run()`); the text's `color` does not tint them. Tested on the
  simulated display with a COLR font the test writes
  (`test_text_sim.py::test_color_glyphs`) and in a window by hand (Noto
  COLRv1 through Python, the Linux desktop).
- Vertical text, justification, Skribidi's editor (caret,
  selection, IME): pack/layout has the editor; a typed response in a
  host needs `yscr_text_input()` and a design of its own.
- Outlines and faux bold (ysp/outline.h's strokes into a set of their
  own), glow and soft shadows (BLUR: a render target and passes in the
  frame), MSDF glyph runs, curve sets and runs as objects of their own:
  not needed by the Stroop and reading examples; a hard shadow is a
  second text, offset and recolored.
- Curve-run fields per letter (`YGFX_I_*` for `y`, `gate`, `ori` per
  glyph, GSAP-style staggers): a text's items are the layout's; a
  per-letter animation needs a run of its own items, which the binding
  does not expose.

## Gallery page 8

`gfx_gallery` page 8 shows noise, simplex fBm, turning text, rounding and
an additive layer in five tiles. The rounding tile spans two grid cells;
the simplex and additive-layer tiles span two by two
(`gallery_page.cells`):

| Tile | What it shows |
|---|---|
| Uniform and Gaussian noise | `UNIFORM` and `GAUSSIAN` at one seed and one SD (0.15), 2 px checks, each with the histogram of the 44 x 44 checks drawn, in half-SD bins, from `ygfx_noise_fill()` (the same values, bit for bit). The bars are drawn once into a target in a setup pass. |
| Simplex fBm | 1, 2, 4 and 8 octaves in 190 px squares on a 24 px lattice, `noise_z` on a track (0.1 cells a second). contrast is 0.15 / SD with this manual's SD per octave count (0.425, 0.317, 0.261, 0.246), so the four have one SD. |
| Turning text | One word by quarter turns that stop for 2.5 s, drawn by default (left) and with `.rays` (right). The label under the left word says which program draws it by the rule in RUNS: EXACT within 0.01 degrees of a quarter turn, else RAYS. The `.rays` run is made first, because a run made before the rays program exists stays on the exact-area program. |
| Rounding | A ramp from code 40 to code 44 rounded three ways: no dither, the Bayer 8 x 8 threshold, and one frame of the noise dither (left). The same codes 8 times as far from code 42, the mean (codes 26 to 58), for viewing (right). |
| Additive layer | A gabor drawn once into an RGBA16F target in a setup pass, added (`YGFX_STIM_ADD`) over a grating, next to the grating alone. |

The dither is one per gfx (`desc.dither`), so the rounding tile cannot
show three live output stages side by side. It computes the three
roundings on the CPU with the output shader's formulas (`floor(d * 255 +
t)`; the Bayer bit interleave; `ygfx_hash2()` with frame 0's key). Each
strip is then an RGBA32F image of the scene values that the output stage,
with no dither, rounds to those codes. The value for a code is the middle
of its interval, by bisection on `ycol_output_code()`. A check of the
screenshot read back from the back buffer (`--shots`) against a separate
model of the three roundings, written in Python, found 0 different pixels
of 8640 in each of the six strips. The tile's label says that it shows codes, not
light. The codes are dark (40 to 44), because there a code step is about
5 % of the light. At mid-gray a step is about 1.7 %. At normal contrast the
real strips still look the same; the x8 copies, labeled "X8 CONTRAST, TO
SEE", show the bands and the two dither patterns.

The gallery's page 7 builds its font as a curve set with ysp/outline.h
from the 5 x 7 bitmap (each pixel a square, merged), so it needs no font
file on any platform.

## Test time

`test_gfx` keeps its default run near a minute. With no
`YGFX_TEST_DEVICES`, it runs the first renderer that opens (hardware, else
WARP, else SwiftShader; Mesa on Linux); CI names its renderers. The text
part runs 5 of its 24 conditions: (8 px, 15 deg, offset 0), (12, 0, 1),
(12, 45, 0), (24, 15, 1), (48, 0, 0). `YGFX_TEST_FULL=1` runs every
renderer and condition. None of this changes a check's arithmetic:

- The hit test runs only where it is checked (hard edges).
- The CPU references run on threads (`YGFX_TEST_THREADS`, default the
  hardware threads up to 16): a row or a pixel per call, results reduced
  afterwards in row order, so the results do not depend on the count.
- The brute-force distance skips boxes of 32 pieces that cannot be nearer
  than the best so far, and boxes of 32 boundary edges that cannot cross
  the row; the inside test runs only within reach. The smooth union's zero
  set sits in 2 px cells: exact within 13 px, the check uses 12.
- Paint and alpha+passes open with the test's program cache.
- The cache part's default takes its reference frame from case 0
  (compiled while storing) instead of a separate open without a cache, and
  skips the unwritable folder's case.

The text references scale poorly with threads (1 thread 35 s, 16 threads
10 s for the part): items run in turn, and a box of an 8 px glyph has few
pixels. The Gauss-Kronrod tolerance is not the cost (1e-9, 1e-8, 1e-7: 13,
14, 12 s).

## CI

The `screen` job builds ysp/gfx.h with SDL3 on Windows, Linux and macOS and
runs the pixel test where software GL exists:

| Runner | Renderers | Source |
|---|---|---|
| Linux | Mesa llvmpipe | `libegl1 libegl-mesa0 libgl1-mesa-dri` from apt |
| Windows | ANGLE on WARP and on SwiftShader | Electron v38.8.6's zip, SHA-256 `366ae2b4aa9e6bc89b98c8b5831d46303e45cd49b2970c2b3921de5f2fcfc2e1`, cached; its ANGLE reports `2.1.25848 git hash: 85cc0e0b9cc3` |
| macOS | none: the CPU checks only | |

Electron v44's zip has no `libEGL.dll` and `libGLESv2.dll`. v38.8.6
is the newest release line that was checked and still has them. The test
gave the same errors with it as with the Docker copy. The wasm job runs the
compile check and the CPU half of the test in node. The sanitizer job runs
the CPU half: under ASan, Mesa leaves 112 bytes in 2 allocations from a
module it unloads, which a suppression cannot name, so the test runs GL
under a sanitizer only when `YGFX_TEST_DEVICES` asks for it. Locally,
with GL on, everything passed under ASan and UBSan apart from that leak.

## Open items

1. **Paint cost.** OKLAB and RGB paint add 0.5 to 0.9 ms to a full-screen
   RRECT, outside what specialization removes: measure the paint's
   uniform reads and the stop loop first.
2. **PLAIN STAR and PLAIN ELLIPSE** programs (measured 33 and 45 %
   faster; no bar), and **the dash loop as a constant** (measured once).
3. **Blur pyramid** above sigma 8, opt-in: the probe measured under 1 ms
   full screen at every sigma with an error of about 0.012
   ([text_probe.md](text_probe.md)), against 5.96 ms at sigma 4 for the
   direct taps. Build it when a stimulus needs a large sigma on a large
   layer.
4. **V2, a corner rule** for turned glyphs, where the rays' largest error
   (0.56) and the corner jump (0.44) are; the harness first.
5. **Blur weights from the CPU** (a uniform array instead of an `exp` per
   tap), and bilinear tap pairing re-timed on the Iris Xe: not timed.
6. **SIMPLEX's cost**: 1.6 ms per octave full screen.
7. **The capture map off the frame thread.** The map's 2.6 ms is on the
   frame thread. A D3D11 staging texture of our own, copied by the
   immediate context and mapped on the writer thread (the device has
   multithread protection with `desc.d3d11_video`), would take it off the
   frame thread on Windows; neither built nor measured.
8. **Lower input-to-photon latency for closed-loop trials** (cursor
   feedback, mouse tracking), opt-in per trial, with ysp/screen.h:
   - Late frame start: wake at the planned vblank minus a budget, then
     poll input, draw and present. The budget is a high percentile of the
     measured frame-start-to-present-return time plus a margin, raised
     after a miss and lowered only on evidence (as the depth learner's
     slack histogram does). Misses are logged. Expected gain: most of the
     idle time after the previous flip, about 10 to 12 ms at 60 Hz.
   - Late layer: the static scene drawn into a render target early, then
     after the late input poll only the input-dependent items and the
     target's composite. This shrinks the budget to the late draws.
   - Late latching (GPU reads the newest input from a persistently mapped
     buffer, as in nlguillemot/LateLatching): GL ES 3.0 cannot do it;
     probe only whether ANGLE's D3D11 backend exposes
     GL_EXT_buffer_storage. Its gain over the late layer is the late draws'
     GPU time, so build it only if a measurement shows that is large.
   - Measure first: input-to-photon with a Teensy as a USB HID mouse
     (1 kHz polling) that also reads the photodiode on its own clock, late
     start off and on, on DXGI_FLIP and COMPOSITION, with the photodiode's
     screen position recorded (scanout runs top to bottom).
9. **Curve runs with a palette** (3 blocks) are a draw each; a text with
   a colored span has one.
10. **A segment-instanced stroke** (one quad per segment): every pixel of
    a path chunk's quad tests every segment of the chunk
    (docs/examples_findings.md).

## Not measured

- Light. A CLUT, a dither, a calibration: all checked as arithmetic, none
  against a photometer.
- The light of M16, C48 and stereo; GPU filtered noise. 10-bit output is
  refused.
- Fullscreen. gfx changes what is drawn, not how it is presented; the
  swap path's numbers are screen.md's.
- Timing on macOS, and on GPUs other than the Iris Xe, the UHD 770 and
  the RX 6600.
- On the laptop, the GPU time of the output stage inside a real frame
  loop (the bench measures it offline).
- On the laptop, target passes, vector stimuli, instances, video, the
  reorder and blurs in a real frame loop: no `gfx_load` window run and no
  allocation count. Curve runs ran in real frame loops there
  (`tests/probe/vis/text_gpu.c` and the bindings' text loops, [Text runs
  batched](#text-runs-batched)); `gfx_load` and the movie runs of the
  video row ran on the Linux desktop's RX 6600. None allocates after open by design (fixed frame-block
  slots, segments in the handle, 16 blocks of staging slack for extension
  blocks).
- Stroke, group and target costs on WARP, SwiftShader and llvmpipe: their
  pixels are tested, their speed is not.
- Vector-program, instance, video, text and blur costs on renderers other
  than the Iris Xe, and on battery (the battery rows are named).
- ELLIPSE's distance error above an aspect of 9:1 (the test stops there;
  20:1 is allowed).
- Why a warm open from the program cache is slower than a cold one on
  llvmpipe ([Open time](#open-time)).
- `gfx_load` with dots that draw.
- D3D11 import on another GPU or driver; what leaving out the keyed
  mutex does (the test's producer finishes long before ANGLE samples).
- Text and blur pixels on Mesa llvmpipe outside CI.
- The Gaussian table's hash on macOS (clang, Apple's libm) and MSVC
  ARM64; CI's macOS job runs the pinned check.
- Curve runs on real fonts against an exact reference: the pixel tests use
  the test builder's glyphs; the probe's font tables are not repeated.
- Paint records on Windows (ANGLE) and in a browser.
- Sub-frames: a PROPixx's input (the bench ran in a window at 60 Hz, so
  the 120 Hz input frame's timing is arithmetic, not a run), Windows
  (ANGLE), and QUAD12X with NOISE's output program.
- Capture on the Linux desktop and on GPUs other than the Iris Xe.

## Decisions

Options that a measurement chose, kept or reversed. "Laptop" and "Linux
desktop" are the machines above. The linked section has the method and
the full table.

### Decisions: the frame and the batch

| Option | Measured | Decision |
|---|---|---|
| Batch length of the instanced draw: 16, 64 or 256 stimuli | Laptop, ANGLE D3D11: open 0.8, 2.2 and 18.8 s; 1000 gabors 387, 508 and 132 us of CPU ([Compile time and the batch length](#compile-time-and-the-batch-length)) | 16 |
| One draw call per stimulus | Laptop, 1000 gabors: 2.1 to 5.0 ms of CPU against 0.20 to 0.50 ms batched; GPU the same | Batched; one draw each is a test seam only (`max_batch`), which checks that both give the same bits |
| `glUniform4fv` per draw | Laptop, 1000 draws of 16 vec4 in raw GL: 1.36 to 1.74 ms of CPU against 0.82 to 2.15 ms for one buffer upload a frame and a bound range per draw; batched ranges beat both | One upload a frame, batched ranges; per-draw uniforms were never in the header |
| RGBA32F scene at 8-bit output | Laptop: 1000 gabors 16.1 to 17.4 ms of GPU against 9.9 to 11.2 ms for RGBA16F; full-screen noise 1.7 to 2.3 against 0.9 to 1.0 ms; empty frames the same (0.46 to 1.26 ms both) | RGBA16F. RGBA32F is a test seam: the pixel test needs float32 to measure shader error below half precision |
| Full-frame upload through a pixel unpack buffer | Laptop: 9.4 to 19.2 ms of CPU against 1.1 to 2.6 ms for `glTexSubImage2D` | `glTexSubImage2D`; no PBO path |
| A direct path into the back buffer, no scene | Laptop: a bare clear of framebuffer 0 0.12 to 0.38 ms of GPU against 0.42 to 1.2 ms for an empty frame on the scene path, which is under its 1.5 ms bar | The scene path only |
| Local coordinates interpolated from the vertices | Grating error against a double reference: SwiftShader 2.1e-2, WARP 1.1e-3; from `gl_FragCoord` 1.4e-4 and 1.2e-5 ([Local coordinates come from gl_FragCoord](#local-coordinates-come-from-gl_fragcoord)) | `gl_FragCoord` and the exact center |
| Draws in call order only | Laptop, 1000 stimuli of four kinds interleaved: 5.52 ms of GPU and 2239 us of CPU against 0.47 ms and 124 us grouped ([What interleaving cost](#what-interleaving-cost)) | `end()` reorders draws that do not overlap |
| Orphaned element buffers against a ring | Laptop, three sessions: equal within the noise, the ring 2 to 8 % faster on the GPU ([Instances: cost](#instances-cost)) | The ring; the orphaning seam deleted |
| A direct path for `ygfx_draw()` without the message wrapper | Laptop, MSVC 19.44 /O2, AC, 256 draws a frame for 400 frames on the null backend, median of 6 runs: 75.8 ns a draw with the wrapper (70.7 to 84.8) against 75.6 ns without (73.0 to 85.5); `gfx_bench --only gabors` and `gfx_rdk_bench` showed no difference above their 10 to 30 % noise ([Errors: a message for every failure](#errors-a-message-for-every-failure)) | One wrapper for every call |

### Decisions: opening and the program cache

| Option | Measured | Decision |
|---|---|---|
| Read each program's link status before the next link starts | Laptop, a probe of four programs: 7.3 s against 3.0 s with every link started first ([Compile time and GPU time on ANGLE's D3D11 path](#compile-time-and-gpu-time-on-angles-d3d11-path)) | Deferred `pipeline_make` and `pipeline_finish` |
| Program binaries checked by the driver alone | Laptop, WARP, SwiftShader: a binary with one byte flipped linked (10 or 11 of 11); half a binary ended the process ([What ANGLE does with a binary](#what-angle-does-with-a-binary)) | Each entry carries its own hash |
| `EGL_ANDROID_blob_cache` for the binaries | Not measured: ysp/screen.h owns the EGL display, the blob cache is set once per display, and its corruption handling is ANGLE's ([What ANGLE does with a binary](#what-angle-does-with-a-binary)) | `glGetProgramBinary`, with the key, the check and the fallback in this header |
| A shared fallback folder for the program cache | Not measured: anyone who can write the folder can plant an entry with a correct hash ([Why there is no fallback](#why-there-is-no-fallback)) | Left out |
| No prime before the first trial | Laptop: each kind's first frame cost 2.5 to 12.9 ms more CPU in `ygfx_end()`, from a warm cache too; the prime of 20 programs 63 to 73 ms ([What the first use costs](#what-the-first-use-costs)) | `ygfx_prime()`; `ygfx_text_make()` primes a new text program |
| The trial examples without `ygfx_prime()` | Laptop, 51 runs each: 2.9 to 29 ms of extra CPU in `ygfx_end()` on frame 0 and on each later first use; late on those frames in 7 of 102 frames without the prime, 2 of 102 with it ([Priming in the trial examples](#priming-in-the-trial-examples)) | The trial examples prime after they make their stimuli |
| A text's first frame without the prime | Laptop, a window: 10.1 to 11.0 ms of CPU against 0.8 to 1.3 ms ([What the text's first frame costs](#what-the-texts-first-frame-costs)) | Prime |
| The programs compiled after the screen settles | Laptop, cold cache, a window on AC: 4787 to 4832 ms to a ready gfx against 2567 ms with the compiles started in the context hook ([The open started in the screen's hook](#the-open-started-in-the-screens-hook)) | `ygfx_open_start()` |

### Decisions: shapes and the vector program

| Option | Measured | Decision |
|---|---|---|
| The SDF called from three places in the aperture | Laptop: open 3.2 to 5.0 s against 1.31 to 1.43 s with one call site; ANGLE's D3D11 path inlines each call ([Open time and the SDF's call sites](#open-time-and-the-sdfs-call-sites)) | One call site |
| QBEZIER by its closed form (a cubic solve) | Laptop: the largest single cost of the vector program's compile and GPU time ([Compile time and GPU time on ANGLE's D3D11 path](#compile-time-and-gpu-time-on-angles-d3d11-path)) | Chords from the CPU, within 0.005 px |
| Branches as 0-or-1 loops (`YSP_IF`); nested loops | Laptop: `YSP_IF` compiled slower; a nested loop made compile and GPU time about 8 times worse (same section) | Removed; one flat loop |
| ELLIPSE's quarter perimeter by a 1024-point quadrature | Laptop, 1000 packs, gcc -O2, the guard, three rounds: 35.6 to 38.1 ms against 0.053 to 0.071 ms by the arithmetic-geometric mean; the stored float equal in 40 of 40 cases ([ELLIPSE's perimeter](#ellipses-perimeter)) | The arithmetic-geometric mean |
| A path's quad symmetric about the stimulus center | The Linux desktop's Intel UHD 770 (Mesa iris), headless: 224-point chunks off to one side 10.6 ms of GPU against 5.1 ms on the path's own box ([Paths on their own box](#paths-on-their-own-box)) | The path's box |
| A new field for an explicit trim | Not measured: a flag keeps `ygfx_stim`'s layout, and `trim_set` fits in the desc's padding ([Trim](#trim)) | The flag `YGFX_STIM_TRIM` |

### Decisions: kind-specialized vector programs

The variant rows: the laptop, GPU time over an empty frame in ms, each
against the generic program in the same table
([conditions](#kind-specialized-vector-programs-variants)).

| Option | Measured | Decision |
|---|---|---|
| Specialized vector programs by feature (PLAIN, ALONG, FOLD over every kind) | Laptop: the kinds, not the features, make the cost (the rows below) ([Kind-specialized vector programs](#kind-specialized-vector-programs)) | Not kept |
| PLAIN over every kind | RRECT 1.099 against 1.174 | Not kept |
| ALONG over every kind | dashed circle 1.184 against 0.987 (slower) | Not kept |
| FOLD with effects, every kind and operation | compound with effects 1.627 against 1.911 | Not kept |
| FOLD over every kind, SMOOTH_UNION only | compound with effects 1.784 against 2.576 | Not kept |
| RRECT only, every feature kept | RRECT 1.117 against 1.410; PLAIN RRECT 0.871 in the same table | Not kept |
| CIRCLE only, every feature kept | dashed circle 0.856 against 1.409; ALONG CIRCLE 0.742 | Not kept |
| FOLD CIRCLE, SMOOTH_UNION only | compound with effects 1.308 against 2.576; 6 % over FOLD CIRCLE with every operation (1.397) | Not kept: one program per set of operations |
| The edge profile as a constant (COSINE) | RRECT 0.679 against 0.715; dashed 0.548 against 0.620; compound 0.997 against 1.012 | Not kept: 1 to 12 % for three times the programs |
| The dash loop of 3 as a constant | dashed circle 0.557 against 0.620 (ALONG CIRCLE), one session only | Open: free (no new program) ([Open items](#open-items)) |
| No exact rect blur | compound with effects 0.967 against 1.012 | Not kept: 4 % |
| PLAIN with every paint, every kind | OKLAB RRECT 1.835 against 1.871 | Not kept |
| PLAIN STAR | STAR fill 0.874 against 1.314 | Not built: no bar; a candidate ([Open items](#open-items)) |
| PLAIN ELLIPSE | ELLIPSE fill 1.017 against 1.854 | Not built: no bar; a candidate ([Open items](#open-items)) |
| Specialized vector programs by kind | Laptop, four sessions on AC and on battery: RRECT, dashed CIRCLE and CIRCLE compounds closed half or more of their bars' gaps in every session. A specialized OKLAB paint program made the OKLAB RRECT 8 to 17 % faster, but the solid fill got faster too, so OKLAB paint still cost 2.2 to 2.8 times the solid fill ([Kind-specialized vector programs: sessions A to C](#kind-specialized-vector-programs-sessions-a-to-c); session D: [Kind-specialized vector programs: cost](#kind-specialized-vector-programs-cost)) | The three built; OKLAB paint stays generic |
| A specialized program for every size of stimulus | Laptop: a program switch costs 7 to 24 us of CPU; GPU time breaks even at 128 x 128 px and wins at 256 x 256 ([Program switches and the area rule](#program-switches-and-the-area-rule)) | Only quads of 65536 px or more |

### Decisions: images and video

| Option | Measured | Decision |
|---|---|---|
| The sampler's linear filter for sprites | The hand bilinear from four clamped `texelFetch` is within 8.4e-7 of double on four renderers and needs no padding ([Sprites and tint](#sprites-and-tint)) | The hand bilinear |
| Straight-alpha texels filtered as stored | A straight-alpha sprite drawn linear at 16x was 0.196 off the premultiplied bilinear in double, with dark fringes; filtered as premultiplied and divided back: 1.0e-7 (Iris Xe), 6.3e-8 (WARP), 1.3e-7 (SwiftShader) ([Sprites and tint](#sprites-and-tint)) | Filtered as premultiplied |
| ADD of a target drawn once | Laptop, 1000 gabors: 0.43 ms of GPU against 9.1 to 9.2 ms drawn each frame ([Strokes, sprites and targets](#strokes-sprites-and-targets)) | Kept |
| Sampler-filtered video chroma | Laptop, 1080p: NV12 1.58 to 1.60 times RGBA8 with the sampler, 1.59 to 1.62 by hand; with the constants as flat inputs 1.22 and 1.10 to 1.14 ([Video: cost](#video-cost)) | The hand bilinear, constants as flat inputs |
| The row turn chosen per fragment in every image program | The Linux desktop's Intel UHD 770 (Mesa iris), headless: with the height as a flat input, 4 % of a linear 1080p image, 10 % of an encoded one; with a second uniform read per fragment, 13 and 14 % (the next group's paint-records row) ([Images with rows bottom first](#images-with-rows-bottom-first)) | Programs of its own, made at the first `BOTTOM_UP` texture |
| A shared texture in `GL_SRGB8_ALPHA8` | Mesa llvmpipe: the GPU's decode within 1.19e-3 of the formula; `GL_RGBA8` with `TRC_SRGB` exact ([Pixel accuracy: images](#pixel-accuracy-images)) | Offered; the manual prefers `GL_RGBA8` and an encoding |
| Gray textures linearized to 8 bits by the pack tool | The 256 sRGB codes become 183 linear codes ([Encoded textures from a pack](#encoded-textures-from-a-pack)) | The stored codes and their encoding go to `ygfx_texture()` |

### Decisions: curve runs and text

The variant rows: the laptop, a 12 px Latin page unless the row says
otherwise, GPU ms.

| Option | Measured | Decision |
|---|---|---|
| Curve-run coverage variants: the ramp alone (V0), a corner fade, a corner rule (V2), screen-aligned rays, band counts, the quad margin | Laptop: the rows below | The half-plane rays (V1) and the exact area (V3) where it applies |
| V0, Lengyel's linear ramp over the window | Mean edge error 0.031 to 0.074 at 8 px (worst at 45 degrees), 0.013 to 0.081 at 48 px; 1.0 ms less than V1 on a 12 px page (5.9 against 6.9 ms, one-loop rays) | V1: the error at 45 degrees falls 3 to 24 times |
| V1, the half-plane per crossing | Mean edge error 0.024 to 0.029 at 8 px, 0.0034 to 0.0037 at 48 px, at every rotation ([Curve runs: what the shader does](#curve-runs-what-the-shader-does)) | Kept |
| A fade from the half-plane to the ramp within 1 px of a curve's end, to remove the corner's jump | The jump stayed (0.49): it comes from a ray passing a corner, not from the tangent; mean error up 30 % at 45 degrees; the largest error off the edges 0.25 to 0.078 | Deleted |
| V2, a corner rule | Not built: V3 makes corners exact where it applies, and the turned corners' error is the rays' | Open ([Open items](#open-items)) |
| V3, exact area | Within 1.8e-5 on resolved glyphs; 1.4 times the rays on a 12 px page, faster than them at 200 px | Kept where it applies |
| A two-root row with a negative discriminant as no crossing | Laptop, A/B under the lock, rays alone: a 12 px page 5.28 to 5.92 ms without the rule, 5.54 to 5.80 ms with it; the 16 px CJK page 6.94 to 7.71 against 7.20 to 7.60 ms: within the spread ([Two-root rows](#two-root-rows)) | Kept: in the shader, the CPU winding and the test's CPU form |
| Screen-aligned rays | Not built: by the design's analysis a 45 degree edge gets a ramp 0.71 px wide against the true 1.41, where V1 is exact for either ray direction; they would need every curve of the glyph | Not built |
| The rays' mix with a 1/65536 floor (the suspected D3D11 cause) | No difference across renderers from the continuous mix when em comes from `gl_FragCoord` ([The probe's 0.49 difference between renderers](#the-probes-049-difference-between-renderers)) | The continuous mix |
| Band count 8 or 16 against the builder's default (the curve count's square root, up to 16) | With V3: default 8.4 ms, 8 bands 10.4, 16 bands 24 (the pixel's rows meet more bands); rays: 16 bands 2 % faster | The default |
| Backward lists | Rays 18 to 27 % faster on pages (12 px Latin 6.6 to 5.4 ms, 16 px CJK 9.8 to 7.1); V3 7 % | Kept: the builder writes them |
| Quad margin 1 px against 0.75 | Equal within the noise | 0.75 |
| The two rays in one loop | Laptop, 12 px page: 10.2 ms against 6.9 ms as one function called twice ([Curve runs: what the shader does](#curve-runs-what-the-shader-does)) | Deleted |
| `.rays` as a flag in the exact-area program | Laptop, 12 px page: 6.01 to 6.05 ms against 5.30 to 5.34 ms in a program without the exact area; the flag saved 1.5 ms of the 2.2 that a program saves ([The rays alone, on a program of their own](#the-rays-alone-on-a-program-of-their-own)) | A second text program |
| Turned runs on the exact-area program | Laptop, AC, interleaved: a 12 px Latin page turned 15 degrees 5.83 to 6.03 ms against 5.09 to 5.10 ms on the rays program; a 16 px CJK page 6.39 to 6.61 against 5.92 to 5.94 ms ([Curve runs: cost](#curve-runs-cost)) | The rays program, picked by itself |
| Em points from a mirrored `gl_FragCoord` in a target pass | Laptop: a page cached in an RGBA32F target differed from the drawn page by up to 8.6e-6 (Iris Xe) and 7.9e-6 (WARP, SwiftShader); with y-down px in the text program, 0 ([Static text in a target](#static-text-in-a-target)) | The text program works in y-down px |
| A curve run as an instanced draw of its own | Laptop, fullscreen, 500 one-word runs: 4.0 % of frames missed from C, 4 to 7 % in Python, MATLAB and Octave; headless 5.50 ms of GPU and 2634 us of CPU against 2.03 ms and 324 us batched ([Text runs batched](#text-runs-batched)) | Runs of one block batch, up to 16 |
| Paint records as a branch in the text programs | Not measured in a text program. The proxy is an image-program cost: on the Linux desktop's Intel UHD 770 (Mesa iris), headless, 12 full-size 1080p RGBA8 image draws a frame, the row turn chosen per fragment by a second uniform read in every image program cost 13 % (17.30 against 15.28 ms, nearest) and 14 % (18.35 against 16.05 ms, linear). The same turn with the height as a flat input still cost 4 % and 10 % (the row-turn row of [Decisions: images and video](#decisions-images-and-video)) ([How paint records fit](#how-paint-records-fit)) | A third text program; the others keep their text |
| Text as a separate optional binding module | The layout stack adds 1.50 MB to `ysp/_vis.pyd` and to the MATLAB MEX file, 1.98 MB to Octave's (MSVC 19.44, MinGW gcc of Octave 10.1); ANGLE's two DLLs are 8.6 MB ([Text](#text)) | Linked into the core: a separate module saves at most 2 MB and needs another shared table |
| A bundled default font | Not measured: another pin and another license for a default that every Windows machine has ([Text](#text)) | The system's sans font |

### Decisions: noise

| Option | Measured | Decision |
|---|---|---|
| Nested hash keys for NOISE; pcg_hash | The nested form gave 29 % of full-screen frames two rows that were copies (counted over 10000 seeds); PractRand 0.96 (WSL on the laptop) failed it at 256 MB, and pcg_hash at 128 MB on a counter. The index form with triple32 passes 16 GB at the same GPU cost (the laptop's Iris Xe, AC) ([The decision](#the-decision)) | The index form and triple32 |
| Integer simplex against f32 simplex | Laptop, full screen: 1.33 to 1.37 times f32 per octave, under the 1.5 bar ([Integer or float: the harness first](#integer-or-float-the-harness-first)) | Integers, for an exact CPU twin |
| Q12 lattice coordinates and falloff for the integer simplex | Against the same noise in double, one octave, 262144 lattice points: Q12 and a Q12 falloff 2.2e-2 of full scale, Q12 with a Q16 falloff 2.4e-3, Q14 with a Q16 falloff 1.4e-3 ([The integer form](#the-integer-form)) | Q14 coordinates, a Q16 falloff |
| GAUSSIAN noise from a formula on the GPU | Not measured: with a table, the GPU computes no transcendental, so the CPU twin is exact. The table costs 8 % over UNIFORM at 1 px checks (laptop) ([Gaussian noise](#gaussian-noise)) | A table of 65536 quantiles |

### Decisions: render targets, capture and color

| Option | Measured | Decision |
|---|---|---|
| Setup-time passes as a flag on `ygfx_begin()` | Not measured: a pair of calls needs no `yscr_frame` and cannot be confused with a frame's `end()` ([Setup passes](#setup-passes)) | `ygfx_begin_setup()` and `ygfx_end_setup()` |
| Stored PNG for capture | Laptop, 1920 x 1200: 14.7 to 18.5 ms a file against 8.0 to 11.4 ms for PPM ([The file format](#the-file-format)) | PPM only |
| OKLAB on relative XYZ (no black) | A calibration with 0.5 cd/m2 of black under 80 cd/m2 of white: the relative form moved the test's gradient by 5.20e-3; on absolute XYZ the gradient is within 6.98e-7 (Iris Xe), 7.28e-7 (WARP, SwiftShader) of an independent double reference ([Color: what ysp/color.h does](#color-what-yspcolorh-does)) | Absolute XYZ, the black included |

### Decisions: sub-frames and the output stage

| Option | Measured | Decision |
|---|---|---|
| The 16-bit and sub-frame output branches in the 8-bit output program | Linux desktop, RX 6600: the empty frame from GPU p50 0.13 to 0.19 ms to about 0.20 ms ([How sub-frames fit](#how-sub-frames-fit)) | A second output program |
| An RGBA16F scene for MONO_PP and COLOR_PP | Linux desktop, Mesa llvmpipe, `test_gfx`: 64 consecutive M16 codes from 0.9 gave 3 outputs, against 64 from RGBA32F ([How sub-frames fit](#how-sub-frames-fit)) | A 32-bit scene; refused without `GL_EXT_float_blend` |
| A sub-frame as a viewport | Not measured: a viewport does not move `gl_FragCoord`, so each program would take the offset ([How sub-frames fit](#how-sub-frames-fit)) | A scissor and the offset on the CPU |
| An RGBA32F scene for MONO_PP | Linux desktop, RX 6600, held clocks: 1000 gabors 3.42 ms of GPU against 1.30 ms with R32F (RGBA16F 1.29); a blended 128-bit pixel costs 2.3 to 2.9 times a 64-bit one at every size measured ([The cost of the 32-bit scene](#the-cost-of-the-32-bit-scene)) | R32F; COLOR_PP keeps RGBA32F |
| RGBA16F targets and blurs of format 0 under MONO_PP and COLOR_PP | 64 consecutive M16 codes through one came out as 3; RGBA32F costs C48 0.34 to 0.40 ms against 0.20 to 0.23 ms for static content (RX 6600, held clocks) ([The 32-bit scene](#the-32-bit-scene)) | RGBA32F; a caller asks for RGBA16F |
| EXT_texture_norm16 for COLOR_PP | Not tried: it clamps each draw to 0 to 1 before the blend, which drops an ADD stimulus's negative half ([The 32-bit scene](#the-32-bit-scene)) | Left out |

### Decisions: parameter tables

| Option | Measured | Decision |
|---|---|---|
| `values` in a new enum-only struct, or enum rows in `ygfx_params()` | Not measured. A new struct would have no `offset` and no `kinds`, which a loader needs to know that `aperture` is a key of a grating and not of a gabor. Enum rows in `ygfx_params()` break `YGFX_P_COUNT`, the `YGFX_P_*` indices and `ygfx_apply()`, which assume every row is a float: a binding to an enum row would write a float into a `uint16_t` ([The enum table](#the-enum-table)) | `values` as the last field of `ygfx_param`, and a second table `ygfx_enum_params()` |

### Decisions: tests

| Option | Measured | Decision |
|---|---|---|
| A default `test_gfx` with every renderer, every text condition, the hit test at every pixel and single-threaded references | Laptop, Iris Xe, a timing copy of the test on a busy machine: about 17 minutes in all, three renderers of 81 to 103 s each and 206 s of exact text references. Per part: kinds 32 s (`ygfx_hit()` at every pixel, which packs the block each call; ELLIPSE's 1024-point quadrature), truth 37 s (the brute-force distance over 8192 pieces and the inside test at every pixel; the smooth union's 59000 zero-set points), cache 29 s (8 opens without a cache, 3.7 s each), paint and alpha+passes 10 and 7 s (opens without the test's program cache), text 206 s (24 exact references, single-threaded) ([Test time](#test-time)) | The hit test only where it is checked, threaded references, box skipping, the test's program cache, 5 of the 24 text conditions and one renderer by default; `YGFX_TEST_FULL=1` runs every renderer and condition, and no check's arithmetic changes |

## Measurements

Each subsection names its machine, its conditions and the date of its
runs. "The lock" and "the guard" are the measurement lock that keeps
timing runs on the laptop one at a time. "GPU over empty" is the median
of the per-round difference from an empty frame.

### Frame cost

`examples/gfx/bench.c` on the laptop's Iris Xe at 1920 x 1200, RGBA16F
scene, batch 16, runs before 2026-10-06 (the day was not recorded). "GPU" is the time per frame of 120 to 300 frames run back to back
between two `glFinish()` calls; it includes the empty frame's cost. Five
runs, Balanced plan: the batch study's (power state not recorded), the two
scene-format runs (the empty frames of that session on AC), and two final
runs on battery; some rows ran in fewer of them. The bars are the ones the
design proposed against the 16.7 ms frame.

| Workload | CPU mean, us | GPU, ms | Bar | Met |
|---|---|---|---|---|
| empty frame: scene clear + output stage, identity CLUT | 113 to 259 | 0.46 to 1.15 | GPU 1.0 ms, CPU 10 us | GPU in 5 of 7 runs (the two on battery missed: 0.89 and 1.15); CPU no |
| empty frame, CLUT 4096 + ordered dither | 56 to 171 | 0.42 to 1.34 | GPU 1.0 ms | in 4 of 7 runs |
| gabors 256 x 256, x 1 | 182 to 248 | 0.49 to 1.13 | | |
| gabors x 10 | 78 to 189 | 0.57 to 0.62 | | |
| gabors x 100 | 75 to 213 | 1.33 to 1.72 | CPU 100 us | in 1 of 5 runs |
| gabors x 1000 | 196 to 502 | 9.3 to 11.2 | CPU 1 ms, GPU 10 ms | CPU yes; GPU in 4 of 5 runs |
| noise, full screen, GPU hash | 63 to 285 | 0.83 to 1.01 | GPU 1 ms over the empty frame | yes |
| `ygfx_noise_fill()` 1920 x 1200 on the CPU | 8 500 to 26 600, once | | off the frame thread | on the pump |
| noise, CPU R32F upload + draw | 1 708 to 3 259 | 2.99 to 4.79 | CPU 3 ms | in 2 of 3 runs |
| image RGBA8 full frame, upload + draw | 1 450 to 2 782 | 3.49 to 4.21 | CPU 3 ms | mean yes, p99 (4.4 to 5.8 ms) no |

The one bar missed in every run is the CPU time of `end()` for an empty
frame: about 15 GL calls take 56 to 260 us through ANGLE. It was not
broken down further. ysp/screen.h's present call through ANGLE costs 380 to
1230 us on the same machine, so this is the same order. A frame with up to
1000 stimuli still stays under 0.5 ms of CPU for `begin()` to `end()`.

The variation between runs is the machine's: the same binary moved up to
2x between runs, with the power state and another agent's work on the
machine as the likely causes. The runs were not repeated enough to
separate them. In the runs at batch 64 and 256 the GPU rows varied as
much.

### In a real frame loop

`examples/gfx/load.c`, an 800 x 600 window on the panel, the composition
swapchain, the window kept on top, 1 minute each, on battery, before
2026-10-06. Phases from
ysp/screen.h's flip records.

| Load | Flips | Dropped vblanks | Late targets | DRAW p50 / p99, us | UPLOAD p99, us |
|---|---|---|---|---|---|
| nothing (empty frames) | 3554 | 43 | 0 | 188 / 476 | 0.7 |
| 1 gabor | 2565 (1) | 21 | 2 | 286 / 654 | 0.7 |
| 1 gabor, again | 3600 | 1 | 0 | 255 / 590 | 0.6 |
| 100 gabors | 3595 | 5 | 1 | 332 / 788 | 0.8 |

(1) The run ended before its minute; the window was most likely covered or
closed. The rerun below it is complete.

The drops were the system's: no late target came with a DRAW or UPLOAD
phase near the 16.7 ms budget (DRAW p99 under 0.8 ms in every run), and the
empty-frame run had the most drops. screen.md describes the drops of
windowed runs.

### Allocations

MSVC debug build, `gfx_load --allocs` with 100 gabors and 10000 dots,
10 s: 0 C runtime heap calls in the 566 frames after frame 30. The control
(`--allocs-control`, one `malloc` per frame) counted 569. Allocations
inside ANGLE's DLLs are not seen by this hook.

### Dots

`gfx_bench --only dots` on the laptop, 2026-10-06 11:19 to 11:26 (session
B of [Instances: cost](#instances-cost)), 120 frames back to back, GPU per
frame including the empty frame (1.0 to 1.1 ms in the same session):

| Workload | CPU mean, us | CPU p99, us | GPU, ms |
|---|---|---|---|
| dots x 1000, 4 px, upload every frame | 198 | 370 | 0.93 |
| dots x 10000 | 171 | 393 | 1.30 |
| dots x 100000 | 1301 | 1876 | 4.98 |

Bars: 10000, GPU at most 0.5 ms over empty: met (about 0.2); 100000, CPU
at most 2 ms: met; GPU at most 3 ms: missed (about 3.9 over empty).

### Pixel accuracy: basic stimuli

The pixel accuracy tables are the largest errors of the pixel test,
`tests/adapt/gfx_test.c`, on the laptop's renderers (ANGLE on the Iris
Xe, WARP and SwiftShader) and on Mesa llvmpipe (23.2.1 in WSL2 on the
laptop, or 22.3.6 on the Linux desktop where named), 2026-10-05 to
2026-11-18. The values are deterministic for a renderer and a driver.

`tests/adapt/gfx_test.c` renders each stimulus into an RGBA32F scene
(the test seam), reads it back, and compares it with a CPU reference in
double at each pixel center, found through `ygfx_local()`, the inverse
of the coordinate transform. Errors are in scene units (full scale 1).

| Check | Iris Xe (D3D11) | WARP | SwiftShader | llvmpipe | Tolerance |
|---|---|---|---|---|---|
| soft edges (cosine, Gaussian) | 1.69e-5 | 2.93e-6 | 9.49e-5 | 2.40e-6 | 5e-5; SwiftShader 3e-4 |
| hard edges, wrong pixels | 0 | 0 | 0 | 0 | 0 (pixels within 1e-3 px of an edge skipped) |
| `ygfx_hit()` against GPU coverage >= 0.5 | 0 | 0 | 0 | 0 | 0 (same skip) |
| grating, sine | 1.72e-5 | 1.20e-5 | 1.41e-4 | 1.20e-5 | 5e-5; SwiftShader 4e-4 |
| grating, square | 7.15e-6 | 1.22e-6 | 4.73e-5 | 1.16e-6 | 2e-5; SwiftShader 1.5e-4 |
| gabor | 1.23e-6 | 1.11e-6 | 8.77e-5 | 4.85e-7 | 4e-6; SwiftShader 3e-4 |
| dots | 1.47e-5 | 7.70e-6 | 9.49e-5 | 7.70e-6 | 5e-5; SwiftShader 3e-4 |
| images, all eight formats, 1:1 | 2.97e-8 | 2.97e-8 | 7.43e-8 | 7.43e-8 | 2.2e-7 |
| noise against `ygfx_noise_value()` | 0 | 0 | 0 | 0 | 0 (bit for bit) |
| output codes: identity, rounding, CLUT | 0 | 0 | 0 | 0 | 0 |
| ordered dither against the 8 x 8 pattern | 0 | 0 | 0 | 0 | 0 |
| noise dither, mean minus target, in codes, 32768 draws | -0.0029 (the renderer was not recorded) | | | | 0.01 (4 SD) |
| two gabors against the sum of each alone | 1.19e-7 | 1.19e-7 | 1.19e-7 | 1.19e-7 | 4e-7 |
| user shader against the built-in grating | 0 | 0 | 0 | 0 | 1e-6 |
| anchor moved with the position | 0 | 0 | 0 | 0 | 1e-6 |
| batched against one draw each | 0 | 0 | 0 | 0 | 0 |

Each tolerance is about 3x the largest error measured on a renderer of
its kind. SwiftShader's transcendentals are about ten times coarser than
the others' and get their own column. The design's probe had put SwiftShader's
`cos` error at 1.9e-4; with the point from `gl_FragCoord`, the largest
grating error is 1.4e-4.

Calibration checks, against published values:

| Check | Reference | Measured | Tolerance |
|---|---|---|---|
| sRGB primaries and D65 to XYZ | IEC 61966-2-1:1999, the printed matrix | max 3.9e-5 | 1.2e-4 |
| CLUT of a display with sRGB's transfer function | sRGB's encoding | 1.3e-3 from 17 levels, 3.6e-5 from 64 | 4e-3, 1.1e-4 |
| cone fundamentals, embedded | CVRL `linss2_10e_1.csv`: all 441 rows compared once; spot rows in the test | equal to float rounding | 1e-7 relative |
| RGB to LMS of Psychtoolbox's `B_monitor` | `T_cones_ss2 * B` in MATLAB R2023a | 1.3e-8 relative | 1e-6 |
| DKL matrix | Psychtoolbox's `ComputeDKL_M.m`, background RGB (0.4, 0.5, 0.3) | 3.1e-8 relative | 1e-6 |
| DKL unit axes as RGB increments | the same | 6.8e-8 relative | 1e-5 |
| axis isolation | algebra: L-M keeps S and luminance, S keeps L and M | under 1e-6 relative | 1e-5 |

Psychtoolbox's `T_cones_ss2.mat` equals CVRL's table to 1e-13. The MATLAB
script resampled `B_monitor` (380 to 780 nm at 5 nm) linearly onto 1 nm,
as the header does. Its numbers are constants in the test.

### Pixel accuracy: strokes, masks, sprites, groups, targets

The same method as the table above: an RGBA32F scene read back against
a CPU reference in double at each pixel center. ANGLE rows: the Docker
copy and Electron v38.8.6's copy gave the same numbers. llvmpipe: Mesa
23.2.1 in WSL2.

| Check | Iris Xe (D3D11) | WARP | SwiftShader | llvmpipe | Tolerance |
|---|---|---|---|---|---|
| strokes, soft edges: 6 shapes x 3 alignments x 2 edges x 2 angles x both joins, ring dots, a 1 px band | 1.62e-5 | 9.12e-6 | 9.53e-5 | 8.59e-6 | 5e-5; SwiftShader 3e-4 |
| strokes, hard edges, wrong pixels | 0 | 0 | 0 | 0 | 0 (pixels within 1e-3 px of a band edge skipped) |
| `ygfx_hit()` on strokes against GPU coverage >= 0.5 | 0 | 0 | 0 | 0 | 0 (same skip) |
| alignments by hand, MITER corner pixels, bevels (polygon past its limit, RECT and CROSS below 1.414) against the CPU form | 0 | 0 | 0 | 0 | 0 |
| MASK_TEX (fill and stroke, scale 1 and 2, turned) against the CPU's bilinear of the same texture | 1.42e-5 | 1.16e-5 | 9.53e-5 | 1.10e-5 | 5e-5; SwiftShader 3e-4 |
| sprites, nearest: wrong texels; bleed from a neighbor (nearest and linear) | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0 |
| sprites, linear, against the CPU's clamped bilinear | 7.77e-7 | 7.77e-7 | 8.36e-7 | 8.36e-7 | 2.5e-6 |
| tint: color, modulation and ADD images against exact products | 4.18e-8 | 4.18e-8 | 6.26e-8 | 6.26e-8 | 2e-7 |
| group members against the same stimuli placed alone | 5.96e-8 | 5.96e-8 | 5.96e-8 | 5.96e-8 | 2e-7 |
| `ygfx_hit()` through a group | 0 | 0 | 0 | 0 | 0 |
| shapes through a target against direct drawing | 0 | 0 | 0 | 0 | 0 (bit for bit) |
| target row order, clear, persistence, RGBA8 codes | 0 | 0 | 0 | 0 | 0 |
| 30 gabors through an RGBA16F target and ADD against direct drawing | 2.78e-4 | 2.78e-4 | 1.46e-4 | 2.78e-4 | 8e-4 (half precision of the increments) |
| output codes through a target with a CLUT against direct drawing | 0 | 0 | 0 | 0 | 0 |
| scene rgb and codes, OVER with alpha against OVER that keeps the destination's alpha | 0 | 0 | 0 | 0 | 0 (bit for bit) |
| output codes after a present callback that changes GL state | 0 (control: 901) | 0 (901) | 0 (901) | 0 (901) | 0 |
| refusals (MITER on a curve and a concave polygon, a non-uniform mask fit, a target sampled in its own pass), the pass limit, a new context | all | all | all | all | all |

CPU only: `ygfx_sdf_from_mask()` equals brute force at every texel of
20 random masks (exact: both are square roots of the same integers), and
is within 0.49 texel of an analytic disc (bound 0.75, from the mask's half
diagonal of 0.71).

### Pixel accuracy: the vector program

`tests/adapt/gfx_test.c`, the same method: an RGBA32F scene,
read back, against a CPU reference in double at pixel centers. The parts
`v0.3 kinds` (243 stimuli: every kind, fill and the three strokes, soft
and hard, two angles), `v0.3 truth`, `v0.3 fx`, `v0.3 paint` and `v0.3
msdf`. Largest |error| of full scale; the tolerance is about 3 times the
worst renderer's error, with SwiftShader in its own column where it needs
one.

| Check | Tolerance (SwiftShader) | Iris Xe | WARP | SwiftShader | llvmpipe |
|---|---|---|---|---|---|
| kinds, soft, against the CPU form | 5e-5 (3e-4) | 1.7e-5 | 8.2e-6 | 9.6e-5 | 8.2e-6 |
| the same with dashes or trim | 1.5e-3 (1e-2) | 4.0e-4 | 4.0e-4 | 2.5e-3 | 5.8e-5 |
| hard pixels wrong; `ygfx_hit()` wrong | 0 | 0 | 0 | 0 | 0 |
| exact kinds against F(brute-force Euclidean d) | 6e-5 (3e-4) | 4.3e-6 | 4.9e-6 | 4.9e-6 | 4.9e-6 |
| the CPU form's distance against brute force | 1e-3 px | 9.4e-6 px | (CPU) | | |
| QBEZIER chords: coverage; distance | 2e-3; 0.0055 px | 1.3e-3; 0.0050 px | same | same | same |
| a dash pattern moved by one period against unmoved | 2e-3 (2e-2) | 3.1e-6 | 1.6e-5 | 1.6e-5 | 1.6e-5 |
| dash count on a circle; trim 0..1 against none | 0 wrong | 0 | 0 | 0 | 0 |
| effects in one pass against the layers drawn by the CPU | 5e-5 (3e-4) | 1.9e-5 | 5.7e-6 | 1.2e-4 | 5.7e-6 |
| EXACT_BLUR shadow against the erf product | 5e-5 (3e-4) | 1.5e-7 | 1.7e-7 | 1.7e-7 | 1.7e-7 |
| MULTIPLY against the product | 2e-7 | 4.8e-8 | 4.8e-8 | 4.8e-8 | 4.8e-8 |
| extension blocks batched with basic stimuli, against single draws | 0 | 0 | 0 | 0 | 0 |
| paint RGB | 2e-6 | 1.2e-6 | 1.2e-6 | 6.4e-8 | 3.0e-7 |
| paint OKLAB, against Ottosson's matrices through the calibration | 2e-5 (1e-4) | 1.8e-6 | 1.8e-6 | 9.2e-7 | 9.5e-7 |
| paint DKL_POLAR, against `ygfx_cal_dir_dkl()` | 1e-4 (1e-3) | 1.5e-5 | 6.3e-6 | 1.6e-4 | 1.3e-6 |
| paint VERTEX, against barycentric | 2e-5 | 1.2e-7 | 1.1e-7 | 1.1e-7 | 1.1e-7 |
| MSDF against the CPU's bilinear median | 5e-5 (3e-4) | 3.5e-6 | 3.5e-6 | 3.5e-6 | 3.6e-6 |
| a glyph run against the same glyphs drawn alone | 1e-5 | 0 | 0 | 0 | 0 |
| refusals (range rule, MSDF with ROUND joins, blend on a modulation, ...) | all | all | all | all | all |

The dashes' error is the arc length's float error at a dash end, where
the coverage across s is steep; it is largest on SwiftShader. The MSDF
test atlas has different values per channel (R = v, G = v + 0.2, B = v -
0.15) so a mean in place of the median fails.

The CPU half also checks the parameter tables, `ygfx_bind.field` (all
or nothing), and Oklab's white (L = 1, a = b = 0 within 1e-3 through a
nominal sRGB calibration). Two development seams: `YGFX_TEST_PARTS`
runs named parts, `YGFX_TEST_VERBOSE` prints the worst pixels.

On Mesa llvmpipe on the Linux desktop (gcc 12.2, 2026-11-06), with paths
packed from the center of their box and two more paths off the center
(261 stimuli): the kinds' soft-edge maximum 7.89e-6, dashes and trim
8.13e-5 (the float rounding of points packed from another origin; the
tolerances are 5e-5 and 1.5e-3), hard and hit wrong 0.

### Pixel accuracy: kind-specialized programs

`vspec` (GL, each renderer): 117 stimuli, each drawn alone twice. The
first draw keeps the generic program (the area rule set out of reach),
and the second takes the program that the rule picks (the rule set to
0). The RGBA32F scenes are compared bit for bit, and the program that
each draw took is compared with the program that its case expects. The
stimuli, for each of three edges (COSINE, GAUSSIAN, HARD): RRECT fill,
the three stroke alignments, offset, opacity and gate, in a turned and
scaled group, zero radii; a dashed or trimmed CIRCLE with snap, offset,
the three caps, in a group; compounds of CIRCLEs with every operation,
an onion primitive, a desc onion, an offset, a stroke and every effect;
the cases that must stay generic (paint, effects on one primitive, a
dashed RRECT, a compound with an RRECT in it, every other vector kind
filled and dashed). Then the area rule (a 40 x 30 RRECT stays generic, a
140 x 90 one does not, with the rule at 10000 px) and an element array.

| Check | Iris Xe | WARP | SwiftShader | Tolerance |
|---|---|---|---|---|
| values that differ between the generic and the picked program | 0 | 0 | 0 | 0 |
| draws on the wrong program | 0 | 0 | 0 | 0 |
| draws on each specialized program (RRECT, dashed CIRCLE, compound) | 15, 15, 12 | 15, 15, 12 | 15, 15, 12 | each above 0 |
| area rule, element array | 0, 0 wrong | 0, 0 | 0, 0 | 0 |

### Pixel accuracy: images

| Check (`v0.10.5 gray`, RGBA32F scene, black background) | Iris Xe (D3D11) | WARP | SwiftShader | Tolerance |
|---|---|---|---|---|
| R8 and RG8 with the SRGB and GAMMA22 transfers, 128 texels each (every code once across the two R8 cases), against the formula; RG8 alpha over black | 2.2e-7 | 1.6e-7 | 5.1e-7 | 2e-6 |
| Refusals: BT.709 primaries on R8 (by its own message); an encoding on R16UI; an encoded R8 as a modulation; as coverage. Control: as a color image | 5 of 5 | 5 of 5 | 5 of 5 | all |

Mesa llvmpipe (WSL2, gcc 11.4 `-O2 -Wall -Wextra -Werror`): 5.1e-7 and
5 of 5.

A target cleared to 0.3 in RGBA16F holds 0.29980 on D3D11 (hardware and
WARP), rounded down, and 0.30005 on SwiftShader, the nearest half float,
so a user-shader check that samples it reads the texel back for its
expected value: a fixed value failed on SwiftShader by 6.1e-5.

Rows bottom first and shared textures, `v0.21 rows+shared` (Mesa
llvmpipe headless on the Linux desktop, GCC 12.2, 2026-11-18):

| Check | Result |
|---|---|
| Bottom-first imports written with raw GL (RGBA8 straight alpha as color, modulation, ADD and two instances; RGBA8 with an sRGB encoding, also instanced; R8 as coverage; NV12 37 x 23 with interpolated chroma and 38 x 24 with replicated chroma), each nearest and linear at 1:1, 3 x 3, 2.5 x 1.75 and a source rectangle, against the top-first texture of the same image | 80 of 80 scenes equal bit for bit |
| A 1:1 nearest draw against the codes (rgb x alpha over black) | within 1.43e-7 |
| `AUTO` and `TOP_DOWN` imports of top-first rows against today's texture | 16 of 16 equal |
| `AUTO` of bottom-first rows | 8 of 8 scenes differ: the check sees a turn |
| A second EGL context that shares the gfx's paints two shared textures by scissored clears, a fence, `glWaitSync()` in the gfx's context, one stimulus rebound to each in turn, 4 frames for each storage | `GL_RGBA8`: the codes exactly (within 7.4e-8), equal bit for bit to the gfx's own upload; `GL_SRGB8_ALPHA8`: the producer's codes exact, the decode within 1.19e-3 of the formula |
| Refusals: `rows` 3, a bottom-first mask and user texture, a shared RGBA16F, sRGB with an encoding, `rows` 3, w 0, no `out` | 8 of 8 |
| CPU half: the null backend has no `texture_native`; a version 6 table refused; a version 4 table's `texture_native` never called | pass |

### Pixel accuracy: video

`v0.4 video`, an RGBA32F scene against a double reference built from the
definitions (H.273's matrices and ranges, the transfers' formulas, the
luma equation for green, chroma weights from the siting), none of the
header's arithmetic. Frames of 36 or 37 x 23 or 24 texels (odd and even),
random codes with some 0 and 255 (out of range for LIMITED, so the clamp
is exercised).

| Check | Iris Xe | WARP | SwiftShader | Tolerance |
|---|---|---|---|---|
| NV12 and I420 x 3 matrices x 2 ranges x 3 sitings x 2 chroma filters, 1:1 (72) | 2.7e-7 | 3.1e-7 | 3.0e-7 | 1e-6 |
| each transfer (DEVICE, BT1886, SRGB, LINEAR, GAMMA22) | 4.4e-7 | 6.6e-7 | 7.5e-7 | 2e-6 |
| linear sampling at 2.5x | 6.2e-6 | 5.8e-6 | 5.5e-6 | 2e-5 |
| one plane's rectangle, then all planes, updated | 5.1e-7 | 6.6e-7 | 6.3e-7 | 2e-6 |
| BT.709 and BT.2020 primaries through a calibration (EDID chromaticities, nominal) | 1.1e-6 | 1.3e-6 | 9.8e-7 | 4e-6 |
| TRC_DEVICE: the 256 gray codes through a non-identity CLUT | 0 wrong | 0 wrong | 0 wrong | 0 |
| rebind: the other's texels, its own, its own after the other is freed | 5.1e-7 | 5.0e-7 | 6.3e-7 | 2e-6 |
| GL import of a texture's planes (the source survives the import's free) | 5.1e-7 | 5.0e-7 | 6.3e-7 | 2e-6 |
| D3D11 NV12 import, slice 1 of an array on ANGLE's device | 5.1e-7 | 5.0e-7 | (no D3D11) | 2e-6 |
| NV12 from a second D3D11 device by an NT handle and a keyed mutex | 5.1e-7 | 5.2e-7 | | 2e-6 |
| the same by a legacy shared handle, after the producer's flush and an event query | 5.1e-7 | 5.2e-7 | | 2e-6 |
| refusals (no encoding; primaries without a calibration; siting NONE on 4:2:0; texture_update on a planar texture; a video as a modulation; rebind across formats) | 6 of 6 | 6 of 6 | 6 of 6 | all |

### Pixel accuracy: instances

`v0.4 inst`: each element against the same stimulus drawn alone, which
the test composes itself (a one-point group at the element's anchor with
its scale and turn, the fields applied); an RGBA32F scene, largest
difference of full scale:

| Template | Iris Xe | WARP | SwiftShader | Tolerance |
|---|---|---|---|---|
| gabor, every field (dir from the palette); two arrays in one frame | 8.3e-7 | 8.3e-7 | 8.3e-7 | 3e-5 |
| grating in a cosine-edged circle; noise | 2.9e-6 | 3.4e-6 | 3.3e-6 | 3e-5 |
| stroked CROSS (shape program); vector RRECT with an offset | 9.5e-7 | 1.0e-6 | 1.0e-6 | 3e-5 |
| linear image tinted by the palette | 9.5e-7 | 9.5e-7 | 9.5e-7 | 3e-5 |
| USER at scale 0.5 to 1.5, turned, about an anchor at (0.3, 0.6) | 9.1e-6 | 9.2e-6 | 9.1e-6 | 3e-5 |
| palette: integer entries (bit for bit); fractions against double | 0 wrong; 1.1e-7 | 0; 1.1e-7 | 0; 1.1e-7 | 0; 2e-7 |
| `ygfx_hit_index()` against the GPU: 16 overlapping turned and scaled rects, one with gate 0 | 0 of 24712 wrong (4 ties) | same | same | 0 |
| bindings: a template field, one element's field | 0 wrong | | | |
| refusals: a DOTS template, PHASE on a shape, COLOR without a palette, SCALE on NOISE, a template with extension blocks, more than max_instances, 9000 + 9000 elements in one frame | 8 of 8 | 8 of 8 | 8 of 8 | all |

### Pixel accuracy: the draw order

`v0.4 order`: each frame drawn in call order (the seam `no_reorder`) and
reordered; the scene (RGBA32F) and the output codes (ordered dither)
compared bit for bit.

| Scene | Frames | Differed |
|---|---|---|
| sparse grids of 160 stimuli of five kinds (gabor, soft circle, RRECT, grating, linear image), turned | 3 | 0 |
| dense: 400 at random places, most overlapping | 3 | 0 |
| a draw that moves past two batches to join an earlier run, and one that may not pass a gabor three draws back | 1 | 0 |
| a Gaussian-edged circle next to an RRECT, the quads from overlapping by 6.5 px to apart by 2.5 px | 9 | 0 |
| an RRECT 40 x 40 at 45 degrees whose corner meets a circle's fringe, a copy of it far away | 4 | 0 |

On all three renderers; 520 to 559 draw calls saved over the 20 frames.
The two-batch move is checked by count: 7 draws become 5, not 4.

### Pixel accuracy: setup passes

| Check (each renderer) | Iris Xe | WARP | SwiftShader |
|---|---|---|---|
| a page (12 test glyphs at 12 px) in a setup pass against in a frame: the RGBA32F targets | equal | equal | equal |
| the two targets composited 1:1 into the scene | equal | equal | equal |
| a blur (RGBA16F, sigma 2.5) applied in a setup pass against in a frame: the results | equal | equal | equal |
| the frame after a setup pass against the same frame before it: scene; output codes | 0; equal | 0; equal | 0; equal |
| frames counted by setup passes | 0 | 0 | 0 |
| refusals | 9 of 9 | 9 of 9 | 9 of 9 |

### Pixel accuracy: curve runs

`v0.6 text`: the test-local builder (tests/adapt/gfx_cset_build.h)
makes 12 glyphs from contours: a rect, the square with a hole, a circle of
8 quadratics with its extrema inside curves (so that a ray near an extremum
meets one curve twice), two overlapping rects (nonzero and even-odd), a pentagram
(nonzero and even-odd), thin stems of 0.3 and 0.8 px at 12 px per em, a
flat ellipse with a slanted bar, a CJK-like grid of overlapping strokes, a
ring far from the origin (60 em, where f16 holds 0.03 em), and a rect with
a degenerate curve. The reference is the exact box coverage of each pixel
in double: scanlines in y by adaptive Gauss-Kronrod 7-15, split at every
curve end, y extremum and crossing of the pixel's sides; each scanline's
covered length from the exact roots with the fill rule on its integer
winding. Conditions: 8, 12, 24 and 48 px per em, rotations 0, 15 and 45
degrees (each item's ori), two subpixel offsets.

| Check | Iris Xe | WARP | SwiftShader | Tolerance |
|---|---|---|---|---|
| exact area, resolved glyphs, rotation 0, largest error | 1.78e-5 | 1.78e-5 | 1.78e-5 | 5e-5 |
| rays, mean edge error, worst rotation, 8 / 12 / 24 / 48 px | 0.0285 / 0.0192 / 0.0091 / 0.0037 | same | same | 0.035 / 0.024 / 0.012 / 0.005 |
| with exact area | 0.0275 / 0.0180 / 0.0089 / 0.0036 | same | same | the same |
| largest edge error (corners, self-intersections) | 0.557 | 0.557 | 0.557 | 0.6 |
| largest error off the edges (a half-plane past an acute corner) | 0.254 | 0.254 | 0.254 | 0.3 |
| against the Iris Xe, pixel by pixel | | 6.5e-5 | 1 pixel 0.087, the rest under 1e-3 | 3 pixels above 1e-3 |
| the rays against their CPU form in double, every glyph at 24 px | 5.0e-5 | 9.1e-6 | 9.1e-6 | 1e-3 |
| items alone against one run; copied items against a buffer | 0 | 0 | 0 | 0 |
| a glyph added at run time against one made at make | 0 | 0 | 0 | 0 |
| a run through an RGBA16F target against the scene | 4.9e-4 | 4.9e-4 | 2.5e-4 | 1e-3 |
| palette: integer entries (aliased); fractions | 0 wrong; 0 | 0; 0 | 0; 0 | 0; 2e-7 |
| `ygfx_hit()` against aliased coverage; the topmost item | 0 of 64000; 0 | 0; 0 | 0; 0 | 0 |
| a 0.005 px move: exact area; rays on a circle (turned 15 and 45) | 0.0079; 0.0375 | same | same | 0.02; 0.05 |
| a 0.005 px move: rays past a corner (reported) | 0.4385 | 0.4385 | 0.4385 | none |
| refusals (no set, size 0, an edge profile, a stroke, a glyph id not an integer or past the table, COLOR without a palette, make and add inside a frame, a run as a template, a wrong version, an add past the room) | 12 of 12 | 12 of 12 | 12 of 12 | all |

The CPU half: the test vector bit for bit; 17 faults, each refused with the
glyph or word named; the CPU winding against a brute-force winding (the
quadratic formula with half-open intervals, none of the header's
arithmetic) at 195296 points over 12 glyphs, 4 band counts, with and
without backward lists: 0 wrong. Of these, 3296 lie on the row of a curve's
endpoint, where the header's rule (on the ray is not above) must equal the
winding just past the row.

A page cached in a target against the same run drawn, every value:

| Cached against drawn, every value | Iris Xe | WARP | SwiftShader |
|---|---|---|---|
| RGBA16F target, RGBA16F scene, over black | 0 | 0 | 0 |
| RGBA32F target, RGBA32F scene | 0 | 0 | 0 |
| RGBA32F target, RGBA16F scene, over gray | 0 | 0 | 0 |
| RGBA16F target, RGBA16F scene, over gray | 4.88e-4 (one f16 step) | 0 | 4.88e-4 |

The rays program picked by the rule, against the exact-area program (test
seam `ygfx__text_auto = 0`):

| Run | Iris Xe | WARP | SwiftShader |
|---|---|---|---|
| run turned 15 degrees | 0 (rays program) | 0 | 0 |
| items turned 7 to 128 degrees (`YGFX_I_ORI`) | 0 (rays program) | 0 | 0 |
| one item on 90 degrees, the others turned | 0 (exact-area program) | 0 | 0 |
| aliased, not turned | 0 (rays program) | 0 | 0 |
| turned items in a buffer | 0 (exact-area program) | 0 | 0 |
| draws on the program the rule does not name | 0 | 0 | 0 |

### Pixel accuracy: blur

`v0.6 blur`: a rect on whole pixels (its point samples are its box
coverage) drawn into the layer, blurred, read back from the result,
against the exact blurred rect at pixel centers (a product of erf
differences).

| Format, source | sigma 0.5 | 1 | 2 | 4 | 8 | 16 |
|---|---|---|---|---|---|---|
| RGBA32F, 1x | 0.204 | 0.0313 | 0.0087 | 0.0022 | 5.4e-4 | 1.5e-4 |
| RGBA32F, 2x | 0.038 | 0.0076 | 0.0021 | 5.4e-4 | 1.4e-4 | 3.8e-5 |
| RGBA16F and R16F, 1x | 0.203 | 0.0310 | 0.0082 to 0.0087 | 0.0019 to 0.0024 | 8.7e-4 to 9.1e-4 | 5.9e-4 to 7.8e-4 |
| RGBA16F and R16F, 2x | 0.037 to 0.038 | 0.0071 to 0.0081 | 0.0019 to 0.0022 | 8.1e-4 to 9.8e-4 | 5.3e-4 to 9.6e-4 | 4.5e-4 to 8.6e-4 |

The same on the three renderers to 2 digits (the 16-bit rows vary by
renderer within the ranges given). They reproduce the probe's table
(docs/text_probe.md): 1x f32 0.20, 0.040, 0.0089, 0.0017, 6.1e-4, 1.4e-4;
2x 0.023, 0.010, 0.0034, 5.7e-4, 1.4e-4, 3.1e-5. The tolerances are about
1.25 times these rows. Also: an R16F result drawn as tinted coverage
against its own values, 2.4e-8; a rect at the layer's corner, sigma 4,
against the exact blur on an empty plane, within the interior's error; 9
refusals of 9 (format RGBA8, supersample 3, apply outside a frame, sigma
below the box's SD, sigma 40, make inside a frame, apply inside a target
pass, the 16 passes).

### Open time

The probe's 2.8 ms for eleven loads became 11 to 31 ms for the whole open
(scene, CLUT, buffers, eleven loads). The table: fresh processes, five
rounds interleaved (none, cold, warm), the lock held, the laptop,
2026-10-06, AC; 11 programs.

| Renderer | No cache | Cold (empty cache, stores) | Warm |
|---|---|---|---|
| Iris Xe | 2410 to 4569 ms | 2289 to 4678 ms | 11.4 to 22.3 ms |
| WARP | 1808 to 2666 ms | 1829 to 2541 ms | 17.8 to 30.7 ms |
| SwiftShader | 42 to 80 ms | 155 to 176 ms | 4.0 to 4.4 ms |

What a cold open adds, timed inside open (the reads of the binaries and
the stores), three runs each: an in-memory cache 1.3 to 2.6 ms on the Iris
Xe; the file cache 39 to 121 ms (eleven files). Bar: a cold open at most
5 % slower than none: met (at most 121 ms of 2.3 s or more). SwiftShader
pays more (133 to 347 ms): reading a binary back makes ANGLE's Vulkan
backend build what it would otherwise build at the first draw.

A second session (2026-10-06 11:19 to 11:26, AC; a build ran during
rounds 2 and 4) gave 2346 to 5287 ms without a cache, 2218 to 7590 ms
cold and 11.5 to 35.0 ms warm on the Iris Xe; the stores took 32 to 120
ms of a 2.2 s or longer open.
Across the two sessions, an open without a cache took 2.3 to 5.3 s on the
Iris Xe, and a warm one 11 to 35 ms.

Mesa 25.2 llvmpipe (LLVM 20.1.2) in WSL2 on the laptop, gcc 13.3 -O2,
2026-10-06: a warm open took 80 ms against 54 ms cold (under ASan 101
against 92 ms; one run each); the cause is not known. Mesa llvmpipe in
WSL2 (gcc 11.4) with `XDG_CACHE_HOME` set to a private folder:
`gfx_bench --device llvmpipe --open-only` opened in 244 ms (14 programs
compiled and stored), then in 42 ms (14 loaded).

Each vector program alone on the laptop, compiled and linked with a
comment that defeats ANGLE's memory cache (2026-10-06 16:19, AC, a file search
running), three times; then loaded from its binary three
times:

| Program | Compile and link, ms | Binary, KB | Load, ms |
|---|---|---|---|
| generic vector program | 11658, 15112, 15084 | 110 | 2.1, 1.0, 0.9 |
| PLAIN RRECT | 294, 268, 299 | 23 | 0.5, 0.4, 0.4 |
| ALONG CIRCLE | 445, 424, 452 | 28 | 0.6, 0.6, 0.5 |
| FOLD CIRCLE | 713, 683, 768 | 32 | 0.4, 0.4, 0.3 |

Started together, as `ygfx_open()` starts its programs (16:39, AC):

| Programs | Wall time, ms (three runs) |
|---|---|
| generic alone | 10524, 5856, 6983 |
| the three specialized | 1305, 1119, 1470 |
| generic and the three specialized | 7506, 7455, 6632 |

The generic program is the long pole; the three others compile beside
it.

### What the first use costs

All runs: the laptop (Iris Xe, Docker's ANGLE 2.1.23876), AC, the guard
held, fullscreen on the composition swapchain, the window in front,
2026-10-09. The probe (`C:\tmp\psy-work\settle\gfxwarm.c`, not in the
repository) opens a screen and a gfx, makes 19 stimuli of every kind, then
draws each kind alone for 1 frame (cold) and 3 more frames (warm), with 2
empty frames between kinds. Each process is fresh. "No cache" passes no
program cache; "cold cache" an empty folder (the run stores every
program); "warm cache" the folder a cold run filled. 5 rounds.

Setup calls, ms (minimum to maximum):

| Call | No cache | Cold cache | Warm cache |
|---|---|---|---|
| `ygfx_open()` (14 programs) | 2216 to 2409 | 2237 to 2370 | 11.2 to 18.1 |
| first `ygfx_cset_make()` (the text program) | 451 to 486 | 446 to 491 | 1.1 to 1.9 |
| a second `ygfx_cset_make()` | 0.17 to 0.25 | 0.18 to 0.26 | 0.20 to 0.34 |
| first `ygfx_crun()` with `.rays` (its program) | 160 to 168 | 162 to 188 | 0.7 to 1.2 |
| `ygfx_instances()`, gabor and shape (each a program) | 121 to 150 | 124 to 151 | 0.8 to 1.6 |
| `ygfx_pipeline()` | 137 to 162 | 144 to 156 | 0.6 to 1.0 |
| first `ygfx_blur_make()` | 13.5 to 14.6 | 15.3 to 17.3 | 1.5 to 2.5 |

Texture uploads, every condition (15 runs), ms including a `glFinish()`:
512 x 512 RGBA8, the first 1.2 to 2.1, the second 0.8 to 1.2; 1920 x 1200
RGBA8 2.4 to 4.3; `ygfx_texture_update()` of 1920 x 1200, the first 2.1 to
3.0, then 2.0 to 2.4.

The first frame of each program costs CPU in `ygfx_end()`: ANGLE makes the
program's D3D shader objects at its first draw, from a cache entry too.
`ygfx_end()` of the cold frame, ms; a warm frame's whole draw, end and
`glFinish()` is 1.2 to 4.3 ms:

| Kind | No cache | Warm cache | Warm cache, after `ygfx_prime()` |
|---|---|---|---|
| SHAPE circle (the first kind drawn) | 2.7 to 3.3 | 5.8 to 8.6 | 0.10 to 0.17 |
| GRATING | 2.5 to 3.3 | 2.7 to 3.2 | 0.11 to 0.17 |
| instanced gabor, 400 | 4.7 to 5.9 | 5.7 to 7.1 | 0.12 to 0.14 |
| instanced shape, 400 | 5.1 to 5.6 | 5.9 to 7.5 | 0.10 to 0.17 |
| USER pipeline | 2.5 to 3.9 | 3.1 to 3.4 | 0.09 to 0.11 |
| curve run, exact area | 4.5 to 5.4 | 5.5 to 10.5 | 0.15 to 0.16 |
| curve run, `.rays` | 4.3 to 5.1 | 5.4 to 12.9 | 0.10 to 0.42 |

A kind whose program was already drawn costs nothing more (NOISE SIMPLEX
after NOISE UNIFORM, a second image, the blur's image draw: 0.1 to 0.3
ms). With no cache, the first process of the session also had first draws
of 14 to 27 ms in `glFinish()` (the first shape, both instanced kinds, the
exact-area text), and dropped 4 frames; later processes did not.

The prime itself, 12 runs (no cache, cold and warm cache): 20 programs in
63.4 to 73.4 ms. Frames drawn after it are bit-identical to frames drawn
before it (`gl_v11_prime` in the test). The prime moves 2.5 to 12.9 ms
per program out of the first trials.

### The open started in the screen's hook

The laptop (Iris Xe, ANGLE 2.1.23876), on battery, the guard held, the
session unlocked and the display on, 2026-10-10; 10 opens per row,
interleaved; the probe and the conditions are in docs/screen.md. ms from
the `yscr_open()` call until `ygfx_open()` returned, median (range):

| Configuration | Cache | One after the other | Start in the hook | `ygfx_open()` after `yscr_open()`, hook |
|---|---|---|---|---|
| COMPOSITION window | cold | 5374 (5184 to 5614) | 3405 (3266 to 3588) | 886 (740 to 1068) |
| DXGI_FLIP window | cold | 5396 (5263 to 5609) | 3407 (3301 to 3685) | 880 (776 to 1156) |
| COMPOSITION fullscreen | cold | 3852 (3794 to 3971) | 3468 (3335 to 3636) | 2668 (2522 to 2830) |
| DXGI_FLIP fullscreen | cold | 3887 (3629 to 4145) | 3459 (3241 to 3626) | 2794 (2579 to 2972) |
| COMPOSITION window | warm | 2546 (2540 to 2554) | 2520 (2517 to 2530) | 0 |
| DXGI_FLIP window | warm | 2553 (2549 to 2560) | 2524 (2517 to 2532) | 0 |
| COMPOSITION fullscreen | warm | 805 (759 to 905) | 781 (762 to 828) | 0 |
| DXGI_FLIP fullscreen | warm | 717 (671 to 853) | 666 (648 to 741) | 0 |

The same on AC (the laptop was plugged in later the same morning), cold
cache, 5 opens per row, interleaved:

| Configuration | One after the other | Start in the hook | `ygfx_open()` after `yscr_open()`, hook |
|---|---|---|---|
| COMPOSITION window | 4832 (4712 to 5027) | 2567 (2561 to 2572) | 38 (36 to 52) |
| DXGI_FLIP window | 4787 (4733 to 4815) | 2567 (2561 to 2572) | 41 (34 to 44) |
| COMPOSITION fullscreen | 2908 (2901 to 3257) | 2466 (2447 to 2638) | 1780 (1762 to 1970) |
| DXGI_FLIP fullscreen | 2865 (2774 to 2989) | 2459 (2383 to 2619) | 1890 (1815 to 2035) |

The start took 9 to 48 ms in the hook. The compiles took 2.2 to 2.3 s on
AC and 2.8 to 3.2 s on battery: on AC a window's end within 0.04 s of its
2.5 s minimum, on battery 0.9 s after it. Without the extension (a test seam), the hook
gave the times of one after the other (docs/screen.md, "Without parallel
compile").

### Priming in the trial examples

The question: does `ygfx_prime()` change the first frames of the trial
examples? The 13 `trial_*.c` and `gfx_trial` were measured without the
call and with it.

Conditions: the laptop (i7-1360P, Iris Xe, ANGLE D3D11-32.0.101.7088,
the internal panel at 60 Hz), MSVC Release, AC, 2026-10-10, each session
under the measurement lock (load 5 to 11 % at the start). Three programs, built from instrumented copies (the
repository's sources unchanged; the patch script is
`C:\tmp\psy-work\docsfix\prime\patch.py`, not in the repository):
an environment variable adds the `ygfx_prime()` call after the stimuli
are made (in `gfx_trial` it makes its own call optional), a file program cache in a
given folder, the CPU time of each `ygfx_end()` and every flip record.
`trial_keyboard` and `trial_stroop`: `--reps 1`, no responses (every trial
times out), the first 480 frames (8 s), fullscreen and windowed.
`gfx_trial`: windowed (it has no fullscreen option), its whole 1.3 s run.
Cache: none (the trial examples' default), cold (an empty folder each
run) or warm (a folder filled before the session). Each round runs every
condition once, interleaved; 3 rounds (`gfx_trial`: 5). A first session
was discarded: its later runs had flip records flagged OCCLUDED (the
window was hidden) and ran at about 16 frames a second; no run below has
an OCCLUDED record.

What each program draws first: `trial_keyboard` the fixation cross
(SHAPE) at frame 0, then the circle or square and the feedback ring, all
SHAPE. `trial_stroop` the block's banner (curve runs) at frame 0, and the
first fixation cross (SHAPE) at frame 88 to 90, the first trial's first
frame. `gfx_trial` the cross at frame 0 and the grating at frame 29 or 30.

`ygfx_end()` of a kind's first frame, ms, minimum to maximum over every
cache condition; "late" counts runs whose flip record of that frame has
`dropped` above 0:

| Program, frame | Runs each | Without the prime | After `ygfx_prime()` |
|---|---|---|---|
| `trial_keyboard`, frame 0 | 18 | 4.3 to 8.7; late in 0 | 0.08 to 0.23; late in 0 |
| `trial_stroop`, frame 0 | 18 | 6.3 to 29.3; late in 5 | 0.15 to 0.38; late in 1 |
| `trial_stroop`, the first fixation | 18 | 2.9 to 6.8; late in 1 | 0.10 to 0.44; late in 0 |
| `gfx_trial`, frame 0 | 15 | 4.5 to 11.2; late in 1 | 0.08 to 0.18; late in 1 |
| `gfx_trial`, the grating's onset | 15 | 3.1 to 6.9; late in 0 | 0.10 to 0.22; late in 0 |

`trial_keyboard` has no first use after frame 0: every shape it draws
uses frame 0's program. Other frames over 2 ms: 1 without the prime (a
later `trial_stroop` frame, 6.3 ms, in one run) and 2 with it (2.05 and
2.13 ms). Late frames elsewhere: 7 without the prime and 5 with it, over
the 51 runs of each, with no pattern. The prime itself took 40.6 to 98.9
ms at setup.

The cache condition made no difference that these runs show: a warm
cache gave the same first-frame cost as no cache. ANGLE makes a program's
D3D shader objects at its first draw, from a cache entry too (above).

Result: without the prime every run paid 2.9 to 29 ms of extra CPU on
frame 0 and on each later first use; with it no run did. Late frames on
those frames: 7 of 102 frames without the prime, 2 of 102 with it. The
counts are small because a drop needs the rest of the frame's work too;
the cost is in every run, against a 16.7 ms frame, and it falls on frame
0 and on the first trial's onset. So the trial examples call
`ygfx_prime()` after they make their stimuli.

### Program binaries on ANGLE

A probe on the Docker ANGLE (2.1.23876), 2026-10-06, under the lock:

| Fact | Iris Xe (D3D11) | WARP | SwiftShader |
|---|---|---|---|
| Binary formats | 1, 0x93A6 | 1, 0x93A6 | 1, 0x93A6 |
| The eleven programs' binaries | 456 KB (17 to 39 KB each, the vector program 112 KB) | 456 KB | 425 KB |
| `glProgramBinary` and the link status, all eleven | 2.8 ms | 9.3 ms | 0.4 ms |
| One byte flipped in the middle of a binary | linked: 10 of 11 programs | linked: 10 of 11 | linked: 11 of 11 |
| Half a binary under a valid header | the process ended (fast fail) | | |

### The text's first frame

Measured with a scratch program on 2026-10-11 (the laptop,
a 1920 x 1200 window in the foreground, AC, under the timing guard, three
runs each): `trial_keyboard.c`'s instructions in Segoe UI at 32 px, made
by `ygfx_text_make()` (prime) or by the same calls without the prime
(no prime), then 180 frames that draw the text.

| | Make the text | First frame's CPU | ygfx_end() of it | Frames 3 to 179, CPU p50 |
|---|---|---|---|---|
| no prime | 786 to 1695 ms | 10.1 to 11.0 ms | 10.1 to 10.9 ms | 0.18 to 0.21 ms |
| prime | 1499 to 2193 ms | 0.76 to 1.30 ms | 0.74 to 1.25 ms | 0.16 to 0.29 ms |

The make time is the text program's compile: no program cache was given
(`desc.cache`). With the test's warm cache, the make took 17 ms (MSVC
build) and 43 ms (MinGW build). The prime adds the draw of every program
made so far (15 here). In these runs no first frame was late; the
10 ms is a frame's budget at 100 Hz and two thirds of one at 60 Hz, on a
frame that a program also uses for other work. The window runs had 0 to 6
late frames among frames 3 to 179 in both modes, so a window in a
desktop session is not a quiet display; the first frames were not among
them.

### Strokes, sprites and targets

`examples/gfx/bench.c --only v0.2`, Iris Xe at 1920 x 1200, RGBA16F
scene, on AC (Balanced plan), measurement lock held. The rows of one table
take turns in blocks of 12 frames, 25 rounds; the GPU time is per frame
between two `glFinish()` calls, as the median over the rounds; "over
empty" is the median of the per-round difference from an empty frame. Two
runs, 2026-10-05.

| Workload | GPU over empty, ms | Ratio to the fill | Bar | Met |
|---|---|---|---|---|
| circle, 1160 px, cosine edge: fill | 0.227 to 0.242 | | | |
| the same circle, 8 px stroke | 0.262 to 0.282 | 1.15 to 1.17 | 1.3 | yes |
| pentagon, 1114 px: fill | 0.693 to 0.738 | | | |
| the same, 8 px stroke, MITER | 0.738 to 0.773 | 1.05 to 1.06 | 1.3 | yes |
| the same, 8 px stroke, ROUND | 0.739 to 0.775 | 1.05 to 1.07 | 1.3 | yes |
| rect 1880 x 1160: fill | 0.401 to 0.402 | | | |
| the same, 8 px stroke, MITER, limit 1.2 (a bevel) | 0.431 to 0.436 | 1.07 to 1.08 | 1.3 | yes |
| MASK_TEX circle, 288 x 288 R16F texels fitted to 1160 px | 0.307 to 0.320 | 1.32 to 1.35 of the analytic circle | | |

A stroke's quad covers the shape's box and the band, not a ring, so the
shader runs on about the same pixels as the fill's.

| Workload | GPU over empty, ms | CPU over empty, us | Bar | Met |
|---|---|---|---|---|
| 1000 sprites of 32 x 32 from one atlas | 0.490 to 0.493 | 153 to 155 | | |
| 100 gabors of 256 x 256 | 0.959 to 0.979 | 24 to 25 | | |
| the same 100 gabors in a group, its x bound each frame | 0.955 to 0.970 | 26 to 29 | | |
| an empty target pass, cleared (1920 x 1200 RGBA16F) | 0.000 to 0.001 | -6 (noise) | | |
| full-screen target composite, COLOR | 0.430 | 9 | 1 ms GPU | yes |
| full-screen target composite, ADD | 0.427 to 0.430 | 5 to 8 | 1 ms GPU | yes |
| 1000 gabors drawn each frame | 9.13 to 9.20 | 130 to 141 | | |
| pass switch, per target pass | 9.0 to 9.1 us of frame time | 4.7 | 50 us CPU | yes |

The pass switch: 16 passes a frame, each one small shape into a target
between two scene draws, against the same 32 shapes with no pass. The
difference includes the batching that a pass breaks (32 draw calls
against 2). The first form of this bench (16 empty passes on one target)
gave 0.1 us, because consecutive passes on one target bind nothing; it did
not measure a switch and was replaced.

ADD is kept: 1000 gabors rendered once into a target and added each frame
cost 0.43 ms of GPU, against 9.1 to 9.2 ms drawn each frame (9.3 to 11.2 ms
in the frame-cost runs). The target holds RGBA16F, so the increments are rounded
to half precision (2.8e-4 of full scale measured for 30 gabors at contrast
0.3; under a quarter of an 8-bit code).

### The vector program: cost

`examples/gfx/bench.c --only v0.3`, the laptop's Iris Xe, 1920 x 1200,
RGBA16F scene, AC, the measurement lock held, rows interleaved (25 rounds
of 12 frames), 2026-10-05. GPU over an empty frame, ms. These are the
generic program's costs; a quad of 65536 px or more of an RRECT, a dashed
CIRCLE or a CIRCLE compound takes a specialized program ([Kind-specialized
vector programs: cost](#kind-specialized-vector-programs-cost)).

| Workload | GPU, ms | CPU over empty, us | Bar | Met |
|---|---|---|---|---|
| shape-program rounded rect, full screen, fill | 0.396 | 8 | | |
| RRECT (vector program), fill | 0.929 | 17 | 1.3x the shape program's | no: 2.3x |
| RRECT, LINEAR paint, RGB | 1.383 | 19 | | |
| RRECT, LINEAR paint, OKLAB | 1.536 | 20 | 1.1x solid | no: 1.65x |
| STAR 5, rounded | 0.860 | 20 | | |
| ELLIPSE | 1.315 | 27 | | |
| shape-program circle, 8 px stroke | 0.271 | 8 | | |
| the same, dashed | 0.903 | 7 | 1.2x the stroke | no: 3.3x |
| compound of 1, 2, 8, 32 circles, full screen | 0.782, 1.219, 3.528, 12.433 | 9 to 21 | 0.15 ms per primitive per Mpx | no: 0.163 |
| compound of 8, 600 x 400 box | 0.617 | 15 | | |
| the same with every effect | 1.622 | 16 | 1.0 ms | no |
| 100 compounds of 4, 60 x 20, one draw each | 0.474 | 120 | 600 us CPU | yes |
| a run of 200 MSDF glyphs, 38 px | 0.121 | 18 | 0.2 ms, 20 us | yes |

The vector program's per-pixel cost is the price of one general program:
every pixel runs the fold loop, the dash and paint branches, and the
effects' tests, where the shape program has one switch. The basic kinds
draw with the shape program. A full-screen compound of 32 circles takes
6.5 to 6.6 ms on its specialized program (12.4 ms on the generic one) and
does not fit a frame with much else; compounds are for stimuli of a few
hundred pixels.

### Kind-specialized vector programs: cost

Session D: `gfx_bench --only v0.3` and `--open-only` on the laptop, without the
specialized programs and with them, fresh processes, A/B/A/B, three
rounds (open: five), 2026-10-06 23:02, AC, the shared guard (load 8 % at
the start, no compiler or test running). "Gap closed" is (generic minus
specialized) divided by (generic minus bar), on the bar's own measure: a
ratio for RRECT and dashes, ms for the compound. A value of 1 meets the
bar.

| Bar | Reference, ms | Generic, ms | Specialized, ms | Generic | Specialized | Gap closed |
|---|---|---|---|---|---|---|
| RRECT fill, 1.3x the shape program's rounded rect | 0.397 to 0.414 | 0.951 to 0.958 | 0.557 to 0.589 | 2.40x | 1.40 to 1.43x | 0.88 |
| dashed circle, 1.2x the shape program's 8 px stroke | 0.258 to 0.273 | 0.915 to 0.946 | 0.498 to 0.530 | 3.4 to 3.6x | 1.9 to 2.0x | 0.70 |
| compound of 8 with every effect, 1.0 ms | | 1.596 to 1.616 | 0.939 to 0.975 | | | met |
| OKLAB paint, 1.1x the solid fill | | 1.548 to 1.572 | 1.532 to 1.575 (generic: paint) | | | none |

| Workload | Without, ms | With, ms |
|---|---|---|
| compound of 8 circles, full screen | 3.48 to 3.51 | 1.85 to 1.87 |
| compound of 32 circles, full screen | 12.32 to 12.42 | 6.54 to 6.64 |
| 100 compounds of 4, 60 x 20 (below the area rule) | 0.457 to 0.495 | 0.461 to 0.484 |
| `ygfx_open()`, no cache, five rounds | 2113, 2042, 2116, 2107, 2045 | 2203, 2304, 2485, 2237, 2215 |

The three programs close at least half their gaps on a quiet machine. The
compound bar is met with margin (0.94 to 0.98 ms). The open costs 100 to
370 ms more for the three programs; a warm open from the cache is
unchanged.

### Kind-specialized vector programs: sessions A to C

A harness outside the repository builds each variant from the vector
program's text with its defines, beside the generic program in one
process. GPU time is `gfx_bench`'s method: blocks of 12 frames between two
`glFinish()` calls, 25 rounds, the rows of a table in turn. The cost of a
row is the median of its difference from an empty frame in the same
round. The workloads are those of the four bars, at 1920 x 1200. The
laptop's Iris Xe through ANGLE's D3D11 path, the measurement lock held for
every run.

| Session | Time (2026-10-06) | Power | Load |
|---|---|---|---|
| A | 16:44 | AC | a file search over the home folder ran (CPU load 7 % at the start) |
| B | 17:13 | battery | none seen (4 %) |
| C | 17:15 to 17:18 | battery | none seen (4 %); `gfx_bench` built without the specialized programs and with them, fresh processes, A/B/A/B |

Sessions A and B put every row of the four bars in one interleaved
table. Session C runs the selection rule in the header: `gfx_bench --only
v0.3`, not the harness.

"Gap closed" is (generic minus specialized) divided by (generic minus
bar), on the bar's own measure: a ratio for RRECT, dashes and OKLAB, ms
for the compound. A value of 1 meets the bar.

| Bar | Session | Reference, ms | Generic, ms | Specialized, ms | Generic | Specialized | Gap closed |
|---|---|---|---|---|---|---|---|
| RRECT fill, 1.3x the shape program's rounded rect | A | 0.455 | 0.920 | 0.607 (PLAIN, RRECT) | 2.02x | 1.33x | 0.95 |
| | B | 0.595 | 1.246 | 0.804 | 2.09x | 1.35x | 0.94 |
| | C, round 1 | 0.666 / 0.469 | 1.621 | 0.654 | 2.43x | 1.39x | 0.92 |
| | C, round 2 | 0.480 / 0.619 | 1.147 | 0.901 | 2.39x | 1.46x | 0.86 |
| dashed circle, 1.2x the shape program's stroke | A | 0.262 | 0.869 | 0.552 (ALONG, CIRCLE) | 3.32x | 2.11x | 0.57 |
| | B | 0.371 | 1.272 | 0.815 | 3.43x | 2.20x | 0.55 |
| | C, round 1 | 0.475 / 0.330 | 1.661 | 0.641 | 3.50x | 1.94x | 0.68 |
| | C, round 2 | 0.352 / 0.433 | 1.190 | 0.863 | 3.38x | 1.99x | 0.64 |
| compound of 8 with every effect, 1.0 ms | A | | 1.595 | 1.031 (FOLD, CIRCLE) | | | 0.95 |
| | B | | 2.187 | 1.286 | | | 0.76 |
| | C, round 1 | | 1.844 | 1.104 | | | 0.88 |
| | C, round 2 | | 1.754 | 1.074 | | | 0.90 |
| OKLAB paint, 1.1x the solid fill | A | 0.920 (solid, generic) | 1.495 | 1.368 (PLAIN + LINEAR OKLAB, RRECT) | 1.63x | 2.25x of the specialized solid; 1.49x of the generic solid | below 0 (-1.20); 0.26 |
| | B | 1.246 | 2.111 | 1.803 | 1.69x | 2.24x; 1.45x | below 0 (-0.92); 0.42 |
| | C (OKLAB stays generic) | 1.621 / 0.654 | 2.673 / 1.856 | | 1.65x | 2.84x | below 0 |

In session C the reference and the generic column come from different
processes: "0.666 / 0.469" is the build without the specialized
programs, then the build with them. The ratios use each process's own
reference.

The PLAIN RRECT, the ALONG CIRCLE and the FOLD CIRCLE programs close at
least half of their gaps in every session.

The OKLAB paint does not. A specialized paint program makes the OKLAB
RRECT 8 to 17 % faster, but most of the paint's cost is outside the code
that the defines remove, and the solid fill gets faster too. With the
RRECT program in place, OKLAB paint costs 2.2 to 2.8 times the solid
fill, not 1.65 times. No pixel is slower than in the build without the
specialized programs: the bar moves because its reference moves.

The compound bar is an absolute time. In session A (AC) the specialized
compound took 1.031 ms; on battery 1.07 to 1.29 ms. The generic program
took 1.59 to 2.19 ms in the same sessions.

The same programs also change two rows that have no bar of their own
(session C):

| Workload | Without, ms | With, ms |
|---|---|---|
| compound of 8 circles, full screen | 3.943, 3.786 | 2.186, 2.097 |
| compound of 32 circles, full screen | 14.007, 13.389 | 7.691, 7.327 |
| compound cost per primitive per Mpx: (32 circles minus 1 circle) / 31 / 2.30 Mpx (bar 0.15) | 0.184, 0.176 | 0.099, 0.094 |
| 100 compounds of 4, 60 x 20 (below the area rule: generic) | 0.591, 0.589 | 0.631, 0.517 |

### Kind-specialized vector programs: variants

The variant rows of Decisions, "Kind-specialized vector programs": the
laptop, 2026-10-06 16:11 to 16:16, AC (a file search ran during the
second session), GPU time over an empty frame in ms, each against the
generic program in the same table.

### Program switches: cost

Measured on the laptop with the
harness's pick seam (each kind to its own program), 2026-10-06 16:36 and
16:42, AC, CPU load 12 and 16 % at the start; a build was seen at the end
of the first run:

| Workload | One program: wall ms, CPU us, draws | One program per kind: wall ms, CPU us, draws |
|---|---|---|
| 1000 small stimuli (RRECT, dashed circle, STAR in turn), grid, reordered | 2.642, 1413, 63 | 3.595, 2198, 71 (71 switches) |
| the same, call order | 2.250, 1180, 63 | 23.474, 16694, 1000 |
| the same at random places (overlapping), reordered | 2.459, 1300, 63 | 8.645, 6568, 326 |
| RRECT and STAR in turn, overlapping, 256 of 32 px | 0.451, 189, 16 | 1.010, 623, 51 |
| 256 of 64 px | 0.895, 208, 16 | 1.161, 559, 50 |
| 256 of 128 px | 2.468, 257, 16 | 2.460, 952, 42 |
| 128 of 256 px | 4.785, 253, 8 | 3.614, 824, 29 |
| 64 of 512 px | 9.140, 224, 4 | 5.827, 499, 18 |

The 1000-stimulus rows are CPU-bound, so their wall time is CPU time. An
extra program switch, with the draw that it splits off a batch, costs 7
to 24 us of CPU. GPU time breaks even at 128 x 128 px stimuli and wins
at 256 x 256 px.

### Video: cost

The laptop, 1920 x 1080 frames in a 1920 x 1200 scene, the lock held,
AC, GPU over an empty frame, the median of 25 interleaved rounds, ms.
Draws, 2026-10-06 20:11 to 20:20, no build or test running, two runs:

| Workload | GPU, ms |
|---|---|
| RGBA8 1080p, draw | 0.557, 0.588 |
| NV12, BT1886 | 0.642, 0.679 |
| I420 | 0.782, 0.824 |
| NV12, TRC_DEVICE | 1.003, 1.041 |

Bars: 1.0 ms met (TRC_DEVICE at it: 1.00 to 1.04); 1.5 times RGBA8 met
(1.15).

The chroma variants, the same day, A/B/A/B, GPU over an empty frame at
1080p:

| Video program | RGBA8 | NV12 | I420 | NV12 / RGBA8 |
|---|---|---|---|---|
| hand bilinear, constants read per fragment | 0.58 | 0.92 to 0.94 | 0.97 to 0.99 | 1.59 to 1.62 |
| sampler chroma (one `textureLod` a plane at 1:1), constants per fragment | 0.58 | 0.93 to 0.95 | 0.96 to 1.01 | 1.58 to 1.60 |
| sampler chroma, constants as flat inputs | 0.57 to 0.61 | 0.69 to 0.75 | 0.77 to 0.83 | 1.22 |
| hand bilinear, constants as flat inputs | 0.57 to 0.59 | 0.63 to 0.67 | 0.78 to 0.81 | 1.10 to 1.14 |

Uploads, 2026-10-06 11:19 to 11:26 (session B of [Instances:
cost](#instances-cost); the draws read the constants per fragment):

| Workload | GPU over empty, ms | CPU over empty, us |
|---|---|---|
| RGBA8, upload + draw | 1.898 | 955 |
| NV12, upload planes + draw | 1.417 | 355 |

The update call alone, A/B/A/B: RGBA8 906 and 1026 us mean (1631, 2351
p99); NV12 304 and 389 us (424, 799); I420 316 and 300 us (524, 476): 30
to 38 % of RGBA8's, under the bar of 50 %. `ygfx_texture_rebind()`: 0.001
us a call. A decoded 1080p NV12 frame uploaded and drawn takes 1.4 ms of
GPU and 0.36 ms of CPU: it fits a 16 ms frame with room for the rest.

### Instances: cost

All on the Iris Xe at 1920 x 1200, RGBA16F scene, the lock held,
`gfx_bench`. Three sessions, each named by its conditions:

- A: 2026-10-06 10:36, AC, no build running (instances, mixed kinds).
- B: 2026-10-06 11:19 to 11:26, AC, the re-run of every bar; a build
  ran during open rounds 2 and 4 (the run paused while one was seen) and
  at the end of the instances part.
- C: 2026-10-06 11:27, AC, no build seen, but every row about 2.3 times
  B's, the empty frame included: an unknown load. Given for the ratios.

| Workload | GPU over empty, ms: A / B / C | CPU over empty, us: A / B / C |
|---|---|---|
| 10000 gabors 32 x 32, one stimulus each | 5.54 / 5.53 / 14.3 | 2804 / 3089 / 8321 |
| the same, instanced (ring of 3 element buffers) | 1.26 / 1.33 / 3.13 | 177 / 191 / 527 |
| the same, one element buffer orphaned each frame | 1.28 / 1.44 / 3.21 | 191 / 211 / 384 |
| instanced, every element's ori set each frame | 1.38 / 1.52 / 3.25 | 167 / 244 / 425 |
| 10000 LINE 16 px, instanced | 0.54 / 0.62 / 1.37 | 258 / 218 / 498 |
| 10000 RRECT 14 x 9 (vector), instanced | 1.62 / 1.70 / 4.10 | 152 / 212 / 466 |
| 1000 gabors 256 x 256, one stimulus each | 8.61 / 10.7 / 24.1 | 263 / 306 / 646 |
| the same, instanced | 4.59 / 5.87 / 11.9 | 6 / 10 / 83 |
| `ygfx_hit_index()` over 10000 RECT elements | 546 us (A), 1381 us (B, a build ran), 702 us (C) | |

Bars (A and B): CPU at most 0.2 ms for 10000: met (177, 191 us); GPU at
most 2 ms and at most one stimulus each: met (1.26 to 1.33 against 5.5);
1000 large gabors within 5 % of one stimulus each: better, 0.53 to 0.55 of
it; hit test at most 1 ms: met in A and C. The 1000 large gabors cost
about half instanced: a likely cause is that the batched path indexes
the uniform array per fragment while an element's values arrive as flat
inputs; not confirmed. The ring and orphaning were equal within the
noise in all three sessions (the ring 2 to 8 % faster on the GPU): the
ring was kept and the orphaning seam deleted. 10000 elements of any of
these kinds fit a 16 ms frame.

### The draw order: cost

`gfx_bench --only "v0.4 mixed"` on the laptop, 2026-10-06 11:24, AC, the
lock held, no
build running during the part:

| Workload | GPU over empty, ms | CPU over empty, us |
|---|---|---|
| 1000, 4 kinds interleaved, call order | 7.197 | 3335 |
| the same, reordered | 1.133 | 467 |
| the same, grouped by kind by the caller | 0.574 | 170 |
| 10 % overlapping, call order | 7.305 | 3336 |
| 10 % overlapping, reordered | 1.158 | 450 |
| 1000 at random places (dense), call order | 6.937 | 3294 |
| the same, reordered | 1.624 | 642 |

The reorder saves 6.1 ms of GPU and 2.9 ms of CPU a frame here; its own
cost is inside the 467 us (the grouped row shows what is left to gain: a
caller who groups by kind still draws fewer, larger batches, because a
batch's union bounds grow and stop later draws). Kept.

### The draw order: interleaved kinds

Batched in call order: 1000 stimuli, four kinds in turn (gabor, soft
circle, grating in a circle,
RRECT), on a grid, no overlap, against the same stimuli grouped by kind by
the caller (the laptop, 2026-10-06 10:36, AC, the lock held, no build
running):

| Workload | GPU over empty, ms | CPU over empty, us |
|---|---|---|
| interleaved, call order | 5.520 | 2239 |
| grouped by kind | 0.470 | 124 |
| interleaved, 10 % overlapping their neighbor | 5.517 | 2217 |

### Images with rows bottom first

12 full-size 1920 x 1080 RGBA8 image draws a frame and `glFinish`, ms a
frame (p50 of 300 frames, two runs), headless on the Linux desktop's
Intel UHD 770 (Mesa 22.3.6 iris; the RX 6600 is not the surfaceless
platform's first device), idle machine, 2026-11-18:

| Draw | Rows top first | Rows bottom first |
|---|---|---|
| nearest | 15.22, 15.30 | 15.23, 15.34 |
| nearest, sRGB-encoded (video program) | 14.24, 14.20 | 14.37, 14.26 |
| linear | 15.99, 16.01 | 16.68, 16.71 |
| linear, sRGB-encoded | 15.72, 15.59 | 17.40, 17.22 |

Top-first images cost what they cost in a build without the turn (15.23
and 15.27 nearest, 14.18 and 14.30 nearest encoded, 16.06 and 16.01
linear, 15.66 and 15.67 linear encoded). A bottom-first image costs 0.06
ms more a linear 1080p draw (0.13 ms encoded, under 0.01 ms nearest) on
this GPU. With the turn chosen per fragment in every image program,
top-first images cost 17.30 against 15.28 (nearest, a second uniform read
per fragment) and 18.35 against 16.05 (linear); with the height as a flat
input, 15.22 nearest and 16.63 linear. The first `BOTTOM_UP` import
compiles the variants: 161 ms for the three image programs, 84 ms for
them and the video program in another process (no program cache; Mesa's
own shader cache warm in the second).

### Paths on their own box

`ink_bench.c` (a scratch benchmark, not in the tree): a stroke along a
Lissajous figure in a 240 px box, sampled every 1.5 px, 3 px wide, round
caps, cosine edge, drawn as POLYLINE chunks; "own box" places each chunk
at its box center, "box center" at the center of the whole stroke's box.
300 frames a row, wall time per frame with one `glFinish()` at the end
(so it is throughput), headless (`tests/adapt/gfx_headless.h`,
surfaceless EGL) at 1024 x 768. The GPU is the one surfaceless EGL
picked: the Intel UHD 770 (ADL-S GT1) of the Linux desktop, Mesa 22.3.6,
not the RX 6600 that drives the monitors. 2026-11-06, two runs of each
build, alternated; other builds of ysp ran at the time (load average 1.4
to 6.6), which moved the CPU time and not the GPU time (run to run within
0.1 %). GPU ms a frame; the last column is a build whose quad is
symmetric about the stimulus center:

| Stroke | Chunks of 224 points | Own box | Box center | Box center, symmetric quad |
|---|---|---|---|---|
| 900 px, 587 points | 3 | 5.086, 5.087 | 5.086, 5.087 | 10.628, 10.623 |
| 3000 px, 1949 points | 9 | 17.629, 17.629 | 17.630, 17.629 | 35.395, 35.392 |
| 9000 px, 5841 points | 27 | 51.001, 51.000 | 51.006, 50.999 | 66.737, 66.732 |

A chunk placed anywhere costs what one placed on its own box does, so a
caller needs no per-chunk centering. Rows with 16, 32, 64 and 128 points
a chunk do not depend on the quad (within 0.4 %).

The pack's CPU cost: a 224-point POLYLINE packed by `ygfx_bounds()`
(which runs the whole pack), best of 7 rounds of 20000, pinned to one
core, three runs of each build alternated with the load average at 1.3:
0.686 to 0.690 us, against 0.706 us with the symmetric quad (i5-14500,
gcc 12.2 -O2; `packbench.c`, scratch).

Two notes on the benchmark:

- Every pixel of a chunk's quad still tests every segment of the chunk:
  5841 points in chunks of 224 cost 51 ms, in chunks of 16 1.8 ms. A
  segment-instanced stroke (one quad per segment) stays open
  (docs/examples_findings.md).
- Its "LINE instances" row (one LINE template, an instance per segment)
  read 0.104 ms for 5840 instances right after the 67 ms row, and 0.651
  to 0.668 ms when that row ran with a lighter row or alone (both
  builds): the low figure is the benchmark's, not the GPU's. LINE
  instances do not reach the path pack.

### Curve runs: cost

The laptop at 1920 x 1200, RGBA16F scene, AC, the guard, GPU over an
empty frame in ms, three interleaved rounds, 2026-10-06. The fonts: Segoe
UI (94 printable ASCII glyphs) and Microsoft YaHei (7000 glyphs from
U+4E00), built by the test builder with its default bands and backward
lists (ysp/outline.h's sets cost the same: [Curve sets from
ysp/outline.h](#curve-sets-from-yspoutlineh)).

| Workload (Iris Xe, AC, the guard) | GPU ms |
|---|---|
| 12 px Latin page, 26205 glyphs, exact area | 7.43, 7.50, 7.46 |
| the same with .rays | 5.29, 5.31, 5.28 |
| the same drawn once into an RGBA16F target, composited each frame | 0.50, 0.50, 0.51 |
| 16 px CJK page, 7140 glyphs, exact area | 9.17, 9.24, 9.23 |
| 12 px and 16 px pages turned 15 deg, on the rays program | 5.09, 5.10; 5.94, 5.92 |
| 48 px Latin, 1612 glyphs; 200 px CJK, 45 glyphs | 1.55 to 1.58; 1.02 to 1.06 |
| a 40-glyph line at 48 px, items copied | 0.074 to 0.084 (CPU 14 to 16 us) |

The turned pages against the exact-area program (a later session, the
guard, interleaved, rounds 2 and 3 of 3, 2026-10-06 to 2026-10-08):

| Turned pages (Iris Xe, AC) | Exact-area program, ms | Rays program, ms |
|---|---|---|
| 12 px Latin, 26205 glyphs, turned 15 degrees | 5.83, 6.03 (5.86 in round 1) | 5.09, 5.10 |
| 16 px CJK, 7140 glyphs, turned 15 degrees | 6.39, 6.61 (6.39) | 5.94, 5.92 |
| not turned, both on the exact-area program: 12 px Latin; 16 px CJK | 7.48, 7.58; 9.30, 9.31 | 7.45, 7.43; 9.23, 9.19 |

The saving holds: 0.7 to 0.9 ms (13 %) on the Latin page, 0.45 to 0.7 ms
on the CJK page. The turned Latin page is a little faster than the `.rays`
page not turned (5.24 to 5.28 ms in the same rounds).

A page of 12 px text with the exact area fits a 16.7 ms frame with about
9 ms left on this laptop; the knobs for a page are `.rays`, a target
drawn once, and fewer glyphs a frame. The probe's Slug f32 shader
(docs/text_probe.md) took 3.95 ms for a 12 px page of 21763 glyphs, 1.55
ms for 1439 glyphs at 48 px, 6.08 ms for a 16 px CJK page of 6783 glyphs
and 2.52 ms for 45 CJK glyphs at 200 px. Scaled to these pages (4.76 and
6.38 ms), the probe's numbers are missed on the pages and met at 48 and
200 px. The probe's shader is lost, so the gap cannot be broken down
further: the half-plane coverage costs 1.0 ms of a 12 px page (V0
against V1), and the exact area about 2.2 ms more than the rays at 12 px
and less than them at 200 px. The 40-glyph line meets its bar (0.1 ms,
10 us of CPU in draw()).

`ygfx_cset_make()` with the program's compile: 420 to 509 ms for the
Latin set; the 7000 CJK glyphs (437032 texels, 3.32 million words, about
59 MB) 23 to 27 ms, under the bar of 250 ms for 30000 glyphs.

### Curve runs: the rays alone

`.rays` three ways (12 px page, the laptop, AC,
the guard, 2026-10-06; GPU over an empty frame, three interleaved
rounds):

| Program | 12 px Latin page, ms |
|---|---|
| exact area where it applies (the default) | 7.48, 7.50, 7.58 |
| .rays as a flag in that program | 6.01, 6.01, 6.05 |
| a program compiled without the exact area | 5.30, 5.34, 5.30 |

### Curve sets from ysp/outline.h

gfx_bench builds its sets with `yol_cset_add_font()` (resolved, backward
lists); the laptop, 2026-10-06. Its sets cost the same as
the test builder's (one session, interleaved: 12 px page 7.44 to 7.95
against 7.42 to 7.95 ms; 16 px CJK 9.28 to 9.42 against 9.26 to 9.91). The
7000 CJK glyphs build in 330 to 424 ms (437032 texels, 3.32 million words,
0.5 % more than the test builder's: the resolve splits some curves).
`ygfx_cset_make()` with the program 420 to 509 ms; the CJK set 23 to 27
ms.

The test builds its 12 glyphs with ysp/outline.h as well:

| Check | Iris Xe | WARP | SwiftShader |
|---|---|---|---|
| `ygfx_cset_check()` on its set | OK | | |
| its winding 0 or 1, and its fill equal to the brute force's, 24000 points | 0 wrong | | |
| every glyph (overlaps resolved, so exact area) against the exact coverage, 12 px | 1.15e-5 | 1.14e-5 | 1.14e-5 |
| against the test builder's set where both are resolved | 5.4e-7 | 4.8e-7 | 4.8e-7 |

### Text runs batched

The laptop of [av_probe.md](av_probe.md): i7-1360P, Iris Xe, internal
panel 1920 x 1200 at 60 Hz, Windows 11 26200, AC, the Balanced power
plan. ANGLE 2.1.25848 (D3D11), AUTO: COMPOSITION on the independent-flip
path, depth 1. 2026-10-27, every run through the timing guard. The scene
is the words scene of `tests/probe/vis/text_loop.py`: 500 one-word texts,
3668 glyphs, Segoe UI at 28 px, 20 a row, each text one curve run with its
items copied at each draw. `tests/probe/vis/text_gpu.c` draws the same
scene from C, ysp/gfx.h with no binding, and `gfx_bench --only words`
(examples/gfx/bench.c) draws it headless at 1920 x 1200 with frames back
to back. Work is the record's DRAW phase, as in [Text:
measured](#text-measured).

`gfx_bench --only words`, headless, 25 rounds of 12 frames interleaved;
GPU and CPU over an empty frame, the median of the rounds:

| Workload | GPU, ms | CPU, us |
|---|---|---|
| 100 runs | 0.45 | 85 |
| 500 runs | 2.03 | 324 |
| 500 runs of 1 glyph each | 0.54 | 249 |
| 500 runs off the screen (no fragment) | 0.43 | 365 |
| 500 runs, `.rays` | 1.82 | 329 |
| the 3668 glyphs as one run, items copied | 1.99 | 116 |
| the same in a buffer | 1.79 | 35 |
| the same as one run, `.rays` | 1.61 | 69 |

As a draw of its own, each run cost about 4.4 us of CPU and 5.7 us of
GPU (500 runs off the screen: 2.84 ms of GPU and 2219 us of CPU, with no
pixel drawn). Paced by a `glFinish()` after each frame, 500 runs'
`ygfx_end()` takes 0.49 / 0.82 ms (p50 / p99), and one run 0.36 / 0.73
ms. A first bench session the same day had empty frames 3 times as slow
(1.90 ms against 0.59) and is not used.

Fullscreen, C and the hosts (Python: ysp-vis built from the same tree):

| Run | Records | Missed (vblanks) | Of them in frames 0 to 29 | Work p50 / p99, ms | `ygfx_end()` p50 / p99, ms |
|---|---|---|---|---|---|
| C, 500 runs, 60 s | 3601 | 1 (1) | 1 | 0.57 / 1.43 | 0.47 / 1.16 |
| Python 3.12, 500 texts, 60 s | 3586 | 15 (16), 0.4 % | 6 | 0.77 / 1.80 | |
| Python 3.12, 100 texts, 60 s | 3601 | 1 (1) | 0 | 0.49 / 1.09 | |
| MATLAB R2023a, 500 texts, 60 s | 3584 | 17 (18), 0.5 % | 14 | 0.95 / 2.08 | |
| Octave 10.1, 500 texts, 60 s | 3589 | 12 (13), 0.3 % | 10 | 1.16 / 2.44 | |
| C, the 3668 glyphs as one run, 30 s | 1801 | 1 (1) | 1 | 0.40 / 0.96 | 0.36 / 0.87 |

- Most misses that remain are at a run's start (frames 0 to 29). After
  it, Python missed 9 frames in a minute, MATLAB 3 and Octave 2, each
  with 0.6 to 2.4 ms of work; their cause was not traced. With a draw
  per run, 500 words missed 156 to 244 frames a minute in these hosts
  ([Text: measured](#text-measured)).
- The host's share: MATLAB 0.2 ms and Octave 0.4 ms over Python at the
  median, Python 0.2 ms over C.
- A timer query around the frame's GPU work (`--gpu`, a diagnostic:
  GL_EXT_disjoint_timer_query, TIME_ELAPSED from `ygfx_begin()` to
  `ygfx_end()`, read 4 frames later) gave 9.0 ms p50 for 500 runs: the
  GPU's work is the glyphs', with or without batching. That is the budget left: on this
  machine 500 one-word texts at 28 px take about 9 ms of GPU a frame on
  screen. More text, larger text or another GPU can still miss; a page of
  static text belongs in a target drawn once (CURVE RUNS).
- Headless with frames back to back, the GPU took less: 2.03 ms over an
  empty frame for 500 batched runs, 5.5 ms with a draw per run. Why the
  GPU took about 9 ms on screen was not traced; its clock was not read.

### Paint records: cost

The Linux desktop: i5-14500, AMD Radeon RX 6600 (Mesa 22.3.6, radeonsi,
LLVM 15.0.6), Debian 12, kernel 6.11.5-1-liquorix-amd64; GLX_OML in a 1920
x 1080 window on the 1920 x 1080 display; gcc 12.2 `-O3`. One measuring job
under `/tmp/psy-measure.lock`, load average (1 min) 0.03 to 0.43,
2026-11-18.
`tests/probe/colr/emoji_bench.c` (CMake target `emoji_bench`): 600 frames
a scene; host time from `ygfx_begin()` to `ygfx_end()`'s return, GPU time
from a `GL_EXT_disjoint_timer_query` around them, read 4 frames later
(both include the output stage: an empty frame is 0.31 ms of GPU).

**Text and images.** Three interleaved rounds; GPU p50, ms:

| Scene | GPU p50, ms |
|---|---|
| empty (the output stage) | 0.314, 0.313, 0.314 |
| 12 full-size 1080p RGBA8 images | 2.825, 2.752, 2.688 (without paint records: 2.697, 2.753, 2.787) |
| a page of 2,016 glyphs at 16 px (DejaVu Sans) | 0.736, 0.737, 0.736 |
| 100 glyphs at 48 px | 0.462, 0.462, 0.463 |
| one glyph at 600 px | 0.432, 0.430, 0.437 |

Host time p50 was 0.012 to 0.042 ms in every row. A build of the same
bench against a header without paint records measured the same within the
rounds' spread (the 16 px page 0.735 to 0.737 ms): the only new work on
the monochrome path is two flag tests and one store in the run's
block.

**Color glyphs.** 100 emoji at 48 px (the first 100 the font draws from
U+1F300 on, 10 to a row), one emoji at 600 px (U+1F600), and the font's
emoji with the most layers at 600 px; the same window, the same run with
100 monochrome glyphs at 48 px gave 0.460 to 0.462 ms (GPU p50) and one at
600 px 0.430 to 0.432. Host time p50 was 0.017 to 0.040 ms in every row
(a run's items are copied at each draw; 2,393 layers are 77 KB).

| Font | 100 emoji: layers, GPU p50 (p99), ms | U+1F600 at 600 px: layers, GPU p50 | Most layers at 600 px: emoji, layers, GPU p50 |
|---|---|---|---|
| Twemoji Mozilla (COLRv0) | 451, 0.826 (0.864) | 3, 0.462 | U+1FAB4, 44, 0.891 |
| OpenMoji 17 (COLRv1) | 1,216, 1.265 (1.303) | 8, 0.570 | U+1F391, 76, 0.934 |
| Noto Color Emoji COLRv1, no flags | 1,669, 1.218 (1.241) | 10, 0.648 | U+1F307, 114, 0.989 |
| Fluent Emoji Color | 2,393, 1.958 (2.012) | 16, 1.630 | U+1FAA2, 335, 0.840 |

- Over the empty frame, 100 emoji cost 0.52 (Twemoji) to 1.65 ms (Fluent
  Color) of GPU against 0.15 ms for 100 monochrome glyphs: the layers'
  count and their gradients. A frame of 2 ms (the 500 Hz target) holds
  100 Twemoji or Noto emoji at 48 px with room; 100 Fluent Color emoji
  take most of it.
- One large emoji costs by its covered area times its layers' overdraw,
  not by its layer count: Fluent's U+1F600 has 16 layers, most of them
  gradients over the whole face, and costs 1.32 ms over the empty frame;
  its 335-layer U+1FAA2 has small layers and costs 0.53 ms.
- A frame of emoji in a target, drawn as an image, costs what an image
  does.

### Blur

The laptop at 1920 x 1200, AC, the lock held, 2026-10-06 20:11 to 20:20,
GPU over an empty frame, the median of 25 interleaved rounds, ms:

| Workload | sigma 0.5 | 1 | 2 | 4 | 8 | 16 | 32 |
|---|---|---|---|---|---|---|---|
| full screen R16F | 1.42 | 1.96 | 3.34 | 5.96 | | | |
| probe, full screen R16F | 1.21 | 1.86 | 3.37 | 6.26 | | | |
| 400 x 200 R16F, 1x: the rect drawn, blurred, the image drawn | 0.10 | 0.12 | 0.18 | 0.27 | 0.45 | 0.76 | 1.34 |
| the same, 2x | 0.17 | 0.24 | 0.38 | 0.66 | 1.18 | 2.21 | 3.92 |

Full screen at sigma 2: R16F 3.32 ms, RGBA16F 3.43, RGBA32F 3.57 (bar:
RGBA32F at most 2 times RGBA16F, met). The full-screen rows equal the
probe's within 0.2 ms; a full-screen blur at sigma 2 or less fits a 16.7
ms frame with 13 ms left. The word rows include
drawing the layer and the result (the probe timed the passes alone): 0.27
ms at sigma 4 misses the 0.2 ms bar; at sigma 2 and below it is met. 2x
costs 1.7 to 2.4 times 1x on a word; the 0.3 ms bar is met at sigma 1 and
below (0.38 ms at sigma 2). Weights from the CPU in a uniform array were
not timed: each tap costs a fetch beside its exp. The knob for a large
sigma is the pyramid ([Open items](#open-items)).

### Noise: cost

Full screen 1920 x 1200, contrast 0.2, the laptop, AC, the guard, three
rounds, GPU ms over an empty frame, 2026-10-06:

| Noise | GPU ms |
|---|---|
| UNIFORM, 1 px checks | 0.372, 0.382, 0.392 |
| BINARY, 1 px checks | 0.383, 0.384, 0.381 |
| GAUSSIAN, 1 px checks | 0.414, 0.419, 0.421 |
| UNIFORM, BINARY, GAUSSIAN, 4 px checks | 0.391 to 0.420, all three |

`gfx_bench --only "v0.10 simplex"`, the laptop, AC, the guard, three
rounds, 2026-10-06 to 2026-10-08,
GPU ms over an empty frame, 1920 x 1200:

| Workload | ms |
|---|---|
| SIMPLEX, 1 octave, cell 32 px | 1.834, 1.829, 1.847 |
| 2 octaves | 3.396, 3.419, 3.440 |
| 3 octaves | 5.014, 4.956, 4.991 |
| 4 octaves | 6.554, 6.593, 6.535 |
| 8 octaves | 13.07, 12.98, 12.91 |
| UNIFORM, 1 px checks (reference) | 0.408, 0.390, 0.412 |

About 1.6 ms per octave full screen; a smaller box costs in proportion
to its pixels (not measured). A static field belongs in a target,
rendered once in a setup pass; an evolving one costs this every
frame. Of a pixel's eight hashes per octave, four make the two z layers'
keys; the layer depends on the skewed coordinate, so they cannot move to
the CPU.

### Noise: the hashes' GPU cost

Full-screen NOISE at 1 px checks and the noise dither (an empty frame
with the CLUT), the Iris Xe, AC, the guard, three interleaved rounds
(2026-10-06 to 2026-10-08; the day was not recorded), GPU
ms over an empty frame (dither: the whole frame):

| Hash, construction | UNIFORM | GAUSSIAN | noise dither frame |
|---|---|---|---|
| pcg_hash, nest | 0.418 to 0.453 | 0.470 to 0.495 | 0.660 to 0.680 |
| XQO, nest | 0.454 to 0.489 | 0.506 to 0.554 | 0.638 to 0.670 |
| triple32, nest | 0.393 to 0.437 | 0.445 to 0.486 | 0.658 to 0.701 |
| pcg_hash, index | 0.448 to 0.467 | 0.500 to 0.515 | 0.666 to 0.704 |
| XQO, index | 0.455 to 0.538 | 0.494 to 0.575 | 0.655 to 0.714 |
| triple32, index | 0.444 to 0.464 | 0.482 to 0.512 | 0.644 to 0.828 |

### Noise: integer or float simplex

The same simplex as two user shaders on the Iris Xe (2026-10-06 to
2026-10-08, AC, the guard, three
interleaved rounds; GPU ms over an empty frame, 1920 x 1200, cell 32 px):

| Octaves | f32 simplex | integer simplex | integer / f32 |
|---|---|---|---|
| 1 | 1.475, 1.480, 1.481 | 1.968, 1.969, 1.974 | 1.33 |
| 2 | 2.672, 2.675, 2.681 | 3.573, 3.582, 3.583 | 1.34 |
| 4 | 4.954, 4.975 | 6.819, 6.843 | 1.37 |
| 8 | 9.713, 9.755 | 13.331, 13.400 | 1.37 |

### The file writer

10 writes of 1920 x 1200 from memory into C:\tmp on the laptop's NVMe SSD
(Samsung MZVL21T0HDLU), three guard sessions on AC, 2026-10-10. The PNG
row is a format the header does not write:

| Format | ms per frame | MB/s of pixels |
|---|---|---|
| PPM (P6) | 7.95 to 11.43 | 605 to 870 |
| PNG, stored blocks | 14.71 to 18.47 | 374 to 470 |

### Measured: the cost of a captured frame

examples/gfx/bench.c, `--only "v0.12 capture"`, headless at 1920 x 1200
on the Iris Xe (ANGLE 2.1.23876), the guard held, AC, 2026-10-10. Paced
as a 60 Hz loop: after each frame `glFlush` (the present's) and
`glFinish`, so the GPU is idle when the next frame starts. cpu: begin to
end; gpu: end's return to glFinish's. Medians of 25 rounds of 12 frames,
the rows interleaved; the "- off" columns are the median of the
per-round differences:

| Workload | gpu ms | ms - off | cpu us | us - off | cpu p99 us |
|---|---|---|---|---|---|
| empty frame | 1.133 | 0 | 78 | 0 | 169 |
| empty frame, capture every frame | 1.883 | 0.773 | 2375 | 2245 | 5157 |
| 100 gabors | 3.510 | 0 | 388 | 0 | 4077 |
| 100 gabors, capture every frame | 4.074 | 0.564 | 2530 | 2123 | 5170 |
| 100 gabors, every 4th frame | 3.498 | 0.129 | 972 | 611 | 4708 |
| 100 gabors, every frame, the map in `ygfx_capture_pump()` | 4.195 | 0.736 | 207 | -126 | 370 |

`ygfx_capture_pump()` after each frame of the last row (the previous
copy's fence, map and hand-off): 2593 us mean, 5060 us p99. So the copy
costs the GPU 0.56 to 0.77 ms and the frame thread nothing measurable,
and the map costs the frame thread about 2.6 ms. Every 4th frame costs
0.6 ms a frame on average, the map's 2.6 ms in one frame of four.

Two runs before this one timed frames back to back (GPU bound, no flush
per frame). There ANGLE blocked in `ygfx_end()` on a full queue, and the
fence polls, which flush, fed the GPU earlier, so frames with capture
measured cheaper than frames without (-571 us). That method was dropped.

### Measured: no flip moved

examples/gfx/capture.c: 100 drifting gabors and a moving bar on gray,
ysp/screen.h's AUTO path (COMPOSITION), the guard held, AC, 2026-10-10,
one session, the rows in this order. Fullscreen is the panel's 1920 x 1200;
the window is 800 x 600. Files went to the NVMe SSD and were deleted
between rows. "Dropped" counts records with `dropped` > 0; "long" counts
onset intervals over 1.5 periods; end() is `ygfx_end()`'s CPU time.

| Path | Capture | Frames | Late targets | Dropped | Early | Interval max ms | Long | end() p50 / p99 / max us | Captured | Capture drops |
|---|---|---|---|---|---|---|---|---|---|---|
| fullscreen | off | 1800 | 0 | 0 | 0 | 16.672 | 0 | 129 / 305 / 642 | | |
| fullscreen | every frame, no files | 1800 | 0 | 1 | 0 | 16.675 | 0 | 1277 / 3918 / 5609 | 1802 | 0 |
| fullscreen | every 4th, no files | 1800 | 0 | 0 | 0 | 16.673 | 0 | 223 / 2773 / 4414 | 451 | 0 |
| fullscreen | off | 1800 | 0 | 0 | 0 | 16.675 | 0 | 139 / 452 / 842 | | |
| fullscreen | every frame, PPM | 600 | 0 | 0 | 0 | 16.675 | 0 | 1583 / 4189 / 5431 | 602 | 0 |
| fullscreen | every 4th, PPM | 1800 | 0 | 1 | 0 | 16.688 | 0 | 227 / 2675 / 4126 | 451 | 0 |
| fullscreen | 1 in 60 marked, manual, 32 slots | 1800 | 0 | 1 | 0 | 16.674 | 0 | 148 / 494 / 1082 | 30 | 0 |
| window | off | 1800 | 0 | 1 | 0 | 33.331 | 1 | 203 / 518 / 1106 | | |
| window | every frame, no files | 1800 | 0 | 0 | 0 | 16.670 | 0 | 598 / 1482 / 2782 | 1802 | 0 |
| window | every 4th, no files | 1800 | 0 | 0 | 0 | 16.669 | 0 | 240 / 1000 / 1631 | 451 | 0 |
| window | off | 1800 | 0 | 2 | 0 | 33.331 | 2 | 207 / 557 / 8906 | | |
| window | every frame, PPM | 600 | 0 | 0 | 0 | 16.669 | 0 | 635 / 1356 / 1853 | 602 | 0 |
| window | every 4th, PPM | 1800 | 0 | 0 | 0 | 16.672 | 0 | 243 / 1119 / 1962 | 451 | 0 |
| window | 1 in 60 marked, manual, 32 slots | 1800 | 0 | 1 | 0 | 16.669 | 0 | 203 / 538 / 1230 | 30 | 0 |

No row with capture had a
late target, an early flip or an onset interval
over 16.69 ms. The four records with `dropped` set in capture rows have no
long interval next to them: the drop is not a gap between consecutive
frames (not looked into further). The control rows in the window had the
only real gaps (33.3 ms), so nothing here ties a gap to capture. Every
chosen frame was written; the writer kept up with every frame at 1920 x
1200 in PPM (at most 5 of 6 buffers busy).

So every frame at 1920 x 1200 holds the 16.7 ms budget on this machine
with this load: `ygfx_end()` took 3.9 to 4.2 ms at p99 and 5.6 ms at most
with capture, against 0.3 to 0.5 ms without. A frame loop with more than
about 10 ms of its own CPU work leaves no room for the map: then capture
every 4th frame (the map in one frame of four), a smaller rectangle
(`desc.x`, `y`, `w`, `h`), or `desc.manual` (no map in a trial; size
`desc.slots` for the trial's frames). The knobs are `desc.every`, the
rectangle and `desc.manual`.

One session only; the AMD Linux rig and other GPUs are not measured.

### Errors: the message's cost

The laptop, Windows 11, AC, MSVC 19.44 /O2, the measurement lock held,
2026-10-10; a build with the wrapper and one without it alternated: 256
`ygfx_draw()` calls a frame for 400 frames on the simulated display's
null backend, so the queue is the whole cost. Median ns a draw over 6
runs each: 75.8 with the wrapper (runs 70.7 to 84.8), 75.6 without (73.0
to 85.5). The difference is under the run-to-run spread. `gfx_bench
--only gabors` (1 to 1000 draws a frame, ANGLE on D3D11) and
`gfx_rdk_bench` over 5 alternated rounds also showed no difference above
their noise, which is 10 to 30 % a workload on this laptop.

### Headroom: gfx_stress

`examples/gfx/stress.c` ramps one kind of load in the manual's frame
loop on the stimulus display, as bgfx's drawstress does: each level runs
120 frames, the load doubles while a level passes, and the first failing
level starts a bisection. A level fails on a dropped frame, a late
target, or a slow frame (shown two or more vblanks after the one before).
After the ramp the start load runs 600 frames, to show whether the screen
comes back to one frame per vblank. `--hold N` runs one load.

On the Linux desktop of [screen.md](screen.md), 2026-10-12 (AMD RX 6600,
GLX_OML,
1920 x 1080 at 60 Hz, fullscreen, the program cache warm):

| Kind | Result |
|---|---|
| gabors (sigma 6 px, each its own draw) | no knee up to 16384: draw phase 1.33 ms p50, 1.63 ms p99 at 16384, no drop |
| noise (full-screen layers of 4-octave gradient noise) | knee 39 layers: 39 dropped nothing in 120 frames, 40 dropped 97; back to one frame per vblank at 16 |

The draw phase is CPU time only; noise layers cost GPU time, which the
phases do not show (no timer query, docs/screen.md).

### Sub-frames: cost

The Linux desktop: i5-14500, AMD Radeon RX 6600 (Mesa 22.3.6, radeonsi,
LLVM 15.0.6), Debian 12, kernel 6.11.5-1-liquorix-amd64; GLX_OML in a 1920
x 1080 window on the 1920 x 1080 display at 59.9993 Hz; gcc 12.2 `-O3`.
Load average (1 min) 0.3 to 0.9; idle radeontop, x11vnc and Firefox ran;
no other measuring job. `gfx_bench --window --size 1920 1080 --frames
300` (the sub-frame rows): host time from `ygfx_begin()` to `ygfx_end()`'s
return, GPU time from a timer query around the frame, 300 frames a row,
3 rounds (2026-12-13); the ranges are over the rounds. Each frame has n
sub-frames, and each sub-frame gets the workload; for n > 1 the gabors
are half size, so at n = 4 the fill equals n = 1's and at n = 12 it is 3
times that (each of the 12 sub-frames rasterizes its quadrant fully; the
mask drops two channels). "In a target": the gabors drawn into a
quadrant-size target at setup, then one image a sub-frame. Every row
includes the scene's clear and the output stage.

| Workload (each sub-frame) | n | CPU mean, us | GPU p50, ms | GPU p99, ms |
|---|---|---|---|---|
| empty | 1 | 14 to 21 | 0.11 to 0.16 | 0.31 to 0.33 |
| empty | 4 | 17 to 24 | 0.15 to 0.17 | 0.31 to 0.33 |
| empty | 12 | 17 to 22 | 0.16 to 0.17 | 0.31 to 0.34 |
| gabors x 10 | 1 | 22 to 27 | 0.17 to 0.18 | 0.35 to 0.37 |
| gabors x 10 | 4 | 26 to 32 | 0.16 to 0.18 | 0.35 to 0.37 |
| gabors x 10 | 12 | 35 to 51 | 0.20 to 0.22 | 0.42 to 0.44 |
| gabors x 100 | 1 | 30 to 41 | 0.34 to 0.35 | 0.61 to 0.64 |
| gabors x 100 | 4 | 56 to 85 | 0.35 to 0.36 | 0.64 to 0.66 |
| gabors x 100 | 12 | 128 to 208 | 0.75 to 0.82 | 1.47 to 1.50 |
| gabors x 1000 | 1 | 109 to 147 | 1.96 to 2.11 | 3.53 to 3.62 |
| gabors x 1000 | 4 | 340 to 662 | 2.04 to 2.09 | 3.99 to 4.21 |
| gabors x 1000 | 12 | 1297 to 1715 | 4.10 to 5.67 | 8.50 to 8.69 |
| dots x 10000, 4 px | 1 | 53 to 73 | 0.10 | 0.34 to 0.35 |
| dots x 10000, 4 px | 4 | 51 to 72 | 0.14 to 0.16 | 0.36 to 0.39 |
| dots x 10000, 4 px | 12 | 57 to 86 | 0.22 to 0.26 | 0.60 to 0.61 |
| gabors x 100 in a target | 1 | 23 to 24 | 0.22 to 0.24 | 0.46 to 0.47 |
| gabors x 100 in a target | 4 | 24 to 27 | 0.21 to 0.23 | 0.44 to 0.45 |
| gabors x 100 in a target | 12 | 24 to 39 | 0.41 to 0.42 | 0.79 to 0.81 |
| gabors x 1000 in a target | 1 | 22 to 25 | 0.19 to 0.25 | 0.46 to 0.47 |
| gabors x 1000 in a target | 4 | 24 to 29 | 0.23 to 0.26 | 0.45 to 0.47 |
| gabors x 1000 in a target | 12 | 23 to 36 | 0.36 to 0.46 | 0.81 to 0.83 |

- The sub-frame machinery itself costs nothing measurable: the empty
  frame is the same at n = 1, 4 and 12 (its p50 moves more between rounds
  than between n; the GPU clocks down at this load).
- CPU time grows with the number of draws, n times the workload's: 12,000
  gabors (n = 12, x 1000) are 1.3 to 1.7 ms mean and 2.1 to 2.4 ms p99.
- GPU time follows the fill: n = 4 costs what n = 1 costs, n = 12 about 2
  to 3 times more.
- Against the 120 Hz input frame, 8.33 ms for all n sub-frames: every row
  fits at p99 except gabors x 1000 at n = 12 (GPU p99 8.50 to 8.69 ms),
  which misses. gabors x 100 at n = 12 uses 18 % of it at p99.
- Against 2 ms, the stretch target's frame: the input frame of a QUAD
  mode is still 8.33 ms of work time, so 2 ms is not the budget there. As
  a share, gabors x 100 at n = 4 is 0.16 ms of GPU p99 a sub-frame against
  a 2.08 ms slot, and at n = 12, 0.12 ms against 0.69 ms. The n = 1 rows
  are the same content on a 500 Hz display: gabors x 100 fits 2 ms at p99
  (0.64 ms), gabors x 1000 does not (3.6 ms).
- Static content in a target makes the cost flat in the content: x 100
  and x 1000 cost the same, and the CPU time stays at 23 to 39 us at
  n = 12. At n = 12, x 1000 drops from 4.1 to 5.7 ms to 0.36 to 0.46 ms
  (p50).

The Intel UHD Graphics 770 (the same machine's iGPU, Mesa, headless EGL,
`gfx_bench --size 1920 1080`, one round of 120 frames, frames not paced,
GPU time as ms a frame by throughput): empty 0.61 to 0.66 ms at every n;
gabors x 100 3.9 (n = 1), 4.0 (n = 4) and 10.9 ms (n = 12), so n = 12
misses 8.33 ms; gabors x 100 in a target 1.8, 1.8 and 4.2 ms; gabors x
1000 34 to 104 ms at any n.

M16 and C48: [The cost of the 32-bit scene](#the-cost-of-the-32-bit-scene).

### The cost of the 32-bit scene

A blended 128-bit pixel costs 2.3 to 2.9 times a 64-bit one on the RX
6600, at every scene size measured. The rest of the 32-bit scene's cost
at 60 Hz is the GPU's state: its clocks or its cache state (not
separated). At 60 Hz the power manager picks low clocks for light work,
and the GPU idles between frames; the held mode below changes both at
once.

#### Conditions

The Linux desktop: i5-14500, AMD Radeon RX 6600 (Mesa 22.3.6, radeonsi,
LLVM 15.0.6), Debian 12, kernel 6.11.5-1-liquorix-amd64; GLX_OML in a 1920
x 1080 window on the 1920 x 1080 display at 59.9992 Hz; gcc 12.2 `-O3`;
2026-12-13. Load average (1 min) 0.04 to 0.48 before each run (the held
runs' own CPU raised it to 0.90 once; those rows were run again at 0.48
and 0.39 and agree); radeontop (it polls the GPU), x11vnc and Firefox
idle; no other measuring job. `gfx_bench --window --size 1920 1080` with
the sub-frame rows, in two modes:

- **60 Hz**: one frame a refresh, as [Sub-frames: cost](#sub-frames-cost)
  measured: 300 frames a row,
  3 rounds of each configuration, the rounds interleaved. GPU p50 / p99 in
  ms, the ranges over the rounds.
- **Held clocks** (`--reps 120`): 120 frames back to back in each refresh,
  each timed by its own query, 1920 frames a row, 1 round (C48: 2). The
  GPU is busy, so the power manager holds its clocks high. It also runs
  the same frame again while the scene and its targets are still in the
  32 MB Infinity Cache, and the frames overlap. So held minus 60 Hz is
  the clocks and the cache state together. GPU p50 in ms.

To separate the two: pin the clocks (`power_dpm_force_performance_level`
high, which needs root; not done) and run the 60 Hz rows again. If they
then match the held rows, the clocks were the cause; if they stay slow,
the cache state was. The cache's hit rate by GPU counters would show it
directly; that also needs root.

`--clocks /sys/class/drm/card1/device/gpu_metrics` reads the gfx and
memory clocks after each flip and splits each row by memory clock.

#### Causes

| Hypothesis | Test | Result |
|---|---|---|
| The target inherits RGBA32F from the scene | The code | Ruled out: in the configuration measured, a target of format 0 was RGBA16F (`ygfx__target`) |
| Linear filtering of a 32-bit float texture, or its fallback | The code | Ruled out: the bench's targets are nearest (linear false), and the RGBA16F target is not a 32-bit float texture |
| The scene does not fit the 32 MB Infinity Cache (1920 x 1080 x 16 bytes is 33.2 MB) | 1000 gabors at held clocks (`--reps 20`), n = 1, at three window sizes, RGBA32F over RGBA16F | Ruled out as the cause of the blend-heavy cost at held clocks: 960 x 540 1.18 / 0.42 ms (2.8 times; the RGBA32F scene is 8.3 MB), 1280 x 720 2.07 / 0.71 ms (2.9 times; 14.7 MB), 1920 x 1080 3.27 / 1.21 ms (2.7 times). The ratio does not fall where the scene fits. In the 1920 x 1080 held tables below the blend-heavy rows give 2.3 to 2.6 times; together 2.3 to 2.9 |
| The 128-bit pixel: the shader's export and the blend | 1000 gabors at held clocks, n = 1, 1920 x 1080, with blending turned off in the backend (a temporary build; the image is wrong, the time is the work) | The cause: RGBA16F 1.22 ms blended, 1.21 ms not; R32F 1.20 and 1.16 ms; RGBA32F 3.28 and 1.87 ms. Writing 128-bit pixels costs 1.5 times, blending them 1.75 times more again; blending 64- and 32-bit ones costs nothing measurable |
| Writing the scene's alpha, which nothing reads | The same row with the color mask on R, G, B only (temporary build) | Ruled out: RGBA16F 1.23 ms, RGBA32F 3.29 ms |
| An opaque copy blends where it need not | Static content (1000 gabors in a target, one full-screen ADD image) at held clocks, n = 1: the image's cost over the empty frame | RGBA16F 0.116 against 0.076 ms; RGBA32F 0.209 against 0.102 ms; with blending off 0.114 and 0.124 ms. The image's cost is the 128-bit blend again (2 M pixels). The bench's image is ADD, which must read the scene; gfx cannot know that a COLOR image is opaque, so blending stays |
| The 32-bit clear or the output stage's read | The empty frame at held clocks | RGBA16F 0.08 ms, RGBA32F 0.10 ms, R32F 0.07 ms: 0.02 ms for twice the bytes |
| p99 from the GPU's state at 60 Hz, not work | The same rows at 60 Hz and at held clocks; the memory clock of each frame | The cause of the p99s, with clocks and cache state not separated (Conditions): static content with RGBA32F, 60 Hz 0.39 to 0.40 / 1.42 to 1.64 ms, held 0.21 ms. With RGBA16F 243 to 248 of 300 static frames ran at a memory clock of 96 MHz; with RGBA32F 225 to 250 ran at 541 MHz and the rest at 675 to 875 MHz, so the 32-bit scene keeps the memory busy where the 16-bit one runs from the cache. Gabors x 1000 with RGBA32F ran at 875 MHz and a mean gfx clock near 2160 MHz, and still took 4.9 to 5.1 ms p50 at 60 Hz against 3.39 ms held |
| The footprint sets the 60 Hz tail | Static content (x 1000) at 60 Hz, 600 frames, at three window sizes | 1280 x 720: RGBA16F 0.12 / 0.28, RGBA32F 0.20 / 0.38 ms (scene and target 22 MB, in the cache); 1600 x 900: 0.18 / 0.35 and 0.65 / 1.16 ms (34.5 MB); 1920 x 1080: 0.25 / 0.54 and 0.38 / 0.94 ms (one round; the 3 rounds below give 1.42 to 1.64 ms). Slow RGBA32F frames are two-valued: in one 600-frame run 42 took 1.0 to 2.1 ms, most of them 1.5 to 1.6 ms, and none matched a memory clock change read at the flip, which argues against the clocks alone, as does gabors x 1000 at 875 MHz memory and about 2160 MHz gfx (4.9 to 5.1 ms p50 at 60 Hz against 3.39 ms held). Which state they meet is not known: the counters that would tell need root |
| M16's output program | M16 on an RGBA32F scene against 8-bit output on RGBA32F, held clocks | Not the cause: 0.00 to 0.04 ms (empty 0.11 against 0.10 ms; gabors x 1000 3.42 against 3.39 ms; static x 1000 0.25 against 0.21 ms). An earlier 60 Hz run's M16 static p99, up to 1.7 ms above the RGBA32F rows, was the GPU's state at 60 Hz (clocks or cache, not separated): at 60 Hz in this run M16's static p99 was below the RGBA32F rows' (0.69 to 0.98 against 1.42 to 1.64 ms), the reverse order |

#### By scene format

Each sub-frame gets the workload; for n > 1 the gabors are half size
([Sub-frames: cost](#sub-frames-cost)). "In a target": the gabors drawn
into a quadrant-size target (n = 1: full size) of format 0 at setup, then
one ADD image a sub-frame. "RGBA32F" is 8-bit output on a forced RGBA32F
scene (the bench's `--scene 32`). "M16" is an R32F scene with RGBA32F
targets, "C48" an RGBA32F scene with RGBA32F targets: the header's
choices. "M16 on RGBA32F" is an RGBA32F scene with RGBA16F targets, and
"C48, RGBA16F targets" an RGBA32F scene with RGBA16F targets. M16 and C48
refuse QUAD12X.

60 Hz, GPU p50 / p99 in ms, 3 rounds:

| Workload (each sub-frame) | n | RGBA16F | RGBA32F | M16 on RGBA32F | M16 | C48, RGBA16F targets | C48 |
|---|---|---|---|---|---|---|---|
| empty | 1 | 0.11 to 0.16 / 0.32 to 0.42 | 0.17 to 0.23 / 0.41 to 0.45 | 0.16 to 0.22 / 0.43 to 0.49 | 0.12 to 0.14 / 0.27 to 0.43 | 0.19 to 0.22 / 0.46 to 0.49 | 0.21 to 0.25 / 0.46 to 0.57 |
| empty | 4 | 0.16 to 0.17 / 0.31 | 0.22 to 0.24 / 0.41 to 0.47 | 0.17 to 0.24 / 0.47 to 0.56 | 0.12 to 0.13 / 0.27 | 0.25 to 0.26 / 0.46 to 0.61 | 0.17 to 0.25 / 0.46 to 0.56 |
| empty | 12 | 0.16 to 0.17 / 0.31 to 0.32 | 0.22 to 0.23 / 0.42 | refused | refused | refused | refused |
| gabors x 10 | 1 | 0.17 / 0.35 | 0.26 to 0.28 / 0.53 to 0.57 | 0.28 to 0.29 / 0.55 to 0.61 | 0.15 / 0.32 | 0.28 to 0.30 / 0.57 to 0.71 | 0.28 to 0.30 / 0.57 to 0.68 |
| gabors x 10 | 4 | 0.17 to 0.18 / 0.35 to 0.38 | 0.25 to 0.28 / 0.53 to 0.58 | 0.28 / 0.55 to 0.68 | 0.14 to 0.16 / 0.32 to 0.45 | 0.28 to 0.29 / 0.57 to 0.69 | 0.29 to 0.30 / 0.57 to 0.72 |
| gabors x 10 | 12 | 0.21 to 0.22 / 0.42 to 0.55 | 0.39 to 0.40 / 0.77 to 1.04 | refused | refused | refused | refused |
| gabors x 100 | 1 | 0.26 to 0.35 / 0.61 to 0.62 | 0.56 to 0.85 / 1.75 to 1.81 | 0.77 to 0.82 / 1.76 to 1.79 | 0.28 to 0.36 / 0.61 to 0.71 | 0.53 to 0.86 / 1.79 to 1.88 | 0.53 to 0.81 / 1.77 to 1.93 |
| gabors x 100 | 4 | 0.35 to 0.38 / 0.64 to 0.67 | 0.66 to 0.86 / 1.75 to 1.80 | 0.65 to 0.87 / 1.79 to 1.82 | 0.29 to 0.39 / 0.69 to 0.72 | 0.53 to 0.83 / 1.80 to 1.83 | 0.64 to 0.91 / 1.80 to 1.86 |
| gabors x 100 | 12 | 0.62 to 0.82 / 1.74 to 1.75 | 1.36 to 1.90 / 3.62 to 3.77 | refused | refused | refused | refused |
| gabors x 1000 | 1 | 1.68 to 2.12 / 3.86 to 4.12 | 4.93 to 5.14 / 8.00 to 8.30 | 3.96 to 5.18 / 8.00 to 8.28 | 1.62 to 2.18 / 3.53 to 3.85 | 5.02 to 5.12 / 8.02 to 8.26 | 4.08 to 5.08 / 8.00 to 8.38 |
| gabors x 1000 | 4 | 1.94 to 2.13 / 4.03 to 4.28 | 3.83 to 4.79 / 7.93 to 8.21 | 3.65 to 5.35 / 8.07 to 8.35 | 2.17 to 2.50 / 3.75 to 4.03 | 3.70 to 4.96 / 8.25 to 8.39 | 4.01 to 5.16 / 8.10 to 8.51 |
| gabors x 1000 | 12 | 3.80 to 5.43 / 8.33 to 8.59 | 9.88 / 12.92 to 13.08 | refused | refused | refused | refused |
| dots x 10000, 4 px | 1 | 0.10 / 0.32 to 0.38 | 0.26 to 0.27 / 0.55 to 0.56 | 0.35 to 0.37 / 0.62 to 0.65 | 0.09 to 0.10 / 0.31 to 0.38 | 0.33 to 0.35 / 0.61 to 0.64 | 0.32 to 0.33 / 0.61 |
| dots x 10000, 4 px | 4 | 0.13 to 0.15 / 0.37 to 0.55 | 0.28 to 0.29 / 0.57 to 0.58 | 0.39 / 0.69 to 0.71 | 0.14 to 0.16 / 0.36 to 0.40 | 0.35 to 0.36 / 0.67 to 0.90 | 0.35 to 0.37 / 0.67 to 0.74 |
| dots x 10000, 4 px | 12 | 0.21 to 0.27 / 0.60 to 0.76 | 0.34 to 0.36 / 0.81 to 1.08 | refused | refused | refused | refused |
| gabors x 100 in a target | 1 | 0.20 to 0.23 / 0.46 to 0.61 | 0.33 to 0.36 / 1.42 to 1.54 | 0.36 to 0.40 / 1.29 to 1.60 | 0.36 to 0.37 / 0.51 to 1.47 | 0.36 to 0.39 / 1.61 to 1.75 | 0.47 to 0.49 / 0.68 |
| gabors x 100 in a target | 4 | 0.21 to 0.22 / 0.44 to 0.59 | 0.32 to 0.33 / 1.28 to 1.35 | 0.36 to 0.37 / 0.97 to 1.27 | 0.34 to 0.36 / 0.61 to 0.75 | 0.35 to 0.38 / 1.28 to 1.33 | 0.40 to 0.41 / 0.68 to 0.91 |
| gabors x 100 in a target | 12 | 0.38 to 0.44 / 0.86 to 1.06 | 0.62 to 0.65 / 1.51 to 1.52 | refused | refused | refused | refused |
| gabors x 1000 in a target | 1 | 0.21 to 0.24 / 0.46 to 0.61 | 0.39 to 0.40 / 1.42 to 1.64 | 0.41 to 0.42 / 0.69 to 0.98 | 0.35 to 0.40 / 0.52 to 0.53 | 0.34 / 0.70 to 1.07 | 0.49 to 0.54 / 0.70 |
| gabors x 1000 in a target | 4 | 0.21 to 0.24 / 0.45 to 0.52 | 0.29 to 0.39 / 1.04 to 1.34 | 0.40 to 0.41 / 0.70 to 0.99 | 0.45 to 0.46 / 0.71 to 0.97 | 0.33 to 0.40 / 0.76 to 1.31 | 0.43 to 0.49 / 0.69 to 0.94 |
| gabors x 1000 in a target | 12 | 0.48 to 0.52 / 1.09 | 0.59 to 0.74 / 1.60 | refused | refused | refused | refused |

Held clocks, GPU p50 in ms (p99 within 0.05 ms of p50 in most rows; the
first frames after each flip, before the clocks rise, give p99s up to
0.3 ms above it):

| Workload (each sub-frame) | n | RGBA16F | RGBA32F | M16 on RGBA32F | M16 | C48, RGBA16F targets | C48 |
|---|---|---|---|---|---|---|---|
| empty | 1 | 0.08 | 0.10 | 0.11 | 0.07 | 0.11 | 0.11 |
| empty | 4 | 0.08 | 0.10 | 0.11 | 0.07 | 0.11 | 0.11 |
| empty | 12 | 0.08 | 0.11 | refused | refused | refused | refused |
| gabors x 10 | 1 | 0.09 | 0.13 | 0.14 | 0.08 | 0.14 | 0.14 |
| gabors x 10 | 4 | 0.09 | 0.13 | 0.14 | 0.08 | 0.14 | 0.14 |
| gabors x 10 | 12 | 0.11 | 0.20 | refused | refused | refused | refused |
| gabors x 100 | 1 | 0.17 | 0.40 | 0.42 | 0.17 | 0.41 to 0.42 | 0.41 |
| gabors x 100 | 4 | 0.18 | 0.41 | 0.43 | 0.18 | 0.42 to 0.43 | 0.43 |
| gabors x 100 | 12 | 0.45 | 1.10 | refused | refused | refused | refused |
| gabors x 1000 | 1 | 1.29 | 3.39 | 3.42 | 1.30 | 3.41 to 3.42 | 3.42 |
| gabors x 1000 | 4 | 1.38 | 3.50 | 3.53 | 1.39 | 3.52 to 3.53 | 3.52 to 3.53 |
| gabors x 1000 | 12 | 4.15 | 10.28 | refused | refused | refused | refused |
| dots x 10000, 4 px | 1 | 0.08 | 0.11 | 0.12 | 0.07 | 0.12 | 0.12 |
| dots x 10000, 4 px | 4 | 0.09 | 0.12 | 0.16 | 0.09 | 0.14 | 0.14 |
| dots x 10000, 4 px | 12 | 0.17 | 0.23 | refused | refused | refused | refused |
| gabors x 100 in a target | 1 | 0.11 | 0.18 | 0.22 | 0.21 | 0.20 | 0.34 |
| gabors x 100 in a target | 4 | 0.11 | 0.18 | 0.20 | 0.12 | 0.20 | 0.24 |
| gabors x 100 in a target | 12 | 0.21 | 0.39 | refused | refused | refused | refused |
| gabors x 1000 in a target | 1 | 0.11 | 0.21 | 0.25 | 0.23 | 0.23 | 0.40 |
| gabors x 1000 in a target | 4 | 0.11 | 0.20 | 0.23 | 0.13 | 0.21 | 0.31 |
| gabors x 1000 in a target | 12 | 0.23 | 0.41 | refused | refused | refused | refused |

- M16 costs what 8-bit output costs, within 0.01 ms at held clocks, in
  every row but static content. Gabors x 1000 a sub-frame at QUAD4X take
  3.75 to 4.03 ms p99, against 8.07 to 8.35 ms on an RGBA32F scene (a
  miss against a 120 Hz input frame's 8.33 ms); x 100 0.69 to 0.72 ms
  against 1.79 to 1.82 ms.
- Static content with M16 costs about what it costs on an RGBA32F scene
  with RGBA16F targets at held clocks (0.21 to 0.23 against 0.22 to 0.25
  ms at n = 1; at n = 4 0.12 to 0.13 against 0.20 to 0.23 ms), with
  16-bit precision. Its 60 Hz p99 is 0.51 to 0.53 ms at n = 1 against
  0.69 to 1.60 ms, but one round gave 1.47 ms for x 100: the clock tail
  is smaller, not gone.
- C48 costs what RGBA32F costs: 2.4 to 2.7 times RGBA16F on blend-heavy
  frames at held clocks, and gabors x 1000 a sub-frame at QUAD4X misses
  8.33 ms at p99 (8.10 to 8.51 ms). Its static content costs 0.04 to
  0.17 ms more at held clocks for the RGBA32F target, and its 60 Hz p99 is lower (0.68 to 0.94
  against 0.70 to 1.75 ms).
- At 60 Hz every row is slower than at held clocks: RGBA16F gabors x
  1000 take 1.68 to 2.12 ms p50 against 1.29 ms. Whether held clocks
  alone would give the held numbers is not known (Conditions says what
  would tell); on Linux holding the clocks takes root
  (`power_dpm_force_performance_level` high or a compute power profile)
  and was not measured.

### The filly probe again

The probe's program (`tests/probe/filly/filly_ysp.cpp` on the
`filly-probe` branch) was built in a scratch copy, 2026-11-18, with three
changes: route (a)'s texture from
`ygfx_texture_shared()` (rows `BOTTOM_UP`, `GL_RGBA8`, the sRGB
encoding) in place of raw GL, the import and its reset; filly's time
marked to `YSCR_PHASE_EXTENSION` in place of `_SCRIPT`; and the pixel
check against the CPU copy uploaded top first (upright) and, as a
control, turned over. The copy is not in the repository: it needs filly
and a Filament build, and the probe's branch keeps the original. The
Linux desktop of the probe (RX 6600, Mesa 22.3.6, GLX_OML, a 1024 x 768
window, every present a copy), Filament 1.80.1, filly v0.5.0,
`samples/horse.glb`, frame thread at normal priority:

| Check | Result |
|---|---|
| `--check`, 12 poses: the shared texture against the CPU copy, upright | 0 values differ (max 0); against the copy turned over, 198,866 differ; outside the model, 0 differ from the output before filly |
| 3,600 frames, 512 x 512 (load average 0.39 at the start) | filly 0.130 / 0.183 / 0.252 ms (p50 / p99 / max, the probe's clock); the record's `EXTENSION` phase 0.130 / 0.183 / 0.253, `SCRIPT` 0; dropped 0, late 0; interval p99 16.668 ms, none over 1.5 periods |
| 3,600 frames, 1920 x 1080 (load average 0.17) | filly 0.138 / 0.178 / 0.208 ms; `EXTENSION` 0.138 / 0.179 / 0.209, `SCRIPT` 0; dropped 0, late 0; interval p99 16.669 ms |
| gfx begin..end (CPU) | 0.010 / 0.026 ms (512), 0.009 / 0.030 ms (1080), against 0.014 / 0.031 and 0.011 / 0.025 in the probe |

The record's phase and the probe's own clock around filly's calls agree
within 1 us at p50.

### Bindings: N gabors and a bound tween for 10 minutes

`tests/probe/vis/gfx_loop.py` and `gfx_loop_mex.m` (`gfx_run.sh`): N
gabors (sigma 6 px, 48 px across) on a grid over the screen, as one
DrawList of N stimuli or one instances stimulus of N elements; a
`ysp.timeline` Timeline (a `ysp_timeline` handle in MEX) drives every
gabor's contrast (a yoyo tween, 0.1 to 0.5 in 1 s) and phase (1 cycle/s)
through `bind()`, and the gfx evaluates it at each frame's predicted onset.
A frame is three calls whatever N: the screen's begin, `frame(scene)`,
the screen's flip. The records are kept for the run (Python `f.done`; MEX
a `'frame', 'row'` screen and the records matrix). The laptop of
[av_probe.md](av_probe.md) (i7-1360P, Iris Xe, internal panel 1920 x 1200
at 60 Hz, Windows 11 26200), fullscreen, AUTO (COMPOSITION), AC, every run
through the timing guard (load 0 to 15 % at its start), CPython 3.12.11,
MATLAB R2023a and Octave 10.1, 2026-10-27,
11:50 to 14:32. No photodiode: every tier is the record's. Work is the
DRAW phase: from the return of `yscr_begin()` to the call of
`yscr_flip()`, everything the host does in the frame through the binding.

| Host | N, as | Records | Missed (vblanks) | Late target | Residual us p50 / p99 | Work ms p50 / p99 / max | Path; tier |
|---|---|---|---|---|---|---|---|
| Python 3.12 | 100, list | 36001 | 0 (0) | 1 | 4.3 / 111.4 | 0.30 / 0.78 / 4.65 | independent; t1 35919, t2 82 |
| MATLAB R2023a | 100, list | 36002 | 0 (0) | 0 | 2.0 / 113.6 | 0.43 / 1.03 / 14.74 | independent; t1 35944, t2 58 |
| Octave 10.1 | 100, list | 36000 | 1 (2) | 0 | 1.1 / 100.3 | 0.54 / 1.26 / 2.53 | independent; t1 35973, t2 27 |
| Python 3.12 | 1000, list | 35998 | 2 (2) | 2 | 1.0 / 89.7 | 1.08 / 1.89 / 12.82 | independent; t1 35990, t2 8 |
| MATLAB R2023a | 1000, list | 36000 | 2 (2) | 0 | 1.9 / 108.8 | 1.30 / 2.30 / 4.15 | independent; t1 35962, t2 38 |
| Octave 10.1 | 1000, list | 36001 | 1 (1) | 0 | 1.4 / 106.8 | 1.71 / 2.58 / 6.18 | independent; t1 35977, t2 24 |
| Python 3.12 | 100, instances | 36002 | 0 (0) | 0 | 2.2 / 116.8 | 0.28 / 0.63 / 2.43 | independent; t1 35949, t2 53 |
| MATLAB R2023a | 100, instances | 36002 | 0 (0) | 0 | 2.0 / 116.5 | 0.41 / 0.88 / 4.78 | independent; t1 35943, t2 59 |
| Octave 10.1 | 100, instances | 36002 | 0 (0) | 0 | 2.6 / 113.8 | 0.54 / 1.07 / 3.10 | independent; t1 35955, t2 47 |
| Python 3.12 | 1000, instances | 36002 | 0 (0) | 0 | 1.0 / 93.1 | 0.29 / 0.69 / 2.25 | independent; t1 35975, t2 27 |
| MATLAB R2023a | 1000, instances | 36002 | 0 (0) | 0 | 1.5 / 108.6 | 0.45 / 0.97 / 3.18 | independent; t1 35971, t2 31 |
| Octave 10.1 | 1000, instances | 36002 | 0 (0) | 0 | 1.2 / 102.1 | 0.62 / 1.18 / 2.45 | independent; t1 35961, t2 41 |

No frame was occluded. What the table shows:

- **The host is out of the per-stimulus work.** With the stimuli in a list
  or in instances, a frame is three calls, and the work grows with what C
  does, not with host calls: 1000 instances cost what 100 do (one draw,
  one bound template), and 1000 list items cost 0.8 to 1.2 ms more than
  100 at the median (1000 draws packed, 2000 bindings written) in every
  host. The host's own share is the difference between the hosts: 0.1 to
  0.2 ms in MATLAB and 0.25 to 0.65 ms in Octave over Python.
- **Against av_probe.md** (N = 100, a call per stimulus, fullscreen: work
  p99 1.4 to 2.5 ms in Python 3.12, 2.8 ms in MATLAB, 5.1 ms in Octave):
  100 stimuli in a list here have p99 0.78, 1.03 and 1.26 ms, and 1000
  stimuli in a list 1.89, 2.30 and 2.58 ms, under the probe's 100. Every
  p99 is under 2.6 ms against a 16.7 ms frame.
- **Misses.** 6 frames missed in 432,014 records, each with host work
  under 1.8 ms: the system's (Octave's frame 492 had 0.44 ms). The two
  frames with host work over 8 ms dropped no vblank: MATLAB's frame 0
  (14.7 ms, first-use costs) and one Python frame (12.8 ms at frame
  17432, with `gc.freeze()` on; the cause was not traced), which its record
  flags LATE_TARGET. The other late targets were Python's frame 0 (1.9 ms)
  and one frame of 1.6 ms.
- **Residuals** as in screen.md's minimal frame: p50 1 to 4 us, p99 90 to
  117 us from stretches flagged GRID_UNSTABLE.

### Bindings: the open started while the screen settles

`tests/probe/vis/gfx_open.py`: the time from `Screen()` to the end of
`Gfx()` (prime included), the gfx opened after the screen
or started in the screen's hook (`Screen(gfx=...)`), with a cold program
cache (an empty folder) and a warm one (the same folder again); 3 rounds.
The i7-1360P laptop, Iris Xe, Windows 11, AC, the measurement lock held,
CPython 3.12, 2026-10-27.

| s from Screen() to a Gfx that draws | after, cold | started, cold | after, warm | started, warm |
|---|---|---|---|---|
| fullscreen | 2.50, 3.15, 3.25 | 2.28, 2.41, 3.00 | 0.65, 0.74, 0.77 | 0.69, 0.70, 0.71 |
| 1280 x 720 window | 4.93, 9.76, 10.67 | 6.10, 6.15, 7.45 | 4.25, 4.29, 4.30 | 4.28, 4.29, 4.36 |

With a cold cache the start in the hook saved 0.7 s fullscreen and 3.6 s
in a window at the median; with a warm cache (the default after the first
run on a machine) the two do not differ beyond the spread. A window took
4.2 to 4.4 s warm, against the 2.5 s of settling the screen states; the
rest was not traced. The 14 programs came from the cache in every warm
open.

### Bindings: the scene against C

In a real window on the laptop, local only (`YSP_VIS_WINDOW=1 pytest
tests/test_window.py`, `test_mex_vis_window.m`), 2026-10-27: five stimuli
made through the binding (a gabor, a grating in a cosine-edged circle, a
stroked rounded rect, a star placed by its corner, binary noise) draw the
same scene, bit for bit, as the same stimuli made with the constructors
in C (`yv_gfx_c_scene()`), and instances match the same gabors drawn one
by one within 2e-5. Two texts (`tests/test_text_window.py`) draw the same
scene, bit for bit, as the same texts made in C with pack/layout and
`ygfx_crun()` (`yv_ctext_setup()`): "Hello, world" in Segoe UI at 40 px;
and Latin, CJK and Arabic from a Segoe UI and YaHei list, wrapped at 220
px, line height 1.2, a green span, turned 20 degrees about its top-left.
The ink drawn lies inside the boxes of `glyphs()` and `words()`.

### Text: measured

The laptop of [av_probe.md](av_probe.md) (i7-1360P, 4 P and 8 E cores,
Iris Xe, internal panel 1920 x 1200 at 60 Hz, Windows 11 26200, AC),
every run through the timing guard (load 0 to 20 % at its start),
CPython 3.12, MATLAB R2023a and Octave 10.1, 2026-10-27, 16:34 to
17:06. No photodiode: every tier is the
record's. No timing tier is claimed for text.

**A layout** (`tests/probe/vis/text_cost.py`, `text_cost_mex.m`, on the
simulated display: CPU time). One text set alternately to two strings of
its class whose glyphs are built, Segoe UI: the call (`t.text = s`;
`ysp_gfx('set', t, 'text', s)`) and the layout's own `layout_time`
(Skribidi and the conversion into runs). Python: per call, 3000 calls in
3 rounds interleaved over the cases; MATLAB and Octave: the mean of 2000
calls in one tic and toc (Octave's toc on Windows resolves about 1 ms),
and `layout_time` per call from the C clock. Microseconds:

| Text | Python call p50 / p90 | MATLAB call mean | Octave call mean | `layout_time` p50, Python / MATLAB / Octave |
|---|---|---|---|---|
| a word, 5 characters, 64 px | 2.6 / 2.7 | 9.8 | 13.3 | 2.0 / 4.6 / 6.3 |
| a sentence, 44 characters, 32 px | 8.0 / 8.8 | 16.0 | 16.3 | 7.4 / 12.9 / 6.9 |
| a paragraph, 520 characters, 20 px, wrapped at 600 px (8 lines) | 73.9 / 77.1 | 129.7 | 61.5 | 72.7 / 93.6 / 59.4 |
| an Arabic sentence, 34 characters | 10.7 / 11.0 | 14.6 | 14.5 | 9.9 / 11.8 / 8.7 |

The largest single call: 22 to 499 us for a word, 168 to 871 us for the
paragraph. The same C work spread by up to 2 times between the runs (the
first Python run, not interleaved: word 12.0 us, paragraph 78.2 us at the
median), which this machine's P and E cores and clocks can explain; the
cause was not traced. What it means: a word or sentence changed between
trials costs 3 to 16 us of a 16.7 ms frame, a page 0.06 to 0.13 ms. The
first layout of the paragraph in a font with no glyph built took 0.92 ms:
0.26 ms layout, 0.55 ms building 29 glyphs, 0.07 ms uploading them.

**Texts in a frame** (`tests/probe/vis/text_loop.py`, `text_loop_mex.m`,
`text_run.sh`): 60 s fullscreen, AUTO (an independent flip), a frame is
the screen's begin, `frame(scene)`, the screen's flip; work is the DRAW
phase (the host's time from begin's return to the flip call). `words`:
N one-word texts (6 to 9 letters, 28 px, Segoe UI) in one DrawList;
`page`: one text of 520 characters, 20 px, wrapped at 600 px; `label`: 10
words and a label laid out again every frame ("frame 123", inside the
work).

| Scene | Host | Records | Missed (vblanks) | Work ms p50 / p99 / max | Tier |
|---|---|---|---|---|---|
| 100 words | Python 3.12 | 3601 | 1 (1) | 0.99 / 2.29 / 2.74 | t1 all |
| 100 words | MATLAB R2023a | 3601 | 1 (1) | 1.22 / 2.67 / 6.46 | t1 all |
| 100 words | Octave 10.1 | 3602 | 0 (0) | 1.31 / 2.89 / 5.10 | t1 all |
| a page | Python 3.12 | 3601 | 1 (1) | 0.39 / 0.92 / 1.49 | t1 all |
| a page | MATLAB R2023a | 3602 | 0 (0) | 0.51 / 1.26 / 3.82 | t1 all |
| a page | Octave 10.1 | 3602 | 0 (0) | 0.63 / 1.38 / 1.76 | t1 all |
| label + 10 words | Python 3.12 | 3602 | 0 (0) | 0.51 / 1.23 / 3.52 | t1 all |
| label + 10 words | MATLAB R2023a | 3602 | 0 (0) | 0.72 / 1.69 / 3.01 | t1 all |
| label + 10 words | Octave 10.1 | 3602 | 0 (0) | 0.79 / 1.75 / 2.95 | t1 all |

- 100 words, a page, and a label laid out every frame fit the frame in
  every host: work p99 under 3 ms, at most one missed frame a minute.
- 500 words, with each curve run an instanced draw of its own, missed
  156 (Python), 176 (MATLAB) and 244 (Octave) frames a minute, with the
  host's work at p50 3.65, 4.21 and 4.72 ms, p99 8.43, 8.94 and 9.59 ms,
  max 12.03, 11.91 and 26.37 ms: the submission of 500 instanced draws in
  `ygfx_end()` (1 to 5 ms) came before most of the frame's GPU work
  (about 9 ms), and 500 texts took 1500 draw blocks. Batched runs cut it
  to 0.3 to 0.5 % of the frames in every host, most at the run's start,
  with work p99 1.8 to 2.4 ms ([Text runs batched](#text-runs-batched)).
  Text that does not move can go in one text (the page: 0.39 to 0.63 ms)
  or, static, in a target drawn once (ysp/gfx.h CURVE RUNS: 0.5 ms a
  page), which the binding does not expose.
- The host's share is the difference between the hosts: MATLAB 0.1 to 0.6
  ms and Octave 0.2 to 1.1 ms over Python at the median.

### Text build time on the simulated clock

`gfx_text --sim` prints 5 ms for Segoe
UI's 95 glyphs and 171 ms for Microsoft YaHei's 1728 (the laptop, MSVC
19.44 Release, 2026-10-14).

### Test run time

The laptop and its WSL2, 2026-10-06 to 2026-10-08, the WSL and emcc
runs with other work running:

| Run | Wall time |
|---|---|
| default (Iris Xe, 5 text conditions) | 61 s |
| `YGFX_TEST_FULL=1` (Iris Xe, WARP, SwiftShader, 24 conditions) | 278 s |
| WSL Ubuntu 22.04, gcc 11.4, the CPU half and llvmpipe: -O2 default / full / ASan + UBSan | 41 / 86 / 46 s |
| emcc 6.0.10: the CPU half | 1.1 s |

Every run passes. The full run's values, line for line, equal those of a
run of every renderer and every text condition without threads (the
laptop, 2026-10-06).
