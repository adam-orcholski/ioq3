# Graphics rebuild

The analysis and the phase plan are in `rebuild.md`. Install and run the picture from [README.md](README.md#unreal-picture). This file is the phase log for the machine that checked each step.

ioquake3 stays the simulation. The picture is a separate process. Do not put Unreal headers in the GPL tree.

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

Done. The exit was a walk through `q3dm2` whose picture matched the BSP, including door `*1`. `q3dm1` cannot show that door.

`renderer_unreal.dll` is a normal refexport (`cl_renderer unreal`). ioquake3 keeps the simulation. Each frame it sends the camera, the world mesh, one inline model, and one player family to `127.0.0.1:27971`. The C checker is `ue_spike_view`. The UE project is `misc/ue_spike/Ioq3Spike`. Run only one listener. They share the port.

The listener draws the picture. Two listeners exist and they use the same port, so run only one:

- `ue_spike_view`, the C checker. This is what was built and run.
- `misc/ue_spike/Ioq3Spike`, the UE 5.9 project. `ASpikeReceiver` listens, builds a procedural mesh per name, and drives a camera.

### What the spike publishes

Protocol version 1, little-endian, scale 2.54 (one Quake unit is one inch). Each packet is `uint32 byteCount` plus a payload. Payload types are hello (1), mesh (2), and frame (3), from ioquake3 to the picture. Input (4) comes back the other way: a key, a mouse delta, or a character. Image (5) is one RGBA picture, and quads (6) are that frame's 2D stretch pics. Caps are 128 entities and 32 lights. Definitions are in `code/renderer_unreal/ue_proto.h`. `ue_spawn 1` launches the picture. `ue_editor` and `ue_project` override the editor exe and the `.uproject` when they are not found from the registry and the repo layout.

Meshes come from BSP draw surfaces. Indexes are local to each surface. Nodraw and flares are skipped. Patches are tessellated at level 4. Inline brush vertices stay in the space the file stored them in. The entity origin and axis are the same transform Quake applies. The world model `*0` is drawn at the identity and is not sent again as an entity.

The UE receiver converts a point `(x, y, z)` to `(x, -y, z) * 2.54`. After that vertex Y flip, an identity Quake axis stays an identity Unreal axis. Camera forward and up use the same Y flip, and horizontal field of view is `fov_x`. Both windings are emitted so the Y flip does not hide a side.

Player meshes are MD3 frame 0 on the convert path, not a skeleton. The spike latches the first `models/players/<name>/` family and accepts `lower`, `upper`, and `head` for that family. Tags are still lerped inside the renderer. A live `q3dm2` run sent Uriel `lower.md3` (261 verts) and `upper.md3` (265 verts). The default head model is Sarge, a different family, so the head was not sent.

World, door, and player meshes are still flat colors, drawn as emissive so the halls stay visible with auto exposure off. There are no lightmaps. Dynamic lights in the frame packet are unshadowed point lights on that color. 2D pictures are separate: shader scripts and TGA, PNG, and JPEG files become image packets, and the stretch pics drawn after the 3D scene become a quad packet. The Unreal HUD draws those quads with alpha. A fullscreen RoQ uses the same image packet, with a handle at or above 3000, and one quad. The C viewer ignores image and quad packets.

### Maps

Retail `q3dm1` has no inline brush models, so it cannot show a moving door. Its world still loads: 18736 verts, 16619 triangles. A downward view from the bounds center lit 333611 of 518400 pixels.

`q3dm2` is the smallest stock map with a `func_door`. Door `*1` is 24 verts and 12 triangles. Drawing it alone, then shifting the origin up by 64, changed 56979 framebuffer bytes and left 45312 door pixels in view.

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

Done. The exit was a client on the dedicated server, playing `q3dm1` with the old HUD.

On Windows the renderer launches the Unreal picture once, hides the SDL window, and sends mouse and keys from that window back. Closing the picture stays closed. The view weapon is drawn in front of the world. Retail hand files have tags and no triangles, so the fist is absent. The local body stays hidden. The 3D status-bar head is not drawn. HUD images are the old TGA, PNG, and JPEG stretch pics. Dynamic lights are unshadowed point lights. A fullscreen RoQ is uploaded. A cinematic on a map surface still waits.

`build-spike\Release\ioq3ded.exe` is the dedicated server. A checked run served `q3dm1` on `127.0.0.1:27960`, and the client joined with `+connect 127.0.0.1`. The picture showed that map, the rocket launcher, and the old HUD.

One window: run ioquake3 and leave `ue_spike_view` closed. Click the Ioq3Spike window and walk with WASD and the mouse. Auto exposure is off. The startup map is `/Engine/Maps/Entry`. World, door, and player materials are emissive. A checked `q3dm2` run showed the gothic halls, and walking in that window moved the camera.

## Phase 2

The BSP half is done. The `.map` half is parked. `pak0` has no Radiant files, and q3map2 was not run.

`build-spike\Release\ue_porter.exe` reads a pk3 and writes the BSP-only map list. A checked run of the Steam `pak0.pk3` found 31 maps, no `.map` files, and no load failures. The report is `misc/ue_porter/retail-bsp-only.txt`.

```
build-spike\Release\ue_porter.exe "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" misc\ue_porter\retail-bsp-only.txt
```

`ue_porter export` writes one BSP as glTF and a shader manifest. Families and the first texture path come from `scripts/*.shader`. The same command now also writes the phase 3 albedo next to the glTF. Those pictures are not committed. The checked `q3dm2` file matched the live picture: world 27826 verts, inline `*1` and `*2` 24 verts each. The same manifest lists the entity lump: worldspawn message House of Pain, 79 lights, 27 misc_model props, and doors `*1` and `*2`. Origins stay out of the vertices. Fog brushes are listed the same way. `q3dm2` has none. A checked `q3dm4` recorded `textures/sfx/xdensegreyfog` on 197 surfaces, and `q3dm9` recorded six fogs whose surface counts match the BSP. The same export writes `model` and `model2` MD3s found in `pak0.pk3` through `pak8.pk3`. `q3dm2` lists 10 missing mapobject meshes. `q3dm0` wrote `fembotbig.gltf` and `xray.gltf`. Origins stay out of those meshes. `ue_porter batch` repeats that export for every BSP in the pak and writes a failure report. A checked run of the Steam `pak0.pk3` exported 31 maps with 0 failures. The report is `misc/ue_porter/retail-bsp-export.txt`. The glTF files stay out of the repo. Those meshes are retail geometry and were written under `%TEMP%\ioq3-spike\porter`, not into the repo.

```
build-spike\Release\ue_porter.exe export "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" maps/q3dm2.bsp %TEMP%\ioq3-spike\porter
build-spike\Release\ue_porter.exe batch "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" %TEMP%\ioq3-spike\porter\batch misc\ue_porter\retail-bsp-export.txt
```

`ue_porter md3` writes one MD3 as morph targets plus tag sockets. Frame 0 is the imported pose. A checked sarge `lower.md3` was 363 verts and 191 frames. When the MD3 has more than one frame, the glTF also has one joint named `md3` with every vertex weighted to it. UE 5.9 keeps those morph targets only on a skeletal mesh. The manifest names each skin surface as a glTF primitive slot. `lower_default.skin` puts `l_legs` on slot 0. Tag names that are not surfaces have no slot. The files stay under `%TEMP%\ioq3-spike\porter`.

`misc/ue_porter/import_gltf.py` imports that glTF with `UnrealEditor-Cmd -ExecutePythonScript`. The path is the `IOQ3_PORTER_GLTF` environment variable. Nanite stays off on every mesh. Enabling it replaces LOD 0 with a reduced fallback, and that fallback is what the picture draws when `r.Nanite` is 0. The import checks that the saved triangle count is still the solid count. `IOQ3_PORTER_MESH_ONLY=1` replaces the meshes and leaves the picture level in place. Inline models are movable actors and the world stays static. A glTF that has morph targets imports as a skeletal mesh and stays non-Nanite. Scale stays 1. A checked sarge `lower.md3` import wrote `/Game/Porter/lower_picture`: 336 tris, 190 morph targets, and frame 0 as the base pose. The imported level stores the BSP checksum as metadata tag `ioq3.bsp_crc`. Retail assets under `Content/Porter` are gitignored. The startup map is still `/Engine/Maps/Entry`.

```
build-spike\Release\ue_porter.exe md3 "D:\SteamLibrary\steamapps\common\Quake 3 Arena\baseq3\pak0.pk3" models/players/sarge/lower.md3 %TEMP%\ioq3-spike\porter
```

Not done: brush faces, q3map2 patch tessellation, and the buried-face filter.

## Phase 3

Started. Albedo, blend modes, and a sky dome are on `q3dm2`. One fog volume is on `q3dm4`. The look exit is not met.

Each texture is one material. The first map image is copied beside the glTF as base color and emissive. A `.tga` is written as PNG, and a shader path that ends in `.tga` is also tried as `.jpg`. A translucent shader imports as alpha blend. An additive shader adds that albedo. Sky triangles are omitted, and a sphere around the world uses the first sky image. A checked import wrote `/Game/Porter/q3dm2_picture` and stored BSP checksum `5dcae1f4`. It assigned 94 albedo images across 94 material slots. Nanite stays off, so the opaque world keeps its solid count: `q3dm2` `model0` is 20877 tris and `model0_2` is 2318, `q3dm4` `model0` is 22087, `q3dm6` `model0` is 26709, and `q3dm1` `model0` is 13689. Those levels are local retail data and are not in git. `model0_blend` on the checked `q3dm2` import stays a normal mesh, 2674 solid tris, with 7 translucent slots and 5 additive slots. The sky dome is a static mesh, 740 solid tris, textured with `textures/skies/bluedimclouds`, and the picture scrolls it. A fog brush is still imported as a translucent box. The picture hides that box and fades the view by distance while the camera is inside it. A checked `q3dm4` import wrote `/Game/Porter/q3dm4_picture` with checksum `5b588973` and one volume for `textures/sfx/xdensegreyfog`.

The picture also scrolls liquid, slime, and water, runs lava turb and the lava vertex wave, lays `firegorre` under the energy sheets, waves banners, crossfades the torch frames, cycles the computer-screen letters, and pulses `x_conduit`. A `q3dm6` session logged `conduit 1`. Niagara puffs are loaded and were drawn in a bot match: `q3dm1` logged a plasma puff in the door hall, and `q3dm6` logged a shell with six Niagara stand-ins. Closing the picture window quits ioquake3. The console accepts `/` and `-`.

Lumen is off. The `q3dm1` door hall is close to the OpenGL 2 still on the floor and the columns. The ceiling is still about twice as bright, and that match is parked. The `q3dm6` lava-arch eye is inside a visual face, so that pair is not matched. Lamp flares (`slamp3`, `gratelamp_flare`) are still the baked quads and do not face the camera. Blend surfaces are not lightmap-lit. The player in a match is still the live colored mesh. The look exit is not met.

## Phase 4, 5, 6, 7, and 8

Not started. Phase 4 is the rest of the retail set in the picture. Phase 5 is a skeletal remaster, and it is the player and view-weapon half of phase 7. Phase 6 is Team Arena. Phase 7 keeps the structural BSP shell so movement and shots stay exact, and remakes ornaments, effects, surfaces, players, and weapons. The new art is inspired by the retail map and is not a copy of it. Phase 8 packages the two programs and those materials. On first launch the picture builds the shell from the player's Steam `pak0` and does not ship that mesh. The rules are in `rebuild.md`.
