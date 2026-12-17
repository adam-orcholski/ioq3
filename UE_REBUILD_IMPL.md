# Unreal picture implementation

The idea is in [UE_REBUILD_PLAN.md](UE_REBUILD_PLAN.md). The from-scratch model brief is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md). Install and run the picture from [README.md](README.md#unreal-picture). This file is the phase log: commands, counts, and the boxes for the machine that checked each step.

ioquake3 stays the simulation. The picture is a separate process. Do not put Unreal headers in the GPL tree.

A box is checked when that step was finished. An open box is the remaining work. The next open phase 3 box is the lamp flares.

## Where the work stands

- [x] **0. Spike.** Exit met on `q3dm2`. Retail `q3dm1` has no `func_door`.
- [x] **1. Host.** Exit met locally: a client on the dedicated server, playing `q3dm1` with the old HUD.
- [ ] **2. Map porter.** The BSP list and the BSP batch are in. The Radiant batch is open. `pak0` has no `.map` files, and q3map2 was not run. Nanite stays off.
- [ ] **3. Look.** Steps 1 through 4 are checked. The next step is the lamp flares. The color match and Lumen stay held. The written exit, a glance match lit by Lumen, is open.
- [ ] **4. Stock set.** One retail map at a time. `q3dm1`, `q3dm2`, `q3dm4`, and `q3dm6` already have local picture levels.
- [ ] **5. Model remaster.** Not required to prove the host. Sarge first.
- [ ] **6. Team Arena.** Missionpack shader fixes, then the phase 4 checks.
- [ ] **7. Modern picture.** One showcase map, then the same pass. The rules are in the plan.
- [ ] **8. Deliver.** Not built. Starts after one phase 7 map has materials worth handing over.

## Preconditions

A legal Quake III Arena install. Phase 0 reads `pak0.pk3` through `fs_basepath`. The Steam layout used here is `D:\SteamLibrary\steamapps\common\Quake 3 Arena`.

### Unreal Engine

Install **Unreal Engine 5.9** from the Epic Games Launcher. That is the only Epic product the spike needs.

In the engine install options, leave Android, iOS, consoles, and engine source unchecked. The Windows editor target is enough. `ProceduralMeshComponent` ships with the engine. The project turns it on. No marketplace packs, Quixel, or starter content.

The project file is `misc/ue_spike/Ioq3Spike/Ioq3Spike.uproject` (`EngineAssociation` 5.9). The editor compiles `Ioq3Spike` the first time that file is opened.

Unreal Engine 5.9 is installed at `D:\Unreal Engine\UE_5.9` (`++UE5+Release-5.9-CL-61469031`). `ProceduralMeshComponent` is in that install. `Ioq3Spike` has been compiled with `Ioq3SpikeEditor Win64 Development` and run with `UnrealEditor.exe -game`. The checked picture is that window, with `ue_spike_view` closed.

### Visual Studio

Modify the existing Visual Studio install. This machine has Visual Studio 18 Community, and that compiler (MSVC 14.52) already built the spike. Epic's 5.9 Visual Studio page lists Visual Studio 2026 18.0 or later for general development on the current engine line, and Visual Studio 2022 17.14 or later on the 5.8 row of the same page. MSVC minimum 14.38, recommended 14.50. Do not add an older MSVC toolset to match an old guide.

Workloads:

- .NET desktop development
- Desktop development with C++
- .NET Multi-platform App UI development
- Game development with C++

Under **Game development with C++**, in the installation details pane, tick:

- C++ profiling tools
- C++ AddressSanitizer
- Windows 11 SDK, the newest entry (10.0.26100 or newer). One SDK is enough. Epic's version table says minimum 10.0.22621.
- Unreal Engine installer. That checkbox is a small Visual Studio component, not the engine. Leave it unticked when the Epic Games Launcher is already installed. The Visual Studio package is an old launcher MSI, and it fails with code 1603 while that launcher is running.

Leave Android, iOS, Cocos, and IncrediBuild unticked. Leave the MSVC component selected if it is already selected.

.NET 10 is what Unreal Build Tool expects on Visual Studio 2026. The .NET workloads above supply it.

On this machine those workloads are installed: Desktop development with C++, .NET desktop development, .NET Multi-platform App UI development, and Game development with C++. MSVC is 14.52.37025. The Windows 11 SDK is 10.0.26100.0. The .NET 10 runtime is 10.0.16. The Unreal Engine installer checkbox is off, which is the right state. `pak0.pk3` is at `D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3`.

## Phase 0

- [x] The exit was a walk through `q3dm2` whose picture matched the BSP, including door `*1`. `q3dm1` cannot show that door.

`renderer_unreal.dll` is a normal refexport (`cl_renderer unreal`). ioquake3 keeps the simulation. Each frame it sends the camera, the world mesh, one inline model, and one player family to `127.0.0.1:27971`. The C checker is `ue_spike_view`. The UE project is `misc/ue_spike/Ioq3Spike`. Run only one listener. They share the port.

The listener draws the picture. Two listeners exist and they use the same port, so run only one:

- `ue_spike_view`, the C checker. This is what was built and run for the selftest.
- `misc/ue_spike/Ioq3Spike`, the UE 5.9 project. `ASpikeReceiver` listens, builds a procedural mesh per name, and drives a camera. Later checks use this window. Leave `ue_spike_view` closed while it is open.

### What the spike publishes

Protocol version 1, little-endian, scale 2.54 (one Quake unit is one inch). Each packet is `uint32 byteCount` plus a payload. Payload types are hello (1), mesh (2), and frame (3), from ioquake3 to the picture. Input (4) comes back the other way: a key, a mouse delta, or a character. Image (5) is one RGBA picture, and quads (6) are that frame's 2D stretch pics. Caps are 128 entities and 32 lights. Definitions are in `code/renderer_unreal/ue_proto.h`. `ue_spawn 1` launches the picture. `ue_editor` and `ue_project` override the editor exe and the `.uproject` when they are not found from the registry and the repo layout. `ue_picture` is `import` or `remake`, read when the picture starts. `import` is the porter path. `remake` asks the picture for `/Game/Remake`. The art brief for that path is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).

Meshes come from BSP draw surfaces. Indexes are local to each surface. Nodraw and flares are skipped. Patches are tessellated at level 4. Inline brush vertices stay in the space the file stored them in. The entity origin and axis are the same transform Quake applies. The world model `*0` is drawn at the identity and is not sent again as an entity.

The UE receiver converts a point `(x, y, z)` to `(x, -y, z) * 2.54`. After that vertex Y flip, an identity Quake axis stays an identity Unreal axis. Camera forward and up use the same Y flip, and horizontal field of view is `fov_x`. Both windings are emitted so the Y flip does not hide a side.

Player meshes are MD3 frame 0 on the convert path, not a skeleton. The spike latches the first `models/players/<name>/` family and accepts `lower`, `upper`, and `head` for that family. Tags are still lerped inside the renderer. A live `q3dm2` run sent Uriel `lower.md3` (261 verts) and `upper.md3` (265 verts). The default head model is Sarge, a different family, so the head was not sent.

World, door, and player meshes started as flat colors, drawn as emissive so the halls stay visible with auto exposure off. Phase 1 kept that emissive color. There are no lightmaps. Dynamic lights in the frame packet are unshadowed point lights on that color. 2D pictures are separate: shader scripts and TGA, PNG, and JPEG files become image packets, and the stretch pics drawn after the 3D scene become a quad packet. The Unreal HUD draws those quads with alpha. A fullscreen RoQ uses the same image packet, with a handle at or above 3000, and one quad. The C viewer ignores image and quad packets.

### Maps

Retail `q3dm1` has no inline brush models, so it cannot show a moving door. Its world still loads: 18736 verts, 16619 triangles. A downward view from the bounds center lit 333611 of 518400 pixels.

`q3dm2` is the smallest stock map with a `func_door`. Door `*1` is 24 verts and 12 triangles. Drawing it alone, then shifting the origin up by 64, changed 56979 framebuffer bytes and left 45312 door pixels in view. A live view moved that door's origin from 0 to about 140 cm along X.

A live `+devmap q3dm2` loaded that world, that door, and the Uriel meshes, and held one connection to the viewer. The C viewer raster is software, so the game hitches while a frame is filled.

### Build

From a Visual Studio x64 developer shell, with Ninja on `PATH`:

```
cmake -S . -B build-spike -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SERVER=OFF -DBUILD_GAME_QVMS=OFF -DBUILD_GAME_LIBRARIES=OFF -DUSE_OPENAL=OFF -DUSE_HTTP=OFF -DUSE_CODEC_VORBIS=OFF -DUSE_CODEC_OPUS=OFF -DUSE_VOIP=OFF -DUSE_MUMBLE=OFF -DBUILD_RENDERER_GL1=OFF -DBUILD_RENDERER_GL2=OFF
cmake --build build-spike --target ue_spike_view renderer_unreal ioquake3
```

`BUILD_RENDERER_UNREAL` defaults on and requires `USE_RENDERER_DLOPEN`. Outputs land in `build-spike\Release\`. Copy `code\thirdparty\libs\win64\SDL2.dll` next to those executables if it is not already there.

`ue_spike_view --selftest <bsp>` checks the world, and checks door motion when the map has an inline model. Extract `maps/q3dm1.bsp` or `maps/q3dm2.bsp` from `pak0.pk3`. The selftest returns 0 after printing `selftest ok`.

### Run

To play, follow [README.md](README.md#unreal-picture). The commands below start the C checker, `ue_spike_view`, which shares the picture's port. Leave that checker closed while the Unreal window is open.

Give the game its own home directory so it does not write `baseq3` into your user profile. Leave that directory without a `q3config.cfg` so the test uses `default.cfg` from `pak0` (WASD, mouse look, stock binds). A copied config overrides those binds. `+set cl_renderer unreal` still selects the picture.

C picture:

```
build-spike\Release\ue_spike_view.exe
build-spike\Release\ioquake3.exe +set fs_basepath "D:\SteamLibrary\steamapps\common\Quake 3 Arena" +set fs_homepath "%TEMP%\ioq3-spike\home-default" +set cl_renderer unreal +set sv_pure 0 +set s_initsound 0 +set r_fullscreen 0 +devmap q3dm2
```

The renderer retries the port about once a second, so the listener can start second. The client log should contain `unreal spike: maps/q3dm2.bsp world 27826 verts, door *1 24 verts` and one `unreal spike connected` line.

## Phase 1

- [x] The exit was a client on the dedicated server, playing `q3dm1` with the old HUD.

On Windows the renderer launches the Unreal picture once, hides the SDL window, and sends mouse and keys from that window back into `Com_QueueEvent`. Closing the picture stays closed. The view weapon is `models/weapons2/machinegun/machinegun.md3`, drawn in front of the world. Retail `*_hand.md3` files are tags only, so the fist is absent. The local body stays hidden. The 3D status-bar head is not drawn, because that icon camera was replacing the player view. HUD images are the old TGA, PNG, and JPEG stretch pics, drawn with alpha in the 1280x720 window. A missing image is skipped. Dynamic lights are unshadowed point lights on the emissive color. A fullscreen RoQ is uploaded and drawn with the 2D quads. A cinematic on a map surface still waits.

`build-spike\Release\ioq3ded.exe` is the dedicated server. A checked run served `q3dm1` on `127.0.0.1:27960`, and the client joined with `+connect 127.0.0.1`. The picture showed the arena hall, the rocket launcher, and the old HUD (health, armor, ammo, weapon bar, crosshair).

One window: run ioquake3 and leave `ue_spike_view` closed. Click the Ioq3Spike window and walk with WASD and the mouse. Auto exposure is off. The startup map is `/Engine/Maps/Entry`. World, door, and player materials are emissive. A checked `q3dm2` run showed the gothic halls, and walking in that window moved the camera.

## Phase 2

- [x] BSP list and BSP batch. `pak0` has no Radiant files, and q3map2 was not run.
- [ ] Radiant batch: brush faces, q3map2 patch tessellation, and the buried-face filter.

`build-spike\Release\ue_porter.exe` reads a pk3 and writes the BSP-only map list. A checked run of the Steam `pak0.pk3` found 31 maps, no `.map` files, and no load failures. The report is `misc/ue_porter/retail-bsp-only.txt`. `q3dm1` is 18736 verts and no inline model. `q3dm2` is 27826 verts and door `*1`.

```
build-spike\Release\ue_porter.exe "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" misc\ue_porter\retail-bsp-only.txt
```

`ue_porter export` writes one BSP as glTF and a shader manifest. Positions are meters `(qx, qz, -qy) * 0.0254`. Indices are swapped once. Families and the first texture path come from `scripts/*.shader`. The same command also writes the phase 3 albedo next to the glTF. Those pictures are not committed. The checked `q3dm2` file matched the live picture: world 27826 verts and 26521 tris, inline `*1` and `*2` each 24 verts and 12 tris, crc `5dcae1f4`. `q3dm1` is 18736 verts and 16619 tris. Origins stay out of the vertices.

Families come from `scripts/*.shader`: `surfaceparm sky`, `skyparms`, and `blendFunc`. A surface with no script stays opaque. A checked `q3dm2` pass read 1399 definitions from 27 scripts. The toxic sky is `sky`, the pool light is `additive`, and `textures/gothic_wall/oct20clava` stays opaque because that wall has no script.

The same manifest lists the entity lump: worldspawn message House of Pain, 79 lights, 27 `misc_model` props, and doors `*1` and `*2`. Sky is `textures/skies/toxicskytim_dm5`. Fog brushes are axial bounds in Quake units. `q3dm2` has none. A checked `q3dm4` recorded `textures/sfx/xdensegreyfog` on 197 surfaces. `q3dm9` recorded six fogs whose surface counts match the BSP.

The same export writes `model` and `model2` MD3s found in `pak0.pk3` through `pak8.pk3`. `q3dm2` lists 10 missing mapobject meshes, and none of those files are in the paks. `q3dm0` wrote `fembotbig.md3` (417 verts, 1 frame) and `xray.md3` (405 verts, 1 frame). Origins stay out of those meshes. `ue_porter batch` repeats that export for every BSP in the pak and writes a failure report. A checked run of the Steam `pak0.pk3` exported 31 maps with 0 failures. The report is `misc/ue_porter/retail-bsp-export.txt`. The world vert counts match the list. The `.map` line is 0 maps because q3map2 was not run. q3map2 is not reimplemented. The glTF files stay out of the repo. Those meshes are retail geometry and were written under `%TEMP%\ioq3-spike\porter`, not into the repo.

```
build-spike\Release\ue_porter.exe export "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" maps/q3dm2.bsp %TEMP%\ioq3-spike\porter
build-spike\Release\ue_porter.exe batch "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" %TEMP%\ioq3-spike\porter\batch misc\ue_porter\retail-bsp-export.txt
```

`ue_porter md3` writes one MD3 as morph targets plus tag sockets. Frame 0 is the imported pose, at weight 0. A checked sarge `lower.md3` was 363 verts and 191 frames. Upper is 328 verts. Head is 108 verts. `machinegun.md3` is 188 verts and one frame. `machinegun_hand.md3` is tags only. When the MD3 has more than one frame, the glTF also has one joint named `md3` with every vertex weighted to it. UE 5.9 keeps those morph targets only on a skeletal mesh. The manifest names each skin surface as a glTF primitive slot. `lower_default.skin` puts `l_legs` on slot 0. Tag names that are not surfaces have no slot. The files stay under `%TEMP%\ioq3-spike\porter`.

```
build-spike\Release\ue_porter.exe md3 "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" models/players/sarge/lower.md3 %TEMP%\ioq3-spike\porter
```

`misc/ue_porter/import_gltf.py` imports that glTF with `UnrealEditor-Cmd -ExecutePythonScript`. The path is the `IOQ3_PORTER_GLTF` environment variable. Do not pass `-NullRHI`. Nanite stays off on every mesh. Enabling it replaces LOD 0 with a reduced fallback, and that fallback is what the picture draws when `r.Nanite` is 0. The import checks that the saved triangle count is still the solid count, and fails if Nanite is enabled or the Nanite triangle count is not 0. `IOQ3_PORTER_MESH_ONLY=1` replaces the meshes and leaves the picture level in place. It does not clear the destination and it does not replace the level, so saved lights stay. Inline models are movable actors and the world stays static. A glTF that has morph targets imports as a skeletal mesh and stays non-Nanite. Scale stays 1. A checked sarge `lower.md3` import wrote `/Game/Porter/lower_picture`: 336 tris, 190 morph targets, Nanite off, and frame 0 as the base pose. Interchange reported 387 vertices against 363 in the glTF. The imported level stores the BSP checksum as metadata tag `ioq3.bsp_crc`. The checked `q3dm2` value is `5dcae1f4`. Retail assets under `Content/Porter` are gitignored. The startup map is still `/Engine/Maps/Entry`. Geometry and textures stay outside the repo.

After a commandlet, strip the whole `[/Script/AndroidFileServerEditor.AndroidFileServerRuntimeSettings]` section from `DefaultEngine.ini`, including the token that section carries. The file should end at `bSmoothFrameRate=False` and one line ending.

## Phase 3

- [ ] The look exit is open. Albedo, blend modes, and a sky dome are on `q3dm2`. One fog volume is on `q3dm4`.

Each texture is one glTF material. The first map image is copied beside the glTF as base color and emissive. A `.tga` is written as PNG, and a shader path that ends in `.tga` is also tried as `.jpg`. A translucent shader imports as alpha blend. An additive shader adds that albedo. Sky triangles are omitted from the blend mesh, and a sphere just outside the world bounds uses the first sky image. UVs on that dome repeat 3 by 2. There is no second sky layer.

Nanite allows 64 sections, so the opaque world is `model0` and, when needed, `model0_2`. A checked `q3dm2` import wrote `/Game/Porter/q3dm2_picture` and stored BSP checksum `5dcae1f4`. That earlier mesh was 20877 and 2318 triangles, with a 2674-triangle blend. The lightmap export replaced it. The counts in force are the later mesh-only numbers. World stays static, inlines stay movable, scale stays 1. The sky dome is a static mesh, textured with `textures/skies/bluedimclouds`, Nanite off, and the picture scrolls it.

Those levels are local retail data and are not in git. Nanite stays off. The lightmap export is the mesh the picture uses now. Filter shaders such as the tongue sit on the opaque mesh, so the solid counts moved: `q3dm1` `model0` 13105, `model0_2` 2679, blend 208, sky 740; `q3dm2` `model0` 22490, `model0_2` 2532, blend 847, sky 740, and each door 8 opaque plus 4 blend; `q3dm4` `model0` 24749, blend 2623, sky 744; `q3dm6` `model0` 29108, blend 652, sky 744. The solid totals stayed the same on each map, including 27372 on `q3dm4` and 29760 on `q3dm6`. Lightmapped blends moved onto `model0`. Mesh-only left the picture levels in place. With Nanite left on, `q3dm1` had been drawing a 3165-triangle fallback and the statues came apart. Do not run a full import to fix meshes on those four maps. Do not mesh-only the old look-tex `q3dm1.gltf`. That file still marks the tongue see-through.

A fog brush is still imported as a translucent unlit box, inset 2 Quake units. The picture hides that box and fades the view by distance while the camera is inside it. UE's local fog volume is a sphere, so the box is not switched to one. A checked `q3dm4` import wrote `/Game/Porter/q3dm4_picture` with checksum `5b588973` and one volume for `textures/sfx/xdensegreyfog` (mins -640 -1024 -384, maxs 256 -512 -256, color 0.7 0.7 0.7, depth 1700). `q3dm2` has no fog.

The picture also scrolls liquid, slime, and water, runs lava turb and the lava vertex wave, lays `firegorre` under the energy sheets, waves banners, crossfades the torch frames, cycles the computer-screen letters, and pulses `x_conduit`. A `q3dm6` session logged `conduit 1`. The dress line is `ioq3 spike: dressed fog %d scroll %d lava %d fire %d banner %d flame %d screen %d conduit %d`.

Effect records ride the frame: rail, lightning, plasma, smoke, blood, shell, and sprite. Beams are additive tubes. Puffs are camera-facing quads, and plasma, smoke, blood, shells, and sprites also get a Niagara puff. Niagara puffs were drawn in a bot match. `q3dm1` logged `fx 1 kind 3` (plasma) and the door-hall still showed that puff. `q3dm6` logged `niagara puff system loaded`, `niagara stand-in on 6 effects`, and `fx 6 kind 6` (a shell). Shells are not also sent as models. Closing the picture window quits ioquake3. Every keyboard and mouse key is sent back, including punctuation, the function keys, and the numpad. Shifted characters follow the US layout. The console key does not type a backtick.

`q3dm1` and `q3dm6` stream from `/Game/Porter`. Opaque walls take their color from the BSP lightmap. The glTF still writes opaque emissive 0.45 so a raw viewer has a picture. Lumen stays off.

The saved stand-in lights stay in the level. They are the fallback for a mesh that has no `LightScale` parameter. Map-light colors are stored by named channel (`r`, `g`, `b`, `a` on the color). Intensity is the light value times 4, clamped to 40–2500, then times 0.35 when that result is 100–240, then times 0.14 more when the Quake origin Z is above 250. Radius is `max(value, 80) * 2.54`. Inverse-squared falloff is off, the falloff exponent is 2, and map lamps do not cast shadows. `ioq3_fill` is intensity 8.5, color 255, 176, 102, aimed with direction `(0, -1, 0)`, priority 1, no shadows. `ioq3_fill_down` is saved at 1.25 and aimed with `(0, -0.25, -1)`. With no lightmap the picture raises it to 4, priority 0, shadow distance 16000, and it is the shadow caster. The sky light actor has to stay or the loader drops the level. The importer writes intensity 0.35 and real-time capture. With no lightmap the picture uses intensity 2, color `(1, 0.7, 0.4)`, a black lower hemisphere, and no recapture. Wood-ceiling instances were hand-set to emissive 0.135 and stair risers to 0.16. Those numbers did not drive the door hall. `ioq3_fill` did. A lightmap mesh-only replaces the instances. Do not multiply the ceiling by 0.3 again, and do not retune these intensities.

Against the OpenGL 2 `q3dm1` still (`r_hdr 1`, 1280x720, `setviewpos 672 1149 96 90`), the door hall reads as the Arena gate. Sampled thirds, before the lightmap: floor about 70,30,11 against 73,29,7, a near column about 138,71,34 against 148,87,38, and the ceiling about 91,54,29 against 38,18,6. The ceiling was warm and about twice the OpenGL still. That still is the stand-in, not a lightmap match. The OpenGL 2 `q3dm6` still is the lava arch at eye (-200, 224) yaw 90. That eye sits inside a visual face. An open view at about (-220, 270) yaw 90 shows the arch edge, the stone wall, and the wood base. It is not the same framing, and the wall sconce still clips. The paired still is `setviewpos -220 160 96 90`. The teleport slides a spectator forward, and `viewpos` on both runs rests at eye (-220, 224, 123) yaw 90. The OpenGL 2 frame is `lava-arch-gl3`. The picture frame is `lava-arch-ue7`. Both show the arch opening, the skull above it, the stone wall, and the wood base. The OpenGL frame is pillarboxed and includes more of the ceiling and the floor. The picture frame is full-bleed and still shows the arch opening. The `q3dm6` overhead grate is `proto_grate4` on `M_Q3BlendLit`. `setviewpos -860 120 320 0` rests at eye (-783, 120, 347) yaw 0. The OpenGL frame is `grate-gl` and the picture frame is `grate-ue`. In that overhead band, pixels above a flat dark read about 80 and 129 at the median and ninth tenth in OpenGL, and about 71 and 111 in the picture. The stored grate texture’s opaque texels sit at about 40 and 52, so the bars are taking the scaled atlas.

`ue_porter export` reads the BSP lightmap lump. Pages are 128 by 128 RGB. The GL2 upload shifts each byte by 1 (`r_mapOverBrightBits` 2 minus `r_overBrightBits` 1). If a channel passes 255, the color is scaled so the max channel is 255. The atlas uses a 2 texel gutter, stride 132, 8 columns, and one extra white page. A surface with no lightmap, including fullbright, samples the center of that white page. V is not flipped: lump row 0 is written first and the UVs are unchanged. The second UV is `TEXCOORD_1`. Opaque materials also reference the atlas as an occlusion texture on that UV so Interchange keeps the channel. The clamp sampler belongs only to the lightmap. Albedo textures keep the default repeat sampler. The PNG sits beside the glTF as `{stem}_lightmap.png` and is not committed.

`M_Q3Lightmap` multiplies the sRGB albedo by the linear atlas and by `LightScale` 4, and plugs that into emissive. 4 is the OpenGL 2 overbright bit times the remaining filmic display scale. At 2 the door-hall walls were about half the OpenGL still. At 4 those side walls match. The carved door and the floor center stay darker. Base color stays the albedo, so a rocket or muzzle light still adds. Roughness is 1, specular is 0, metallic is 0, and the material is one-sided. The parent’s default lightmap texture is `T_Q3LightWhite`, sRGB off, because a linear sampler cannot compile against the engine’s sRGB white square. The imported atlas is sRGB off, no mips, clamped, vector-displacement compression. The importer parents only opaque slots, sets `Albedo`, `Lightmap`, and `LightScale` 4, and writes the blend mode again. Tongue, `surface8`, `chapthroat2`, and `pitted_rust2` are opaque and take the lightmap. `chapthroatooz` stays translucent. Blend, additive, and sky slots keep their own materials. Dress still matches the slot name. It reads the `Albedo` parameter, so lava and the other replacements do not sample the atlas.

`M_Q3Glow` is that same multiply plus the last `GL_ONE` `GL_ONE` map from a shader that already had a lightmap stage. The wave uses Quake’s table times identity light 0.5. Stretch, then scale, then scroll, run on that map. A `clampmap` is clamped. Slots with no pulse stay on `M_Q3Lightmap`. Dress still replaces `x_conduit` by name, so that panel keeps its own animator. On `q3dm6` the twelve are the jump pads, the border and pad-wall pulses, the pentagram, the proto light, the ceiling lights, and the conduit base. `blocks18cgeomtrnx` has no additive stage, so it is solid and does not pulse. On `q3dm1` the two are the pentagram and the computer-screen letters. Dress still replaces `computer_blocks17`, so that screen keeps its letter cycle. On `q3dm2` the one is the pentagram. On `q3dm4` the seven are the tesla slime, the tech border, the gothic light, both ceiling blends, the pentagram floor, and the demon light.

Mesh-only (`IOQ3_PORTER_MESH_ONLY=1`) deletes the static meshes, imports the glTF, and returns before it replaces the level. Checked on the light exports, with the picture umaps left at their previous size: `q3dm1` 78 lightmap slots and 2 glow slots, `q3dm2` 86 and 1, `q3dm4` 44 and 7, `q3dm6` 62 and 12. The picture levels stayed `q3dm1` 167439 bytes, `q3dm2` 162173, `q3dm4` 20221, and `q3dm6` 205240. Nanite stayed 0. A future map uses the same export and the same import. A full import still spawns the stand-in lights at the numbers above. When any material on the loaded level exposes `LightScale`, the picture sets `ioq3_fill`, `ioq3_fill_down` (shadows off), the sky light, and point lights named `light` plus digits to intensity 0. It does not delete those actors. Dynamic rocket and muzzle lights stay. A level with no `LightScale` keeps the old overrides. The `Ioq3SpikeEditor` Development target was rebuilt with that check (`SpikeReceiver.cpp` compiled, result succeeded). Restart the editor picture to see the lightmaps. The packaged exe does not have them until a cook, and this pass did not cook.

`q3dm4`’s picture level had meshes and fog and no sky light, so the loader would have dropped it. A sky light actor was added on that level and the fog tags were left alone. It still has no fill actors. With the lightmap material present the picture keeps the sky intensity at 0.

The glance exit is open. The door-hall still at `setviewpos 672 1149 96 90` is right-side up. Side walls at `LightScale` 4 match the OpenGL 2 grid. `killblockgeomtrn`, `skullarch_b`, `demon_block15fx`, and `largerblock3b_ow` are opaque now, because a lightmap modulate is the surface and the earlier blends were only the fire underlay. `chapthroatooz` stays translucent: it is nonsolid and has a real alpha blend. Dress still builds the fire sheet on those four names, and that sheet multiplies by the slot’s lightmap at scale 4. A sheet with no atlas keeps a white lightmap and scale 1. On the door center that moved the sample from about 80, 51, 35 to about 89, 50, 35. The OpenGL still is about 154, 81, 41. The floor center is still about 87, 38, 11 against about 110, 82, 65. Do not turn Lumen on. Do not raise `LightScale` past 4 to chase the floor. The walls already match.

- [x] Albedo, blend modes, and the sky dome, on `q3dm2`.
- [x] Fog fade, sky scroll, and liquid, slime, and water scroll.
- [x] Lava, `firegorre` sheets, banners, torch frames, computer screens, and `x_conduit`.
- [x] Full mesh, Nanite off, for `q3dm1`, `q3dm2`, `q3dm4`, and `q3dm6`. The other retail maps are still unimported.
- [ ] Lamp flares. `slamp3` and `gratelamp_flare` are one-quad sections of the world mesh. Each quad needs its own center before it can face the camera. A billboard from the mesh origin aims them wrong.
- [x] Paired `q3dm6` lava-arch still. The OpenGL eye at (-200, 224) sits inside a face. The open pair rests at eye (-220, 224, 123) yaw 90 and both frames show the arch opening.
- [x] Lightmap-lit blends. Opaque walls use the BSP lightmap. The carved-door fire sheet samples that atlas too. On `q3dm1`, `q3dm2`, `q3dm4`, and `q3dm6`, a lightmap plus a later additive stage plays that last map on `M_Q3Glow`. A see-through surface that still had a lightmap stage uses `M_Q3BlendLit` (`q3dm1` 2, `q3dm2` 3, `q3dm4` 0, `q3dm6` 2). The `q3dm6` overhead grate is in both stills at eye (-783, 120, 347) yaw 0.
- [x] Wall bullet marks. The renderer clips each mark onto the world mesh, and `gfx/damage/bullet_mrk` darkens the wall where that texture is white. On `q3dm6` the open shot rests at eye (-1353, -320, 178) yaw 0. The picture logs `ioq3 spike: mark decal`, and the still shows a dark hole on the stone.
- [ ] Glance color, including the ceiling, and Lumen.

## Phase 4

The 31-map glTF batch exists. Playing each retail map in the Unreal picture does not. Do one map at a time. `q3dm1`, `q3dm2`, `q3dm4`, and `q3dm6` already have local picture levels. A reimport of those four uses mesh-only so the saved lights stay.

- [ ] Import the map with Nanite off and check the solid triangle count. Exit: the picture log shows `porter level <map> shown` and the mesh count matches the export.
- [ ] Dress check. Exit: sky, fog, lava, liquids, banners, torches, screens, and conduits on that map move, and the dress log counts them.
- [ ] Alignment. Exit: the BSP overlay lists no silhouette break on a walk from each spawn.
- [ ] Items and weapons. Exit: the pickups and the view weapon for that map read in a match.
- [ ] Play. Exit: a full match on that map, then the next map.

## Phase 5

The skeletal players and view weapons are the character half of phase 7. One family is the pattern. The other 24 repeat it. The silhouette rules are in the plan. The Sarge art brief is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).

- [ ] Sarge. Exit: lower, upper, and head are a skeleton, the hit box in ioquake3 is unchanged, the mesh may be larger or smaller than that box, and the poses match `animation.cfg`. The brief is in [UE_REBUILD_REMAKE.md](UE_REBUILD_REMAKE.md).
- [ ] The other player families. Exit: each family passes the same box and pose check.
- [ ] View weapons. Exit: each gun sits on `tag_weapon` and stays a foreground primitive.
- [ ] Powerups. Exit: invisibility, quad, battle suit, and regen stay obvious on the new meshes.

## Phase 6

Team Arena repeats phases 2 through 4. The nailgun and the proxy effects are the new shader families.

- [ ] Importer fixes. Exit: a missionpack shader report with the nailgun and the proxy effects assigned, and no new `IMPORT FAIL`.
- [ ] One missionpack map. Exit: the same five phase 4 checks on that map.
- [ ] The rest of the missionpack maps. Exit: a match on each.

## Phase 7

The structural shell stays. Ornaments, effects, surfaces, players, and weapons are remade. What may ship, and what stays the BSP, is in [UE_REBUILD_PLAN.md](UE_REBUILD_PLAN.md). Do one showcase map. Leave the last box open until that map's match box is checked.

- [ ] Structural materials. Exit: floors, walls, ceilings, and doors wear new albedo, normal, and roughness inspired by the retail surfaces. The shell triangles are unchanged. No `pak0` image is copied or upscaled into the material.
- [ ] Ornaments. Exit: each statue, skull, torch, banner, and flare on that map is a new mesh at the retail origin, the baked triangles for that prop are hidden, and a shot that missed the prop in stock Quake still misses.
- [ ] Effects. Exit: rail, lightning, plasma, smoke, blood, shells, and sprites on that map are the new look, still spawned at the client origin and radius.
- [ ] One player and one view weapon. Exit: that pair is new work, the hit box is unchanged, the mesh may be larger or smaller than that box, and the gun sits on `tag_weapon`. Phase 5 is this step for all 25 families.
- [ ] Match check. Exit: doors, jumps, teleporters, and shot endpoints match the stock `.bsp`, and the overlay lists no silhouette break.
- [ ] Next map. Exit: the five boxes above on that map. Leave this box open until the showcase map has its match box checked.

## Phase 8

This pass is not built. It starts after one phase 7 map has materials worth handing over. The download rules are in [UE_REBUILD_PLAN.md](UE_REBUILD_PLAN.md).

- [ ] One map, no editor. Exit: the packaged picture, launched by ioquake3, builds the showcase shell from the Steam `pak0` when the local level is missing. The log names that `pak0` and the solid triangle count. Unreal Editor is not running.
- [ ] Materials on that shell. Exit: the phase 7 structural materials and the new ornaments and effects are the ones on screen. The retail images are not.
- [ ] Second launch. Exit: the level already on disk is shown and the `pak0` is not rebuilt.
- [ ] The zip. Exit: a machine with only the zip and Steam Quake III plays the showcase map. The zip has no `Content/Porter` and no cooked retail shell.
- [ ] The other phase 7 maps. Exit: the four boxes above for each map whose phase 7 match box is checked.
