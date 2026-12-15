# Graphics rebuild of ioquake3 on Unreal Engine 5.9

Date: 13 December 2026. Target engine: Unreal Engine 5.9, released 10 December 2026. It is the last planned major UE5 release. UE6 drops Blueprints and the Actor gameplay framework. This rebuild should use UE as a renderer and content host, and keep gameplay in ioquake3, so that UE6 change does not swallow the project.

This document is an effort and architecture analysis. It does not change the engine.

## Scope

In scope:

- The picture: world surfaces, inline brush models (doors, platforms, buttons, trains), static map props, player and weapon meshes, items, projectiles, sprites, beams, rails, lightning, decals, dynamic lights, sky, fog, portals and mirrors, post effects, and the 2D pass that already draws the HUD, menu, and console.
- Rebuilding the stock Quake III Arena models, maps, textures, and shaders as Unreal assets.
- A host that presents those assets with Nanite, Lumen, and UE materials.

Out of scope:

- Networking, snapshots, the virtual machine, game logic, bot AI, collision, movement, weapons, and server rules.
- Rewriting `cgame`, `game`, `q3_ui`, or `ui`.
- Audio, except that the existing client keeps playing it.
- Mod compatibility beyond "a map or model that has been through the importer can show up."

The gameplay map stays the `.bsp` that `code/qcommon/cm_*.c` already loads. The Unreal level is a second, visual copy of that map. Hitscan, rockets, and player boxes keep using the BSP. If the visible wall and the clip wall disagree, the game looks wrong even though the simulation is unchanged.

## What the client draws today

ioquake3 loads the renderer through `refexport_t` in `code/renderercommon/tr_public.h` (`REF_API_VERSION` 8). `cgame` builds a scene. The renderer draws it. The two in-tree backends are `code/renderergl1` (about 21,000 lines) and `code/renderergl2` (about 32,000 lines plus 1,900 lines of GLSL). `code/renderercommon` (about 5,500 lines) is image loading, fonts, and the shared types.

The OpenGL 2 backend already has HDR, tonemapping, auto-exposure, cascaded sun shadows, SSAO, and optional normal, specular, deluxe, and parallax maps (`docs/opengl2-readme.md`). Those features are off or modest on purpose. A UE host is a new place to put the scene, not another GLSL pass on this backend.

Each frame the client sends:

| Call | What it carries |
| --- | --- |
| `LoadWorld` | The `.bsp` to draw. |
| `AddRefEntityToScene` | One model, sprite, beam, rail, lightning bolt, or portal marker. Up to 1023 of them (`MAX_REFENTITIES`). |
| `AddPolyToScene` | Marks, particles, and other free triangles. |
| `AddLightToScene` / `AddAdditiveLightToScene` | Up to 32 dynamic lights. The intensity argument is the radius in Quake units. |
| `RenderScene` | Camera: `fov_x`, `fov_y`, origin, axis, time, area mask, hyperspace flag. |
| `DrawStretchPic` | HUD, menu, console, and crosshair quads. |
| `DrawStretchRaw` / `UploadCinematic` | RoQ video frames. |
| `MarkFragments` | Projects a decal onto world triangles. |
| `LerpTag` / `ModelBounds` | Tag matrices and bounds. `cgame` uses these before it submits entities. |

`refEntity_t` in `code/renderercommon/tr_types.h` is the whole dynamic vocabulary:

- `RT_MODEL`, `RT_POLY`, `RT_SPRITE`, `RT_BEAM`, `RT_RAIL_CORE`, `RT_RAIL_RINGS`, `RT_LIGHTNING`, `RT_PORTALSURFACE`.
- Frame and `oldframe` with `backlerp`. MD3 animation is a lerp between two complete vertex frames, not a skeleton.
- `axis` plus `nonNormalizedAxes` for scale. Powerup shells are a second, slightly expanded copy of the player.
- `customShader`, `customSkin`, `shaderRGBA`, `shaderTime`, `shaderTexCoord`.
- `RF_FIRST_PERSON`, `RF_THIRD_PERSON`, `RF_DEPTHHACK`, `RF_NOSHADOW`, `RF_MINLIGHT`, `RF_LIGHTING_ORIGIN`, `RF_WRAP_FRAMES`, `RF_CROSSHAIR`.

What the client draws is the compiled BSP (`code/qcommon/qfiles.h`), not the file the mapper saved. That compiled file is the output of a Radiant `.map`. The section below is the source the port should read.

- Surfaces are `MST_PLANAR`, `MST_TRIANGLE_SOUP`, `MST_PATCH` (quadratic Bezier grids), or `MST_FLARE`.
- Vertices carry position, albedo UV, lightmap UV, normal, and color.
- Lightmaps are 128×128 pages (`LUMP_LIGHTMAPS`). The light grid (`LUMP_LIGHTGRID`) lights moving models.
- Inline models (`*1`, `*2`, …) are the moving brush entities. Doors and lifts are these meshes with a new origin each frame.
- Fog is `LUMP_FOGS`: a shader name plus the brush that contains it.
- The entity lump is text. `misc_model` props are usually baked into draw surfaces by q3map2. The ones that still move arrive later as ref entities.

Model files the loaders accept (`code/renderergl1/tr_model.c` and the GL2 copy):

- `.md3`: stock content. Vertex frames, up to 1024 frames, 32 surfaces, 16 tags. Tags such as `tag_weapon` and `tag_torso` are how the player is bolted together. `cgame` already does that bolting and submits placed entities.
- `.mdr`: skeletal format used by other id Tech 3 games. Not used by stock Arena.
- `.iqm`: skeletal format for mods. Not used by stock Arena.

Shaders are text scripts, parsed in `tr_shader.c`. A stage can set blend mode, alpha test, `rgbGen`, `alphaGen`, `animMap`, `tcGen` (`texture`, `lightmap`, `environment`, `vector`), and `tcMod` (`scroll`, `rotate`, `scale`, `stretch`, `turb`, `transform`, `entityTranslate`). A shader can also `deformVertexes` (`wave`, `normal`, `move`, `bulge`, `autoSprite`, `autoSprite2`, `text0`–`text7`) and declare `skyparms`, `fogparms`, or a portal. Sort order runs from sky and opaque through decal, banner, fog, underwater, and several blend buckets. Stock `baseq3` ships on the order of a thousand of these definitions. Most of them are repeats of a few patterns.

Stock Quake III Arena, final PC set, is 35 maps: 19 deathmatch (`q3dm1`–`q3dm19`), 6 tournament (`q3tourney1`–`q3tourney6`), 5 capture-the-flag (including `q3tourney6_ctf`), plus the remaining retail arenas in that count of 35. There are 25 player models. Each is three MD3 parts (head, upper, lower), an `animation.cfg`, and skins. Weapons, ammo, armor, health, powerups, projectiles, and gibs are a few dozen more MD3s. Team Arena is a second pack of similar shape. Leave it until `baseq3` plays.

The pk3s are not in this repository. The engine is GPL. The maps, models, textures, and sounds are id Software assets and are not covered by that license.

## Radiant saves the map, and it is not in this repo

Quake III maps are authored in Radiant. The editor writes a text `.map`. q3map2 compiles that `.map` into the `.bsp` the game loads. ioquake3 never shipped the editor. `README.md` says the map editor and the compiling tools are not included, and points at GtkRadiant.

What is on GitHub:

| Project | Where | What it is |
| --- | --- | --- |
| ioquake3 | [ioquake/ioq3](https://github.com/ioquake/ioq3) | Engine only. No Radiant, no q3map2. |
| Q3Radiant 200f and the original q3map | The 2005 id drop, [id-Software/Quake-III-Arena](https://github.com/id-Software/Quake-III-Arena) under `q3radiant/` and `q3map/`. `docs/id-readme.txt` still names those directories. ioq3 removed them. | The editor id used, frozen at the source release. |
| GtkRadiant | [TTimo/GtkRadiant](https://github.com/TTimo/GtkRadiant). The site ioq3 names is `http://icculus.org/gtkradiant/`. | The maintained editor. Supports Quake III Arena. q3map2 lives in `tools/quake3/q3map2`. |
| NetRadiant | Development on [gitlab.com/xonotic/netradiant](https://gitlab.com/xonotic/netradiant). GitHub mirror: [xonotic/netradiant](https://github.com/xonotic/netradiant). | Community fork of GtkRadiant 1.5. |
| NetRadiant-custom | [Garux/netradiant-custom](https://github.com/Garux/netradiant-custom) | Active fork. Quake III and Quake Live are its main targets. Its q3map2 can export a BSP as JSON. |

There is no `ioquake/radiant` repository. The editor to build against is GtkRadiant or NetRadiant-custom, as a separate GPL tree.

A `.map` is the geometric source of one level:

- Entity 0 is `worldspawn`. Every other entity is a classname plus key/value pairs.
- A brush is one convex solid. Each face is a plane, a shader path, and a texture projection (offset, rotation, scale, or a `brushDef` texture matrix).
- A curve is `patchDef2`: a shader plus a grid of Bezier control points, each with position and UV.
- Brush entities (`func_door`, `func_plat`, `func_button`, `func_rotating`, `func_bobbing`, `func_pendulum`, `func_train`, `func_static`) own the brushes that the compiler turns into inline models `*1`, `*2`, and so on.
- `misc_model` is a point entity. Its `model` key is an MD3 path, plus origin, angle, and scale. The mesh itself is not inside the `.map`.
- `light` entities store origin, radius (`light`), and `_color`.
- Caulk, nodraw, clip, weapclip, hint, and areaportal faces are in the file and must not become visible meshes.

The `.map` does not contain lightmaps, the light grid, PVS, or the final triangle lists. q3map2 produces those when it builds the BSP. Unreal does not need that compile for the picture. It needs the brushes, the curves, the entity grouping, and the texture projection.

Retail Arena did not ship those `.map` files. `pak0.pk3` contains the compiled `.bsp` only. The GPL drop included the editor and the compiler, not the map sources. Quake 1's `.map` sources were released later. Quake III's were not. A mod or a new map usually has a `.map` on the author's disk and only a `.bsp` in the pk3. The porter takes a `.map` when one exists, and falls back to the BSP when the Radiant file was never published.

## Why a third renderer library does not fit

`GetRefAPI` looks like a place to plug Unreal in. It is the wrong seam.

Unreal Engine 5.9 owns the process, the window, the frame, the GPU device, and the content registry. It is not a DLL that draws `refEntity_t` and returns. Embedding the editor or the engine runtime inside `ioquake3.exe` means fighting that ownership for the life of the project. The OpenGL backends are about 30,000 lines because the scene model is small. The UE runtime is a different product.

UE 5.9 also does not import the files the renderer understands. There is no BSP loader, no MD3 loader, no Quake shader script, no lightmap-page plus light-grid path. Interchange imports FBX, glTF, and USD into static meshes, skeletal meshes, and materials. Nanite and Lumen then want opaque or masked materials, real scale, and authored roughness and normals. A live interpreter of `tcMod turb` will not become a Lumen scene by itself.

So the work splits in two: a thin scene pipe out of the existing refresh API, and a UE 5.9 project that already contains rebuilt assets.

## Host

Two processes, one scene description, no Unreal headers inside the GPL tree.

**ioquake3** keeps the client, the server, the virtual machine, collision, prediction, input polling, and sound. A new refresh backend, `renderer_unreal`, implements `refexport_t` by recording registrations and forwarding the scene. It links no UE code. Asset ids on the wire are the path strings passed to `RegisterModel`, `RegisterShader`, and `LoadWorld`.

**Unreal** owns the window and the swap chain. A game target with almost no gameplay reads the latest scene and applies it to meshes, lights, Niagara systems, fog, and a screen-space quad list for the 2D pass. Presentation is vsynced here. ioquake3 runs its own loop and publishes the newest interpolated scene. The acceptable cost is about one frame of latency.

Input stays in ioquake3 only if UE forwards raw mouse, keyboard, and focus into the client each tick. The client already turns those events into movement commands. That forwarding is host work. It is not a change to `cl_input.c`'s rules.

A shared-texture prototype, where ioquake3 keeps the window and UE renders offscreen, is a useful first spike. It becomes painful as soon as focus, resize, Alt-Enter, and device loss show up. The shipping shape is the UE window.

Crash and license isolation fall out of the split. The GPL program and the UE program talk over a socket or shared memory using a POD protocol defined in this project. UE 5.9's EULA (10 December 2026) allows distributing engine source, including modifications, and raises the royalty threshold to $10 million of revenue. That does not make the engine GPL-compatible. Keep the codebases in separate binaries.

## Scene protocol

Version the protocol. Keep it a mirror of the refresh API, with paths instead of `qhandle_t`.

Per session:

- Map name and BSP checksum. UE loads `/Game/Maps/<name>` only when the checksum matches the asset's stored checksum. A mismatch is a missing-picture error, not a silent slide of the geometry.
- Registration table: model path, shader path, skin path.

Per frame:

- `refdef_t` fields that affect the picture: viewport, both FOVs, view origin, view axis, time in milliseconds, `rdflags`, area mask.
- Ref entities, copied as values, with model and shader paths.
- Dynamic lights: position, radius, color, additive flag.
- Poly groups: shader path, verts (position, UV, color).
- 2D quads: shader path, position, size, UV rect, color.
- Cinematic uploads: width, height, RGBA.

`cgame` already interpolates between snapshots. Forward the interpolated poses. Do not run a second animation clock in UE for gameplay meshes. UE animation graphs are for the rebuilt cinematic and UI characters, if any.

Frame ranges in `animation.cfg` stay on the ioquake3 side. The UE skeletal mesh, if used, is a visual stand-in posed by the same frame index, or the bridge sends the skinned matrices. Prefer sending the frame index plus `backlerp` and letting UE blend the two frames, once those frames exist on the mesh.

## Coordinates and scale

Quake III is right-handed, X forward, Y left, Z up. Unreal is left-handed, X forward, Y right, Z up, in centimeters.

Convert positions with `(x, y, z) -> (x, -y, z) * scale`, and flip triangle winding. Convert axes the same way. `fov_x` and `fov_y` on `refdef_t` are already the camera the client wants, including widescreen. Feed them to the UE camera. Do not apply a second aspect correction.

Use `scale = 2.54` (one Quake unit as one inch). A standing player box is 56 units tall (`-24` to `+32`), which becomes about 142 cm. Lumen, auto-exposure, and light falloff are built for that kind of size. A scale of 1 makes the world a miniature and the lighting looks like a toy.

Lock this scale in the importer and in the bridge. One constant, used by both.

## Maps

Each stock map becomes one UE level. The mesh comes from the Radiant `.map`. The BSP stays the collision file and the thing the server checksums.

The porter turns Radiant geometry into meshes like this:

| In the `.map` | Unreal result |
| --- | --- |
| `worldspawn` brush, a visible shader | Faces of that convex solid, UVs from the texture projection, grouped into the static world mesh by shader. |
| `patchDef2` | Tessellated Bezier grid. Subdivision matches q3map2 (`patchSubdivisions`, or the curve's own spacing) and is recorded in the manifest. |
| Brush entity (`func_door` and the other `func_*` movers) | Its own static mesh. The bridge moves it each frame. The BSP inline index (`*1`, `*2`, …) is the name that ties the mesh to the ref entity. |
| `misc_model` | An instance of the converted MD3 at the entity origin, angle, and scale. Not baked into the world mesh. |
| `light` | A light record (origin, radius, color) for the UE level. Not a baked lightmap. |
| Caulk, nodraw, clip, hint, areaportal, trigger brushes | Omitted from the picture. They still exist in the BSP the game collides with. |

Brushes overlap on purpose. Exporting each convex brush on its own keeps every face the mapper drew, including faces buried inside walls. A weld pass, or a q3map2 `-bsp -meta` compile used only as a filter, drops the buried faces so Nanite and Lumen see the same shell the game draws. The `.map` remains the source either way. The BSP triangles are the check, not the authoring file.

When the `.map` does not exist, q3map2 can still `-convert` a `.bsp` to ASE, and NetRadiant-custom can export the BSP as JSON. That path recovers triangles and shader names. Decompiling with `-convert -format map` drops most entities and loses texture alignment, so it is a last resort, not the porter's input. Flares (`MST_FLARE` in the BSP) are compiler-emitted sprites. Recreate one only where the new light does not already cover that lamp.

Discard lightmaps for the Lumen build. An optional second import can bake the BSP lightmap into vertex color for a side-by-side check against OpenGL 2.

Area masks and PVS can be ignored for culling. These maps are small by UE standards. Closed doors still have to hide the next room. That works when the door mesh fills the same hole as the BSP door. The test is visual: stand at a shut door and confirm the room beyond is not visible through a crack that Quake would have covered with an areaportal.

Fog brushes become local fog volumes. Color and density come from `fogparms` on that shader. Surfaces tagged with a fog index fade toward that fog.

Skies stay skyboxes. `skyparms` points at a set of images, often with scrolling cloud layers. Unreal Sky Atmosphere will not reproduce `q3dm17` or `q3dm6`. Build a sky material that pans those images. A physical sky is a later art choice per map, on top of the imported box.

Portals and mirrors are rare in stock maps and common in mods. Represent a stock mirror as a planar reflection capture on that surface. A general recursive portal renderer is a separate project. Do it when a map that is actually in the shipping set needs it.

Nanite is appropriate for opaque and masked world geometry. Translucent liquids, energy, glass, and grates that use blend rather than alpha test stay on ordinary static meshes. UE 5.9's faster Nanite culling and multi-view Nanite ray tracing apply to the opaque set with no extra content work.

## The picture has to stay on the clip

This is the constraint that decides how far "rebuild" can go.

Players, rail slugs, and rockets collide with the BSP. The mesh in UE is what the player aims at. A rebuilt wall that is thicker, a trim piece that sticks out, or a moved doorway makes shots look like they miss or hit early.

Rules for the first rebuild:

- World and inline-model silhouettes stay within a couple of Quake units of the draw surfaces. At scale 2.54 that is about 5 cm.
- Detail goes into normal maps, roughness, emissive, decals, and meshes that sit on the surface without covering a sightline.
- A free redesign of a layout is a new game. It is out of this scope.
- Every converted map needs a alignment pass: load the BSP in ioquake3 and the level in UE, draw the BSP triangles as a debug overlay, and list the places they diverge.

Player hit detection is a box, not the mesh. Rebuilt character meshes can be higher resolution. They still have to read as filling that box at the poses `animation.cfg` uses. Feet in the floor and guns floating off `tag_weapon` are the usual failures. Weapon and torso placement can keep using the origins `cgame` already submits, so the UE skeleton does not have to reproduce tags for attachment. The mesh only has to look right at that origin.

## Models

Two depths. Both are real options. They should not be mixed inside one map without a reason.

**Convert.** Tessellate MD3 frames into glTF. Play them as morph targets or a vertex-animation texture. Materials come from the `.skin` files. This keeps every stock pose, including the odd ones, and it is mostly a tool. It will look like a 1999 mesh under modern lights. Nanite does not take morph targets. These meshes stay non-Nanite. Stock MD3s are small enough that this is fine.

**Rebuild.** New topology, UVs, and textures, bound to a skeleton, with the MD3 used as the reference for proportions and for each animation range. UE 5.9 can keep quads on skeletal meshes through import and export, which helps the authoring loop. Nanite can draw skeletal meshes in 5.x. This is the actual remaster. It is character-art time: on the order of a few days per player if the brief is "same silhouette, new surface," and longer if clothing and faces are redesigned. Twenty-five models at a few days each is a few person-months before weapons and items.

Weapons, projectiles, and pickups should be converted first. They are rigid or have a handful of frames. Rebuild the ones that sit against the camera (the view weapon) before the ones on the floor. The view weapon uses `RF_DEPTHHACK` and `RF_FIRST_PERSON`. In UE that is a foreground primitive with a clamped depth and a render pass that does not collide with the world camera's near plane. `RF_THIRD_PERSON` hides the body only in the eye view. The same flag still draws it in mirrors. Honor that when a mirror exists.

Skins (`default`, `red`, `blue`, and the per-model extras) are material slots, not extra meshes. Team color is `shaderRGBA` or a swapped skin. The bridge already knows which. Invisibility, quad, battle suit, and regen are extra ref entities with a custom shader and a scaled axis. Implement them as overlay materials on that instance. They are how players read powerups. They have to stay obvious.

`MDR` and `IQM` stay out of the stock pipeline. Add them to the importer only if a specific mod is brought in later.

## Materials

Do not compile Quake shader scripts into Material graphs one for one. Group stock shaders into families and drive them with parameters.

| Family | Quake pattern | UE material |
| --- | --- | --- |
| Lit opaque | Diffuse, optional lightmap stage | Opaque PBR. Albedo from the TGA or JPEG. Roughness and normal authored, or a flat default. |
| Emissive trim | `rgbGen wave` or a bright light shader | Emissive color and a scalar pulse. |
| Alpha test | `alphaFunc GE128` grates | Masked. Can be Nanite. |
| Additive | Blend one one: jumps, teleporters, shells, plasma | Translucent additive. Not Nanite. |
| Entity color | `rgbGen entity` | Vector parameter from `shaderRGBA`. |
| Chrome | `tcGen environment` | A reflection on the roughness, or a cubemap sample. |
| Liquid | `tcMod scroll` / `turb`, plus `deformVertexes wave` | Translucent, world-position panner, a small WPO wave. |
| Animated | `animMap` | Flipbook. |
| Sky | `skyparms` plus cloud layers | Unlit sky dome with panners. |
| Portal | `sort portal`, `alphaGen portal` | Planar reflection. |
| Sprite | `deformVertexes autoSprite` | Camera-facing quad. |

Color management matters more than new features. Quake textures are treated as display-referred sRGB, and the old renderers multiply light by an overbright factor. If imported albedos go through UE's sRGB curve and then Lumen on top, maps come out pale or blown. Pick a reference (OpenGL 2 with `r_hdr 1`) and match a still from `q3dm1` and `q3dm6` before converting the set.

OpenGL 2 deluxe and parallax maps are optional extras on top of stock art. They are not in the pk3s. Treat them as source material when someone has authored them, not as something the importer should invent.

## Lights

Lumen replaces the lightmap and the light grid for the shipping look. Models pick up bounce and sky from the scene instead of a grid sample. That is the visible upgrade.

Dynamic lights stay, because muzzle flashes, rockets, and BFG trails are gameplay communication. Map the Quake radius straight through the unit scale. Quake lights are unshadowed and additive. A Lumen point light with shadows and bounce is a different object. Start with unshadowed movable lights at the Quake radius so rocket lights do not turn a corridor into a new lighting design. Art can enable shadows per map after the match against the old renderer is done.

Sun shadows from OpenGL 2 do not have a single source in the BSP. Outdoor maps get a directional light aimed to match the skybox. That aim is per-map data, stored next to the level.

`LightForPoint` exists on the refresh API for `cgame`. Keep answering it inside ioquake3 from the BSP light grid. Game code that tints a rail or a corpse by that query must not start depending on Lumen.

## Effects, decals, 2D, video

Particles, smoke, blood, bubbles, rail cores, rail rings, lightning, and beams arrive as ref entities and polys. Rebuild the stock set as Niagara systems or simple mesh components keyed by type and shader path. Parameters are the ones already on the entity: origin, old origin, radius, rotation, color, shader time. Do not resimulate them in UE. `cgame` already decided where they are.

Decals: stop using `MarkFragments` clipped against BSP triangles. Those fragments will not sit on a rebuilt mesh. Send the mark as a point, a direction, a size, and a shader. UE projects a deferred decal onto the visible mesh. Lifetime and the cap on how many marks exist can stay where they are in `cgame`, with the bridge forwarding spawn and clear.

The 2D pass is how the existing HUD, menu, and console reach the screen without a UI rewrite. Record `DrawStretchPic` in order and replay it as textured quads after the 3D view. `RegisterFont` already rasterizes glyphs. Those textures travel as shaders. Console text then keeps working, including the drop-down and the chat.

RoQ cinematics stay decoded in `code/client/cl_cin.c`. The bridge uploads the RGBA frame and UE draws it full-screen.

`RDF_HYPERSPACE` is a fullscreen warp during teleports. One post-process material.

First-person gun, crosshair, and damage blobs have to draw over the world in the same way they do now. Depth-hack the gun. Draw the crosshair with the 2D pass so it is stable in the viewport.

## Tooling

The missing piece is a porter from a Radiant `.map` to Unreal assets. UE 5.9's Interchange and Python import glTF. They do not import Quake brushes. Writing that porter is the map half of this project.

Put it in this repo as a small GPL program. It should shell out to q3map2 from GtkRadiant or NetRadiant-custom rather than fork that compiler into ioq3. q3map2 already parses both brush formats, subdivides patches, and numbers the inline models the same way the game does.

The porter:

1. Reads the `.map` (and, for a retail map with no `.map`, the `.bsp` inside the pk3).
2. Builds a convex polyhedron per brush and applies the face's texture matrix as UVs. Drops caulk, clip, and the other non-drawing faces.
3. Tessellates each `patchDef2` with q3map2's subdivision.
4. Runs q3map2 `-bsp -meta` with no vis and no light, and uses the resulting draw surfaces to delete faces that are buried inside other brushes. Entity grouping still comes from the `.map`, because that is where `func_door` is a separate object.
5. Writes glTF: one world mesh, one mesh per moving brush entity, named with the BSP model index, plus a sidecar of lights, fog brushes, sky shader, and `misc_model` instances.
6. Writes MD3s to glTF as morph frames or as a mesh plus sockets from the tags.
7. Writes a manifest: BSP checksum, `.map` file hash, shader family per section, texture paths, skin to material slot.
8. A Python step in the UE project imports that folder. The glTF is already in the meter space Interchange turns into the picture, so actor scale stays 1. Nanite is enabled on opaque sections, and inline models are placed as movable actors.

Patch math also exists in `code/renderergl2/tr_curve.c` and `code/qcommon/cm_patch.c`. Call q3map2 for the numbers the compiler would have used, and keep those readers as the check that the tessellation matches the running game.

Human work after the tool runs:

- Fix inverted smooth groups, bad UV islands, and patch cracks.
- Assign the material family where the heuristic guessed wrong.
- Author roughness and normals for the surfaces that need them.
- Aim the sun and the fog.
- Run the BSP overlay check.

## Phases

Estimates are one experienced person unless noted. They assume stock `baseq3` only, a private build that is allowed to use the retail pk3s, and the convert path for models. The rebuild path for characters is extra and called out.

**0. Spike, 3 to 5 weeks. Done.** UE 5.9 project, `q3dm1` only, converted world and one inline door, one player MD3 on the convert path, a localhost protocol with camera and a handful of entities, shared-texture or a throwaway window. Exit criterion: walk the map in ioquake3 and see the UE picture match the BSP within the silhouette tolerance, including the door moving. Met on `q3dm2`. Retail `q3dm1` has no `func_door`.

**1. Host, 8 to 12 weeks. Done.** `renderer_unreal`, the versioned protocol, UE as the window, input forwarded back, 2D quad replay, cinematic upload, dynamic lights, first-person depth. Exit criterion: connect to an existing dedicated server and play `q3dm1` with the old HUD. Met locally.

**2. Map porter, 8 to 12 weeks. BSP half done.** `.map` parse, brush faces and UVs, patch tessellation through q3map2, buried-face filter, one mesh per `func_*`, MD3 morph or VAT, skins, shader-family assignment, checksum manifest, Python import. BSP `-convert` only for maps that have no `.map`. Nanite stays off: enabling it replaces LOD 0 with a reduced fallback. Exit criterion: a batch run over every stock map that has a `.map`, a written list of the retail maps that had only a `.bsp`, and a failure report for both. The list and the BSP batch are done. The `.map` batch is empty because `pak0` has no Radiant files and q3map2 was not run.

**3. Look, 6 to 10 weeks, programmer plus a technical artist. Started.** Material families, sky domes, fog, Niagara stand-ins for rails, lightning, plasma, smoke, blood, and shells, unshadowed dynamic lights, color match against OpenGL 2 stills of `q3dm1` and `q3dm6`. Exit criterion: a deathmatch on those two maps that reads as Quake III at a glance, lit by Lumen. Albedo, blend modes, and a sky dome are checked on `q3dm2`. A fog volume is checked on `q3dm4`. A bot match on `q3dm1` and `q3dm6` drew effects. The exit is not met.

**4. Stock set, 8 to 14 weeks of art on top of the batch convert. Not started.** Two artists land at the short end. Alignment overlay on every map, sun and fog, crack and silhouette fixes, view weapons, all 25 player models on the convert path, items and weapons. Exit criterion: the retail map list loads and a full match can be played on each.

**5. Model remaster, optional, not started.** A few person-months of character work. Skeletal rebuild of the 25 players and the view weapons. Not required to prove the host. Do it after phase 4 so animation parity is judged against a picture that already matches. This is the player and view-weapon half of phase 7, under the same silhouette rules.

**6. Team Arena, optional, not started.** Roughly half of phases 2 through 4 again. Same tools, new content. Missionpack shaders add a few families (the nailgun and the proxy effects). Budget a few weeks of importer fixes before the art pass.

**7. Modern picture, after phase 4, not started.** The structural shell stays the BSP, so movement and shots stay exact. Ornaments, effects, surfaces, players, and weapons are remade. The new art is inspired by the retail map and is not a copy or an upscale of it. A showcase map is the first exit. The retail set is the same pass repeated. See Phase 7.

**8. Deliver, after one phase 7 map, not started.** The download is the two programs and the phase 7 materials. On first launch the picture reads that player's Steam `pak0`, builds the map geometry on their disk, and applies the shipped materials. They do not install Unreal or Visual Studio. The geometry is not in the download. See Phase 8.

A single showcase map, stopped at phase 3, is a reasonable end if the question is "does this look worth it." The full retail set is phase 4. Phase 7 is the modern pass on a map that already plays. Phase 8 is how a player who does not build the project gets that pass.

## Phase 0

Done. The exit was checked on `q3dm2`, the smallest stock map with a `func_door`.

- `renderer_unreal` publishes the world, one inline model, and one player family on `127.0.0.1:27971`.
- `ue_spike_view` draws that stream. `misc/ue_spike/Ioq3Spike` is the UE 5.9 project and has been run with `-game`.
- A live `q3dm2` view showed the BSP halls, Uriel `lower.md3` and `upper.md3`, and door `*1`. Touching the door moved its origin from 0 to about 140 cm along X.
- `q3dm1` has no inline brush model. Its world still loads: 18736 verts, 16619 triangles. A downward view lit 333611 of 518400 pixels.
- Door `*1` is 24 verts. Shifting it 64 units changed 56979 framebuffer bytes, with 45312 door pixels in view.
- The default head is Sarge, a different family from Uriel, so the head mesh was not sent.
- The first picture used a flat color from the face normal. Phase 1 replaced that with emissive materials. Setup is in `rebuild_readme.md`.

```
build-spike\Release\ue_spike_view.exe
build-spike\Release\ioquake3.exe +set fs_basepath "D:\SteamLibrary\steamapps\common\Quake 3 Arena" +set cl_renderer unreal +set sv_pure 0 +set s_initsound 0 +devmap q3dm2
```

`ue_spike_view --selftest maps/q3dm1.bsp` checks the world. The same command on `q3dm2.bsp` checks the door. The viewer raster is software and will hitch the game while it fills the frame.

## Phase 1

Done. The exit was checked locally.

- On Windows `renderer_unreal` launches the UE 5.9 picture once, hides the SDL window, and reads mouse and keys from that window back into `Com_QueueEvent`. Closing the picture stays closed.
- A checked `q3dm2` run showed the halls in first person and moved the camera from walk and look in the Unreal window.
- 2D draws are sent after the 3D scene. TGA, PNG, and JPEG `gfx` images, or the first `map` in a shader, are uploaded once and drawn with alpha in the 1280x720 window. A missing image is skipped.
- The view weapon is `models/weapons2/machinegun/machinegun.md3`, drawn in front of the world. Retail `*_hand.md3` files are tags only, so there is no fist. The local body stays hidden. The 3D status-bar head is not drawn, because that icon camera was replacing the player view.
- Dynamic lights are unshadowed point lights on the emissive color. A fullscreen RoQ is uploaded and drawn with the 2D quads. A cinematic on a map surface still waits for world materials.
- `ioq3ded` served `q3dm1` on `127.0.0.1:27960`. The Unreal client joined. The picture showed the arena hall, the rocket launcher, and the old HUD (health, armor, ammo, weapon bar, crosshair).

## Phase 2

The BSP half is done. The Radiant half is parked.

Done:

- `ue_porter` lists every `maps/*.bsp` with no sibling `.map`. Steam `pak0.pk3` was 31 BSP-only maps, 0 Radiant files, and 0 failures. The report is `misc/ue_porter/retail-bsp-only.txt`. `q3dm1` is 18736 verts and no inline model. `q3dm2` is 27826 verts and door `*1`.
- `ue_porter export` writes one BSP as glTF plus a shader manifest. Positions are meters `(qx, qz, -qy) * 0.0254`. Indices are swapped once. A checked export matched the live counts: `q3dm2` world 27826 verts and 26521 tris, inline `*1` and `*2` each 24 verts and 12 tris, crc `5dcae1f4`. `q3dm1` is 18736 verts and 16619 tris.
- Families come from `scripts/*.shader`: `surfaceparm sky`, `skyparms`, and `blendFunc`. A surface with no script stays opaque. A checked `q3dm2` pass read 1399 definitions from 27 scripts. The toxic sky is `sky`, the pool light is `additive`, and `textures/gothic_wall/oct20clava` stays opaque because that wall has no script.
- The `q3dm2` manifest lists the entity lump without baking origins into vertices: worldspawn message House of Pain, 79 lights, 27 `misc_model` props, and doors `*1` and `*2`. Sky is `textures/skies/toxicskytim_dm5`.
- Fog brushes are axial bounds in Quake units. `q3dm2` has none. `q3dm4` has one, `textures/sfx/xdensegreyfog`, on 197 surfaces. `q3dm9` has six, and those surface counts match the BSP.
- `model` and `model2` MD3s are separate glTF files when they are in `pak0.pk3` through `pak8.pk3`. `q3dm2` names 10 and none are in the paks. `q3dm0` wrote `fembotbig.md3` (417 verts, 1 frame) and `xray.md3` (405 verts, 1 frame).
- `ue_porter batch` exported all 31 BSPs. `misc/ue_porter/retail-bsp-export.txt` says 31 exports, 0 failures, and the world vert counts match the list. The `.map` line is 0 maps because q3map2 was not run. q3map2 is not reimplemented.
- `ue_porter md3` writes morph targets, frame 0 at weight 0, and tag sockets. Checked sarge: lower 363 verts and 191 frames, upper 328 verts, head 108 verts. `machinegun.md3` is 188 verts and one frame. `machinegun_hand.md3` is tags only. A multi-frame file adds one joint named `md3` so UE 5.9 keeps the morphs on a skeletal mesh. Skin lines name the material slot. Sarge `lower_default.skin` puts `l_legs` on slot 0.
- `misc/ue_porter/import_gltf.py` imports into `/Game/Porter`. Nanite stays off on every mesh, and the import fails if the saved triangle count is not the solid count. World actors are static. Inline actors are movable. Scale stays 1. `IOQ3_PORTER_MESH_ONLY=1` replaces the meshes and does not rewrite the picture level. A checked sarge `lower.md3` import wrote `/Game/Porter/lower_picture`: 336 tris, 190 morph targets, Nanite off, frame 0. Interchange reported 387 vertices against 363 in the glTF. The imported level stores `ioq3.bsp_crc`. The checked `q3dm2` value is `5dcae1f4`. The live picture still starts on `/Engine/Maps/Entry`. Geometry and textures stay outside the repo.

Not done: brush faces, patch tessellation through q3map2, and the buried-face filter. Retail `pak0` has no `.map` to feed that path.

## Phase 3

Started. Albedo, blend modes, and a sky dome are on `q3dm2`. One fog volume is on `q3dm4`. The look exit is not met.

Done:

- Each texture is one glTF material. The first map image is copied beside the glTF as base color and emissive. A `.tga` is written as PNG. A shader path that ends in `.tga` is also tried as `.jpg`.
- Nanite allows 64 sections, so the opaque world is `model0` and `model0_2`.
- A checked import kept the solid triangles: 20877 and 2318 on those two meshes, and 8 and 4 on each inline model. All 94 images imported. Unreal still drops the zero-area triangles (432 opaque, 104 blend) from the raw 23627 opaque triangles and the remaining blend triangles.
- World stays static, inlines stay movable, scale stays 1, and the level checksum is still `5dcae1f4`.
- Translucent shaders import as alpha blend and additive shaders add the albedo. A checked `q3dm2` import set `model0_blend` to 7 translucent slots and 5 additive slots, 2674 solid tris. Each door blend slot is translucent.
- Sky triangles are left out of the blend mesh. A sphere just outside the world bounds is a mesh named `sky`, using the first sky image (`textures/skies/bluedimclouds`). UVs repeat 3 by 2. The picture scrolls that dome. There is no second sky layer. The checked import kept that dome static, scale 1, Nanite off, one opaque slot, 740 solid tris out of 768.
- Fog brushes spawn as translucent unlit boxes on the axial bounds. UE's local fog volume is a sphere and forces a uniform scale, so a flat brush would become a ball. The box is inset 2 Quake units. The picture hides that box and fades the view by distance while the camera is inside the brush. A checked `q3dm4` import wrote `/Game/Porter/q3dm4_picture`, checksum `5b588973`, and one volume for `textures/sfx/xdensegreyfog` (mins -640 -1024 -384, maxs 256 -512 -256, color 0.7 0.7 0.7, depth 1700). `q3dm2` has no fog.
- Nanite stays off. A checked mesh-only reimport kept the solid counts: `q3dm1` `model0` 13689, `q3dm2` `model0` 20877 and `model0_2` 2318, `q3dm4` `model0` 22087, `q3dm6` `model0` 26709. The picture levels were not rewritten. With Nanite left on, `q3dm1` had been drawing a 3165-triangle fallback and the statues came apart.

- Effect records ride the frame: rail, lightning, plasma, smoke, blood, shell, and sprite. Beams are additive tubes. Puffs are camera-facing quads, and plasma, smoke, blood, shells, and sprites also get a Niagara puff. A checked `q3dm1` bot match logged `fx 1 kind 3` (plasma) and the door-hall still showed that puff in the doorway. A checked `q3dm6` match logged `niagara puff system loaded`, `niagara stand-in on 6 effects`, and `fx 6 kind 6` (a shell). The corner still did not have a player in frame. Shells are not also sent as models.
- `q3dm1` and `q3dm6` stream from `/Game/Porter`. Opaque emissive is 0.45. Map-light colors are stored by named channel. A horizontal fill (`ioq3_fill`, intensity 8.5) plus a weaker downward fill (`ioq3_fill_down`, saved at 1.25 and raised to 4 in the picture) lights the halls. Lumen is off. The column light in the stills is that fill, not a measured bounce.
- Liquid, slime, and water blends scroll. Lava runs its turb and its vertex wave. `firegorre` sits under the energy sheets. Banners wave. Torch frames crossfade. Computer screens cycle their letters. `x_conduit` keeps its panel and adds the two-frame fade plus the two mirrored pulses. A `q3dm6` session logged `conduit 1`. Closing the picture window quits ioquake3. The console accepts `/` and `-`.
- Against the OpenGL 2 `q3dm1` still (`r_hdr 1`, 1280x720, `setviewpos 672 1149 96 90`), the door hall now reads as the Arena gate. Sampled thirds: floor about 70,30,11 against 73,29,7, a near column about 138,71,34 against 148,87,38, and the ceiling about 91,54,29 against 38,18,6. The ceiling is warm, not white.
- The OpenGL 2 `q3dm6` still is the lava arch at eye (-200, 224) yaw 90. That eye sits inside a visual face. An open view at about (-220, 270) yaw 90 shows the arch edge, the stone wall, and the wood base. It is not the same framing, and the wall sconce still clips.

Not done: the glance exit. The `q3dm1` ceiling is still about twice the OpenGL still, and that color match is parked while Lumen stays off. `q3dm6` has no paired lava-arch frame. A player in the match is still the live vertex-color mesh. Blend surfaces are not lightmap-lit. Lamp flares (`slamp3`, `gratelamp_flare`) are still baked quads and do not face the camera. Wall bullet marks are not drawn.

## Phase 4

Not started. The 31-map glTF batch exists. Playing each retail map in the Unreal picture does not.

## Phase 5

Not started. The skeletal players and view weapons are the character half of phase 7.

## Phase 6

Not started.

## Phase 7

Not started. This pass starts after a map already plays in the picture. It does not change the game.

The structural shell is the blockout: floors, walls, ceilings, doors, and the other faces a player walks on or shoots. AI proposes the new surfaces, and UE is where they are assembled: materials, Nanite detail, Niagara, and lights. A person accepts a result only when that shell still matches the BSP overlay. The new images are painted from scratch and may only be inspired by the retail colors and materials. A copy or an upscale of a `pak0` image stays out of the repo. The shell itself stays out too. Phase 8 builds that shell on the player's machine.

Ornaments are not part of that shell. Statues, skulls, torches, banners, lamp flares, and other props are visual. Phase 7 hides the baked retail triangles for each one and puts a new mesh at the same entity origin. The new prop can be a different shape. It must not become cover, a step, or a blocker the BSP does not already have. Clip, nodraw, and the rest of the collision stay in ioquake3 and are not redrawn.

Maps, lighting, and effects are Unreal work. Materials, decals, wear, and Nanite surface detail sit on the structural faces. An AI texture or a Megascans or Fab surface goes straight onto those materials. Rails, plasma, smoke, shells, and the other effects are replaced outright, still spawned at the origin, radius, and color the client already sent. A showcase map can look modern with the editor alone. Blender does not become part of the game either way. The BSP and the clip stay in ioquake3.

Players and the view weapon are the meshes that want a DCC. Unreal can paint them, skin a simple mesh, and play the frames the client already sends. Sculpt, retopology, UVs, and weights come out better in Blender, then import as glTF. An AI mesh can skip Blender when the file is already a usable glTF. A person still checks that the player fills the 56-unit box and that the gun sits on `tag_weapon`.

What gets rebuilt:

- Maps. New albedo, normal, and roughness on the structural shell, inspired by the retail surfaces and not traced from them. Wear and decals sit on those faces. The shell's triangles stay the BSP.
- Ornaments. New meshes for statues, skulls, torches, banners, flares, and the other props, placed at the retail entity origin. The baked retail triangles for that prop are hidden. The new shape is not a copy of the MD3.
- Effects. A new look for rails, lightning, plasma, smoke, blood, shells, and sprites. Each one still uses the origin, old origin, radius, rotation, color, and shader the client already sent.
- Players. New topology and materials for the 25 models, including the phase 5 skeleton when a mesh needs one. Skins stay material slots. Invisibility, quad, battle suit, and regen stay obvious.
- Weapons and view weapons. New meshes and materials on the origins `cgame` already submits. The view weapon stays a foreground primitive.

What stays:

- The `.bsp` bytes and its checksum. Caulk, nodraw, clip, hint, areaportal, and trigger brushes are not redrawn and not given a visible stand-in.
- Movement, hitscan, rockets, doors, platforms, teleporters, and triggers. They keep using that BSP. The Unreal level does not gain collision.
- Sightlines and jumps. The structural shell stays within a couple of Quake units of the BSP draw surfaces. A new ornament may differ in shape and must not cover a gap, a ledge, or a shot the BSP leaves open.
- Effect positions. UE does not resimulate particles. A prettier rail is still the rail `cgame` spawned.
- Gameplay lights. Muzzle flashes, rockets, and BFG trails stay unshadowed and additive at the Quake radius. Extra lights are dressing and must not hide those reads.
- The protocol and the VM. This phase is content on the picture that phases 2 and 3 already feed.

Exit criterion: play a match on the rebuilt map with the stock rules and the stock `.bsp`. Doors, jumps, teleporters, and shot endpoints match the unrebuild map. The overlay lists no silhouette break. The picture reads as a modern version of that map, including one player, one view weapon, and the common effects. One showcase map meets the exit. The other retail maps repeat the same check. The materials are project art. The geometry they sit on is still the retail shell, and phase 8 is what ships that pair.

## Phase 8

Not started. This pass starts after one phase 7 map has materials worth handing to someone else. It does not remake the art, and it does not put the map mesh in the download.

The player gets two programs: the ioquake3 build and the packaged picture. They already have Quake III. `fs_basepath` points at that Steam folder. On the first launch of a map, the picture finds no local level, reads that `pak0`, and builds the same shell the porter already builds: full triangle count, Nanite off, BSP checksum stored. The shipped materials then replace the retail images on that shell. A later launch uses the level already written on that machine.

The editor commandlet stays the path a builder uses. The picture's first launch is the path everyone else uses, so Unreal Editor is not part of the download. The level is written under the player's picture data, the same place `Content/Porter` occupies on a builder's machine, and it is still left out of git and out of the zip.

What ships:

- The GPL programs and the packaged picture.
- Phase 7 materials, new ornament meshes, new effects, and any character or weapon mesh this project modeled from scratch.

What is built only on the player's disk:

- The map shell, its light entities, and the checksum. Those come from their `pak0`.
- A retail image, an upscale of one, or a mesh exported from an MD3. Those stay in Steam.

Exit criterion: a machine with only the zip and Steam Quake III starts `ioquake3` and opens the showcase map. The log shows the level built from that `pak0`. The picture uses the phase 7 materials. The zip contains no `Content/Porter` and no cooked retail shell. Doors, jumps, and shot endpoints still match the stock `.bsp`.

Players and view weapons that are still the converted MD3s keep arriving from the client, which reads Steam. Phase 7 replacements of those meshes ship with the picture only when the mesh is new work, not a clean copy of Sarge, Visor, or a stock gun.

Rough total for a faithful visual host of stock Arena, converted meshes, Lumen, old HUD: on the order of 8 to 12 person-months of engineering and technical art, plus 2 to 4 person-months of environment cleanup. A true model remaster is additional character art, not additional engine work. Phase 7 is further art on top of that host. AI shortens the texture and mesh iteration. The overlay check and the gameplay comparison stay a person's job, one map at a time.

## Risks

**Silhouette drift.** The highest risk. Mitigate with the debug overlay and the unit tolerance, and by refusing layout changes in the art brief.

**Shader long tail.** A few stock shaders do something odd (a camera-facing banner, a scrolling energy tube, a deforming flag) and will look dead on the generic opaque material. The importer should emit a list of shaders that used `deformVertexes`, `tcMod turb`, `animMap`, or a non-opaque blend, and a person should assign those by hand. Expect a few dozen, not a thousand.

**Nanite and translucency.** Liquids, shells, and energy are ordinary meshes. Putting them on Nanite produces the wrong blend. The importer chooses from the material family, not from a global "enable Nanite" switch.

**Scale and exposure.** A wrong scale makes Lumen and the camera near plane fight the map. Lock 2.54 and check the player height in the first week.

**Two clocks.** If UE also advances MD3 frames from `shaderTime`, poses will swim relative to hitboxes. UE displays the frame indices it was given.

**Latency.** Input through UE and pictures back from UE can add a frame. Measure mouse look on the spike before building the rest. If it feels worse than OpenGL 2, fix the loop before converting maps.

**No Radiant source for the retail set.** The porter is built for `.map` files. `pak0.pk3` does not contain them. Until a `.map` turns up, those 35 levels take the BSP fallback, which is a faithful shell and a weaker starting point for a rebuild (no brush groups, no original curve lattice, weaker UVs). Mods that ship their `.map` are the easier input.

**Mods without a picture.** A pk3 that has only a new `.bsp` shows collision and no mesh until the porter has run. That is acceptable inside this scope. State it wherever the host is documented.

**UE6.** Keep the applicator as "set transforms, set material parameters, draw quads." Avoid building rules in Blueprints or the Actor framework. Those go away in UE6. Rendering, Nanite, Lumen, Interchange, and Python are the parts worth depending on.

## Rights

The published engine work is GPL, the same way ioquake3 is. That covers `renderer_unreal`, the scene protocol, and the client hook that receives input. Those files live in this repo and ship as source.

The Unreal picture is a second program under Epic's EULA. Its source can be published next to the GPL tree, in `misc/ue_spike`, and anyone who builds it accepts that EULA. Epic's December 2026 terms allow distributing engine source. They do not let that program be relicensed as GPL, and they do not let it be linked into `ioquake3.exe`. One combined GPL binary is not available. The open project is two programs that talk over the protocol.

Quake III textures, music, maps, models, and the other retail data stay on the ioquake3 rule. They are not in this repo, and they are not GPL. Playing needs a real copy of the game. Point `fs_basepath` at that install, the same way a normal ioquake3 build does. The picture reads the assets the client already loaded from those pk3s. Re-exporting a map into Unreal does not create a right to upload those textures or that geometry. A public download of a rebuilt `q3dm6` is still a derivative of id's map. A machine that already has a legal copy can use that copy. Art this project owns, or a pack that allows derivatives, is what can be shipped as a download. Phase 8 is that split: the download carries the programs and the new materials, and the player's `pak0` supplies the shell.

## What this does not buy

Movement, weapons, netcode, and servers stay exactly the ones in this tree. A player on the UE host is still an ioquake3 client speaking the ioquake3 protocol. Dedicated servers do not change. Demos, pure servers, and pk3 checksums keep working, because the BSP the server checks is untouched.

The host will not make an arbitrary 2004 mod pretty. It will make the stock picture, and any other content run through the importer, render in UE 5.9.

## First decision

Before any of the phases: choose convert or rebuild for the first milestone, and choose which single map is the spike.

Recommendation: convert, `q3dm1`, then `q3dm6` as the look target. `q3dm1` is small and has movers. `q3dm6` has patches, a strong sky, and the lighting that will show whether Lumen helps or fights the art. Leave skeletal rebuilds and Team Arena until that match is fun to look at.
