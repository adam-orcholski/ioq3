# Graphics rebuild of ioquake3 on Unreal Engine 5.9

Date: 13 December 2026. Target engine: Unreal Engine 5.9, released 10 December 2026. It is the last planned major UE5 release. UE6 drops Blueprints and the Actor gameplay framework. This rebuild should use UE as a renderer and content host, and keep gameplay in ioquake3, so that UE6 change does not swallow the project.

This document is the idea: scope, architecture, and what each phase is for. It does not change the engine. The checked steps, commands, and counts are in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md). The from-scratch model brief is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md). Install and run the picture from [README.md](README.md#unreal-picture).

## How it works

ioquake3 plays the match. Unreal only draws it. They stay two programs, and the picture is about one frame behind.

![How one frame works. ioquake3 sends the scene through renderer_unreal to Ioq3Spike. Mouse and keys come back.](docs/ue-rebuild/frame.png)

## How it is built

A builder turns the retail BSP into a local Unreal level. The BSP file is not replaced, and the mesh is not committed.

![How the picture is built. pak0 goes through ue_porter and the Unreal import, then Ioq3Spike draws the level.](docs/ue-rebuild/how-built.png)

## Two copies of one map

The player aims at the picture. The game hits the BSP. Those two have to be the same rooms. The download carries the programs and the new art. The map shell is built from the player's own pak0.

![Two copies of one map. The BSP stays the clip. The Unreal level is the picture. The shell is not in the download.](docs/ue-rebuild/pair.png)

## Scope

In scope:

- The picture: world surfaces, inline brush models (doors, platforms, buttons, trains), static map props, player and weapon meshes, items, projectiles, sprites, beams, rails, lightning, decals, dynamic lights, sky, fog, portals and mirrors, post effects, and the 2D pass that already draws the HUD, menu, and console.
- Rebuilding the stock Quake III Arena models, maps, textures, and shaders as Unreal assets.
- A host that presents those assets with Nanite, Lumen, and UE materials. The importer leaves Nanite off until LOD 0 can stay the full mesh. See Maps.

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

One executable is not a way around that. An Unreal DLL inside `ioquake3.exe` is the same embed. An ioquake3 DLL inside the Unreal executable would put the GPL on the whole program, which Epic's license does not allow to be published. Giving the project away, or refusing to sell it, does not change that. A combined program would have to be GPL, including reuse rights.

Closing the Unreal window quits ioquake3. The game quitting stops the picture. The picture is a second program the client launches. It is not a library the client links.

## Scene protocol

Version the protocol. Keep it a mirror of the refresh API, with paths instead of `qhandle_t`.

Per session:

- Map name and BSP checksum. UE loads the picture for that map only when the checksum matches the asset's stored checksum. A mismatch is a missing-picture error, not a silent slide of the geometry.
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

The wire format used by the spike (packet layout, message ids, part records) is recorded in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md). `code/renderer_unreal/ue_proto.h` is the definition.

## Coordinates and scale

Quake III is right-handed, X forward, Y left, Z up. Unreal is left-handed, X forward, Y right, Z up, in centimeters.

Convert positions with `(x, y, z) -> (x, -y, z) * scale`, and flip triangle winding. Convert axes the same way. `fov_x` and `fov_y` on `refdef_t` are already the camera the client wants, including widescreen. Feed them to the UE camera. Do not apply a second aspect correction.

Use `scale = 2.54` (one Quake unit as one inch). A standing player box is 56 units tall (`-24` to `+32`), which becomes about 142 cm. Lumen, auto-exposure, and light falloff are built for that kind of size. A scale of 1 makes the world a miniature and the lighting looks like a toy.

Lock this scale in the importer and in the bridge. One constant, used by both.

glTF for Interchange is a different unit step of the same map. Positions go out as meters `(qx, qz, -qy) * 0.0254`, and indices are swapped once, so Interchange's centimeter scale lands on the same picture. Actor scale stays 1. Do not apply 2.54 a second time in the importer.

## Maps

Each stock map becomes one UE level. The mesh comes from the Radiant `.map` when that file exists, and from the BSP draw surfaces when it does not. The BSP stays the collision file and the thing the server checksums.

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

When the `.map` does not exist, the porter reads the BSP draw surfaces. q3map2 can still `-convert` a `.bsp` to ASE, and NetRadiant-custom can export the BSP as JSON. That path recovers triangles and shader names. Decompiling with `-convert -format map` drops most entities and loses texture alignment, so it is a last resort, not the porter's input. Flares (`MST_FLARE` in the BSP) are compiler-emitted sprites. Recreate one only where the new light does not already cover that lamp. A lamp-flare quad baked into the world mesh is one section of that mesh. A billboard from the mesh origin aims it the wrong way. Each quad needs its own center.

`misc_model` entities are compile-time. q3map bakes statues, skulls, torches, and similar props into the BSP. The picture of a stock map draws those BSP sections. A later phase can hide those triangles and place a new mesh at the entity origin. See Phase 7.

The porter reads the BSP lightmap pages and the picture multiplies them onto opaque surfaces. Lumen stays off. Vertex color is not the stand-in for that luxel grid. The shift, the atlas, and the saved fill numbers are in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

Area masks and PVS can be ignored for culling. These maps are small by UE standards. Closed doors still have to hide the next room. That works when the door mesh fills the same hole as the BSP door. The test is visual: stand at a shut door and confirm the room beyond is not visible through a crack that Quake would have covered with an areaportal.

Fog brushes become a distance fade while the camera is inside the brush. Color and density come from `fogparms` on that shader. UE's local fog volume is a sphere, so a box brush must not be turned into one. The imported fog cube stays hidden.

Skies stay skyboxes. `skyparms` points at a set of images, often with scrolling cloud layers. Unreal Sky Atmosphere will not reproduce `q3dm17` or `q3dm6`. Build a sky material that pans those images. A physical sky is a later art choice per map, on top of the imported box.

Portals and mirrors are rare in stock maps and common in mods. Represent a stock mirror as a planar reflection capture on that surface. A general recursive portal renderer is a separate project. Do it when a map that is actually in the shipping set needs it.

Nanite is appropriate for opaque and masked world geometry once LOD 0 can stay the full mesh. Enabling Nanite replaces LOD 0 with a reduced fallback, and that fallback is what the picture draws when Nanite is then switched off at runtime. The importer leaves Nanite off and checks that the saved triangle count is still the solid count. Translucent liquids, energy, glass, and grates that use blend rather than alpha test stay on ordinary static meshes either way.

A full import that clears the destination and replaces the level also clears saved lights and material tweaks. Replacing meshes on a level that already has those tweaks is a mesh-only import: the picture level stays. The command is in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

## The picture has to stay on the clip

This is the constraint that decides how far "rebuild" can go.

Players, rail slugs, and rockets collide with the BSP. The mesh in UE is what the player aims at. A rebuilt wall that is thicker, a trim piece that sticks out, or a moved doorway makes shots look like they miss or hit early.

Rules for the first rebuild:

- World and inline-model silhouettes stay within a couple of Quake units of the draw surfaces. At scale 2.54 that is about 5 cm.
- The remake picture may add triangles on those faces so the rooms stop reading as boxes. The openings stay. Fire and the other animated textures become Niagara and materials. The brief is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).
- Detail goes into normal maps, roughness, emissive, decals, and meshes that sit on the surface without covering a sightline.
- A free redesign of a layout is a new game. It is out of this scope.
- Every converted map needs a alignment pass: load the BSP in ioquake3 and the level in UE, draw the BSP triangles as a debug overlay, and list the places they diverge.

Player hit detection is a box, not the mesh. The box stays the one in `bg_public.h`, so gameplay does not change. The visible mesh may be larger or smaller than that box, the same way stock models already are. A gun that misses `tag_weapon` is still a placement failure. Weapon and torso placement can keep using the origins `cgame` already submits, so the UE skeleton does not have to reproduce tags for attachment. The mesh only has to look right at that origin. The Sarge numbers are in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).

## Models

Two depths. Both are real options. They should not be mixed inside one map without a reason. The running picture chooses with `ue_picture`: `import` or `remake`. The paths and the launch flag are in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).

**Convert.** Tessellate MD3 frames into glTF. Play them as morph targets or a vertex-animation texture. Materials come from the `.skin` files. This keeps every stock pose, including the odd ones, and it is mostly a tool. It will look like a 1999 mesh under modern lights. Nanite does not take morph targets. These meshes stay non-Nanite. Stock MD3s are small enough that this is fine.

**Rebuild.** New topology, UVs, and textures, bound to a skeleton, with the MD3 used as the reference for proportions and for each animation range. UE 5.9 can keep quads on skeletal meshes through import and export, which helps the authoring loop. Nanite can draw skeletal meshes in 5.x. This is the actual remaster. It is character-art time: on the order of a few days per player if the brief is "same silhouette, new surface," and longer if clothing and faces are redesigned. Twenty-five models at a few days each is a few person-months before weapons and items.

A from-scratch model can ship. A cleaner model of Sarge, Visor, the railgun, or the rocket launcher is still id's design. MD3 frames exported from `pak0` are id's animation. A new clip on a new rig is the project's. Phase 7 is where that line is drawn for what a download may contain. The Sarge brief, including the open choices, is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).

Weapons, projectiles, and pickups should be converted first. They are rigid or have a handful of frames. Rebuild the ones that sit against the camera (the view weapon) before the ones on the floor. The view weapon uses `RF_DEPTHHACK` and `RF_FIRST_PERSON`. In UE that is a foreground primitive with a clamped depth and a render pass that does not collide with the world camera's near plane. Do not add a world-position offset to that gun. `RF_THIRD_PERSON` hides the body only in the eye view. The same flag still draws it in mirrors. Honor that when a mirror exists. The first-person body can stay hidden while still casting, so the view weapon does not lose the player's shadow.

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

Phase 3 dresses the imported shell with these families: sky scroll, fog fade, liquid scroll, lava turb and wave, energy sheets, banner waves, torch frames, computer-screen letters, and the conduit pulse. The families that are on the picture, and the ones still open, are listed in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

Phase 7 paints structural surfaces from scratch. Those materials are inspired by the retail colors and materials. They are not copies or upscales of `pak0` images. Copies and upscales stay out of the repo and out of the download.

## Lights

Opaque world color comes from the BSP lightmap, multiplied by the OpenGL 2 overbright bit. Lumen stays off. Models do not sample the BSP light grid. The phase 3 exit is a glance match, and that exit is still open until a paired still matches. Do not turn Lumen on, and do not retune the saved fills, to force it. While `M_Q3Lightmap` is on the mesh the picture turns those fills off. The numbers stay in the level for a map that has no lightmap.

Dynamic lights stay, because muzzle flashes, rockets, and BFG trails are gameplay communication. Map the Quake radius straight through the unit scale. Quake lights are unshadowed and additive. A Lumen point light with shadows and bounce is a different object. Start with unshadowed movable lights at the Quake radius so rocket lights do not turn a corridor into a new lighting design. Art can enable shadows per map after the match against the old renderer is done. Map lamps stay unshadowed. Shadow work, when it happens, uses a fill that is already in the picture, and it must not change that fill's intensity.

Sun shadows from OpenGL 2 do not have a single source in the BSP. Outdoor maps get a directional light aimed to match the skybox. That aim is per-map data, stored next to the level.

`LightForPoint` exists on the refresh API for `cgame`. Keep answering it inside ioquake3 from the BSP light grid. Game code that tints a rail or a corpse by that query must not start depending on Lumen.

## Effects, decals, 2D, video

Particles, smoke, blood, bubbles, rail cores, rail rings, lightning, and beams arrive as ref entities and polys. Rebuild the stock set as Niagara systems or simple mesh components keyed by type and shader path. Parameters are the ones already on the entity: origin, old origin, radius, rotation, color, shader time. Do not resimulate them in UE. `cgame` already decided where they are.

Decals: stop using `MarkFragments` clipped against BSP triangles. Those fragments will not sit on a rebuilt mesh. Send the mark as a point, a direction, a size, and a shader. UE projects a deferred decal onto the visible mesh. Lifetime and the cap on how many marks exist can stay where they are in `cgame`, with the bridge forwarding spawn and clear. Wall bullet marks are not drawn yet.

The 2D pass is how the existing HUD, menu, and console reach the screen without a UI rewrite. Record `DrawStretchPic` in order and replay it as textured quads after the 3D view. `RegisterFont` already rasterizes glyphs. Those textures travel as shaders. Console text then keeps working, including the drop-down and the chat. A console line has to start with `/` or `\` when the client would otherwise wrap it as chat.

RoQ cinematics stay decoded in `code/client/cl_cin.c`. The bridge uploads the RGBA frame and UE draws it full-screen. A cinematic on a map surface is separate and still waits.

`RDF_HYPERSPACE` is a fullscreen warp during teleports. One post-process material.

First-person gun, crosshair, and damage blobs have to draw over the world in the same way they do now. Depth-hack the gun. Draw the crosshair with the 2D pass so it is stable in the viewport. The 3D status-bar head is not drawn.

## Tooling

The missing piece is a porter from a Radiant `.map` to Unreal assets. UE 5.9's Interchange and Python import glTF. They do not import Quake brushes. Writing that porter is the map half of this project.

Put it in this repo as a small GPL program. It should shell out to q3map2 from GtkRadiant or NetRadiant-custom rather than fork that compiler into ioq3. q3map2 already parses both brush formats, subdivides patches, and numbers the inline models the same way the game does. Do not reimplement q3map2. Do not require `.map` files for the retail set. `pak0` does not contain them.

The porter:

1. Reads the `.map` (and, for a retail map with no `.map`, the `.bsp` inside the pk3).
2. Builds a convex polyhedron per brush and applies the face's texture matrix as UVs. Drops caulk, clip, and the other non-drawing faces.
3. Tessellates each `patchDef2` with q3map2's subdivision.
4. Runs q3map2 `-bsp -meta` with no vis and no light, and uses the resulting draw surfaces to delete faces that are buried inside other brushes. Entity grouping still comes from the `.map`, because that is where `func_door` is a separate object.
5. Writes glTF: one world mesh, one mesh per moving brush entity, named with the BSP model index, plus a sidecar of lights, fog brushes, sky shader, and `misc_model` instances.
6. Writes MD3s to glTF as morph frames or as a mesh plus sockets from the tags.
7. Writes a manifest: BSP checksum, `.map` file hash, shader family per section, texture paths, skin to material slot.
8. A Python step in the UE project imports that folder. The glTF is already in the meter space Interchange turns into the picture, so actor scale stays 1. Inline models are placed as movable actors. Nanite stays off, and the saved triangle count has to match the solid count.

Patch math also exists in `code/renderergl2/tr_curve.c` and `code/qcommon/cm_patch.c`. Call q3map2 for the numbers the compiler would have used, and keep those readers as the check that the tessellation matches the running game. On the BSP fallback, patches are the tessellation the BSP already stored.

Human work after the tool runs:

- Fix inverted smooth groups, bad UV islands, and patch cracks.
- Assign the material family where the heuristic guessed wrong.
- Author roughness and normals for the surfaces that need them.
- Aim the sun and the fog.
- Run the BSP overlay check.

The editor commandlet is the builder path. A player who does not install Unreal uses the picture's own first launch, which is phase 8 and is not built.

## Phases

Estimates are one experienced person unless noted. They assume stock `baseq3` only, a private build that is allowed to use the retail pk3s, and the convert path for models. The rebuild path for characters is extra and called out. Which boxes are checked is in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

**0. Spike, 3 to 5 weeks.** UE 5.9 project, one converted world and one inline door, one player MD3 on the convert path, a localhost protocol with camera and a handful of entities, shared-texture or a throwaway window. Exit criterion: walk the map in ioquake3 and see the UE picture match the BSP within the silhouette tolerance, including the door moving. Retail `q3dm1` has no `func_door`, so the door check is another map.

**1. Host, 8 to 12 weeks.** `renderer_unreal`, the versioned protocol, UE as the window, input forwarded back, 2D quad replay, cinematic upload, dynamic lights, first-person depth. Exit criterion: connect to an existing dedicated server and play `q3dm1` with the old HUD.

**2. Map porter, 8 to 12 weeks.** `.map` parse, brush faces and UVs, patch tessellation through q3map2, buried-face filter, one mesh per `func_*`, MD3 morph or VAT, skins, shader-family assignment, checksum manifest, Python import. BSP `-convert` only for maps that have no `.map`. Nanite stays off. Exit criterion: a batch run over every stock map that has a `.map`, a written list of the retail maps that had only a `.bsp`, and a failure report for both.

**3. Look, 6 to 10 weeks, programmer plus a technical artist.** Material families, sky domes, fog, Niagara stand-ins for rails, lightning, plasma, smoke, blood, and shells, unshadowed dynamic lights, color match against OpenGL 2 stills of `q3dm1` and `q3dm6`. Exit criterion: a deathmatch on those two maps that reads as Quake III at a glance, lit by Lumen. That exit is open. Lumen is off, and the color match is held.

**4. Stock set, 8 to 14 weeks of art on top of the batch convert.** Two artists land at the short end. Alignment overlay on every map, sun and fog, crack and silhouette fixes, view weapons, all 25 player models on the convert path, items and weapons. One retail map at a time. Exit criterion: the retail map list loads and a full match can be played on each.

**5. Model remaster, optional.** A few person-months of character work. Skeletal rebuild of the 25 players and the view weapons. Not required to prove the host. Do it after phase 4 so animation parity is judged against a picture that already matches. This is the player and view-weapon half of phase 7, under the same silhouette rules.

**6. Team Arena, optional.** Roughly half of phases 2 through 4 again. Same tools, new content. Missionpack shaders add a few families (the nailgun and the proxy effects). Budget a few weeks of importer fixes before the art pass.

**7. Modern picture, after phase 4.** The structural shell stays the BSP, so movement and shots stay exact. Ornaments, effects, surfaces, players, and weapons are remade. The new art is inspired by the retail map and is not a copy or an upscale of it. A showcase map is the first exit. The retail set is the same pass repeated. See Phase 7.

**8. Deliver, after one phase 7 map.** The download is the two programs and the phase 7 materials. On first launch the picture reads that player's Steam `pak0`, builds the map geometry on their disk, and applies the shipped materials. They do not install Unreal or Visual Studio. The geometry is not in the download. See Phase 8.

A single showcase map, stopped at phase 3, is a reasonable end if the question is "does this look worth it." The full retail set is phase 4. Phase 7 is the modern pass on a map that already plays. Phase 8 is how a player who does not build the project gets that pass.

Rough total for a faithful visual host of stock Arena, converted meshes, Lumen, old HUD: on the order of 8 to 12 person-months of engineering and technical art, plus 2 to 4 person-months of environment cleanup. A true model remaster is additional character art, not additional engine work. Phase 7 is further art on top of that host. AI shortens the texture and mesh iteration. The overlay check and the gameplay comparison stay a person's job, one map at a time.

## Phase 7

This pass starts after a map already plays in the picture. It does not change the game.

The structural shell is the blockout: floors, walls, ceilings, doors, and the other faces a player walks on or shoots. AI proposes the new surfaces, and UE is where they are assembled: materials, Nanite detail, Niagara, and lights. A person accepts a result only when that shell still matches the BSP overlay. The new images are painted from scratch and may only be inspired by the retail colors and materials. A copy or an upscale of a `pak0` image stays out of the repo. The shell itself stays out too. Phase 8 builds that shell on the player's machine.

Ornaments are not part of that shell. Statues, skulls, torches, banners, lamp flares, and other props are visual. Phase 7 hides the baked retail triangles for each one and puts a new mesh at the same entity origin. The new prop can be a different shape. It must not become cover, a step, or a blocker the BSP does not already have. Clip, nodraw, and the rest of the collision stay in ioquake3 and are not redrawn.

Maps, lighting, and effects are Unreal work. Materials, decals, wear, and Nanite surface detail sit on the structural faces. An AI texture or a Megascans or Fab surface goes straight onto those materials. Rails, plasma, smoke, shells, and the other effects are replaced outright, still spawned at the origin, radius, and color the client already sent. A showcase map can look modern with the editor alone. Blender does not become part of the game either way. The BSP and the clip stay in ioquake3.

Players and the view weapon are the meshes that want a DCC. Unreal can paint them, skin a simple mesh, and play the frames the client already sends. Sculpt, retopology, UVs, and weights come out better in Blender, then import as glTF. An AI mesh can skip Blender when the file is already a usable glTF. A person still checks that the gun sits on `tag_weapon`. The hit box stays the stock box. The mesh may be larger or smaller than that box.

What gets rebuilt:

- Maps. The rooms stay the BSP solid. The drawn shell adds triangles, bevels, and relief so it stops reading as boxes, in the retail neo-gothic horror, pushed further. Fire and the other animated textures become Niagara and materials. Nanite and Lumen are for that remake level. The import level stays on the lightmap. A copy of a `pak0` image stays out. The brief is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).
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

An original remake map and a remake of a stock map are different. A new layout this project designs can be shipped. A room-for-room recreation of `q3dm1` or `q3dm6`, even with new textures, is still id's map and cannot go in a public download. Requiring Steam does not license that redistribution.

Exit criterion: play a match on the rebuilt map with the stock rules and the stock `.bsp`. Doors, jumps, teleporters, and shot endpoints match the unrebuilt map. The overlay lists no silhouette break. The picture reads as a modern version of that map, including one player, one view weapon, and the common effects. One showcase map meets the exit. The other retail maps repeat the same check. The materials are project art. The openings and the collision are still the retail shell. The drawn surface may be denser. Phase 8 is what ships that pair.

The work list for one showcase map, and the rule that the next map waits on the showcase match, is in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

## Phase 8

This pass starts after one phase 7 map has materials worth handing to someone else. It does not remake the art, and it does not put the map mesh in the download. It is not built.

The player gets two programs: the ioquake3 build and the packaged picture. They already have Quake III. `fs_basepath` points at that Steam folder. On the first launch of a map, the picture finds no local level, reads that `pak0`, and builds the same shell the porter already builds: full triangle count, Nanite off, BSP checksum stored. The shipped materials then replace the retail images on that shell. A later launch uses the level already written on that machine.

The editor commandlet stays the path a builder uses. The picture's first launch is the path everyone else uses, so Unreal Editor and Visual Studio are not part of the download. The level is written under the player's picture data, the same place `Content/Porter` occupies on a builder's machine, and it is still left out of git and out of the zip.

What ships:

- The GPL programs and the packaged picture.
- Phase 7 materials, new ornament meshes, new effects, and any character or weapon mesh this project modeled from scratch.

What is built only on the player's disk:

- The map shell, its light entities, and the checksum. Those come from their `pak0`.
- A retail image, an upscale of one, or a mesh exported from an MD3. Those stay in Steam.

Exit criterion: a machine with only the zip and Steam Quake III starts `ioquake3` and opens the showcase map. The log shows the level built from that `pak0`. The picture uses the phase 7 materials. The zip contains no `Content/Porter` and no cooked retail shell. Doors, jumps, and shot endpoints still match the stock `.bsp`.

Players and view weapons that are still the converted MD3s keep arriving from the client, which reads Steam. Phase 7 replacements of those meshes ship with the picture only when the mesh is new work, not a clean copy of Sarge, Visor, or a stock gun.

The launch checks are in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

## Risks

**Silhouette drift.** The highest risk. Mitigate with the debug overlay and the unit tolerance, and by refusing layout changes in the art brief.

**Shader long tail.** A few stock shaders do something odd (a camera-facing banner, a scrolling energy tube, a deforming flag) and will look dead on the generic opaque material. The importer should emit a list of shaders that used `deformVertexes`, `tcMod turb`, `animMap`, or a non-opaque blend, and a person should assign those by hand. Expect a few dozen, not a thousand.

**Nanite and translucency.** Liquids, shells, and energy are ordinary meshes. Putting them on Nanite produces the wrong blend. The importer chooses from the material family, not from a global "enable Nanite" switch. The opaque shell stays non-Nanite as well, until enabling Nanite no longer replaces LOD 0.

**Scale and exposure.** A wrong scale makes Lumen and the camera near plane fight the map. Lock 2.54 and check the player height in the first week.

**Two clocks.** If UE also advances MD3 frames from `shaderTime`, poses will swim relative to hitboxes. UE displays the frame indices it was given.

**Latency.** Input through UE and pictures back from UE can add a frame. Measure mouse look on the spike before building the rest. If it feels worse than OpenGL 2, fix the loop before converting maps.

**No Radiant source for the retail set.** The porter is built for `.map` files. `pak0.pk3` does not contain them. Until a `.map` turns up, those levels take the BSP fallback, which is a faithful shell and a weaker starting point for a rebuild (no brush groups, no original curve lattice, weaker UVs). Mods that ship their `.map` are the easier input.

**Mods without a picture.** A pk3 that has only a new `.bsp` shows collision and no mesh until the porter has run. That is acceptable inside this scope. State it wherever the host is documented.

**UE6.** Keep the applicator as "set transforms, set material parameters, draw quads." Avoid building rules in Blueprints or the Actor framework. Those go away in UE6. Rendering, Nanite, Lumen, Interchange, and Python are the parts worth depending on.

**Color match.** Opaque color is the BSP lightmap. The glance exit stays open until a still matches the OpenGL 2 frame. Lumen stays off. The saved fill numbers and the lightmap formula are in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).

## Rights

The published engine work is GPL, the same way ioquake3 is. That covers `renderer_unreal`, the scene protocol, and the client hook that receives input. Those files live in this repo and ship as source.

The Unreal picture is a second program under Epic's EULA. Its source can be published next to the GPL tree, in `misc/ue_spike`, and anyone who builds it accepts that EULA. Epic's December 2026 terms allow distributing engine source. They do not let that program be relicensed as GPL, and they do not let it be linked into `ioquake3.exe`. One combined GPL binary is not available. The open project is two programs that talk over the protocol.

Quake III textures, music, maps, models, and the other retail data stay on the ioquake3 rule. They are not in this repo, and they are not GPL. Playing needs a real copy of the game. Point `fs_basepath` at that install, the same way a normal ioquake3 build does. The picture reads the assets the client already loaded from those pk3s. Re-exporting a map into Unreal does not create a right to upload those textures or that geometry.

id's Quake III tools terms allow free non-commercial New Creations that run only with the full game and must not put id's original assets in the pk3. GtkRadiant says do not redistribute id-copyrighted material. Texture packs people share are image-only and leave the BSP on the player's disk. `Content/Porter` is the map mesh itself and is not that kind of mod.

A public download of a rebuilt `q3dm6` is still a derivative of id's map. A machine that already has a legal copy can use that copy. Art this project owns, or a pack that allows derivatives, is what can be shipped as a download. Phase 8 is that split: the download carries the programs and the new materials, and the player's `pak0` supplies the shell.

Stock Quake III maps, and remakes that keep the original rooms, cannot be publicly packaged even if Steam is required. Each player imports from their own `pak0` or sees the colored fallback. Gameplay still uses Steam for collision, weapons, sounds, HUD, player models, and pk3 checksums. Original geometry and art owned by the project can cook into the picture and ship.

## What this does not buy

Movement, weapons, netcode, and servers stay exactly the ones in this tree. A player on the UE host is still an ioquake3 client speaking the ioquake3 protocol. Dedicated servers do not change. Demos, pure servers, and pk3 checksums keep working, because the BSP the server checks is untouched.

The host will not make an arbitrary 2004 mod pretty. It will make the stock picture, and any other content run through the importer, render in UE 5.9.

## First decision

Before any of the phases: choose convert or rebuild for the first milestone, and choose which single map is the spike.

Recommendation: convert, `q3dm1`, then `q3dm6` as the look target. `q3dm1` is small. `q3dm6` has patches, a strong sky, and the lighting that will show whether Lumen helps or fights the art. Leave skeletal rebuilds and Team Arena until that match is fun to look at. The spike that was actually checked used `q3dm2` for the door, because retail `q3dm1` has no `func_door`. That check is in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md).
