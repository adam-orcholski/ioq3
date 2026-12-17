# From-scratch remake

Date: 17 December 2026.

This document is the art brief for the remake picture: character models, maps, weapons, pickups, ornaments, and effects. The idea is in [UE_REBUILD_PLAN.md](UE_REBUILD_PLAN.md). The phase log is in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md). Install and run the picture from [README.md](README.md#unreal-picture).

Gameplay stays in ioquake3. The picture adds no collision. A mesh may be larger or smaller than the volume the game uses, the same way stock Quake III models already are. A shot, a jump, a door, and a pickup still use the stock volumes.

- [Character models](#character-models)
- [Maps](#maps)
- [Weapons, items, and the rest](#weapons-items-and-the-rest)

## Picture mode

`ue_picture` selects which picture ioquake3 launches. Set it before the picture starts.

| Mode | Launch | What it draws |
| --- | --- | --- |
| `import` | `+set ue_picture import` | The current porter levels, `/Game/Porter/<map>_picture`, plus the meshes the client streams. This is the default. |
| `remake` | `+set ue_picture remake` | `/Game/Remake/<map>_picture` and `/Game/Remake/Models`. The imported BSP shell stays hidden. |

The client log prints `unreal picture mode import` or `unreal picture mode remake`. The picture receives `-ioq3picture=import` or `-ioq3picture=remake`.

A remake map that is not in `/Game/Remake` yet logs `remake level ... is not built` and does not show the porter shell. Players, items, and weapons keep the streamed meshes until a replacement exists.

Model paths, without the `.md3`:

- One body for a player family: `/Game/Remake/Models/players/sarge/sarge`. When that mesh exists, `lower` draws it and `upper` and `head` stay hidden.
- One part, when the family mesh is absent: `/Game/Remake/Models/players/sarge/lower`, and the same for `upper` and `head`.
- A weapon, ammo, or other model: `/Game/Remake/Models/` plus the path under `models/`. `models/weapons2/rocketl/rocketl.md3` is `/Game/Remake/Models/weapons2/rocketl/rocketl`.

The object name matches the asset name. A static mesh or a skeletal mesh both load. Gameplay stays on the stock hit box either way.

## Character models

A player mesh is new work: a new sculpt, new textures, a new rig, and new clips. A cleaned export of the retail MD3 stays on the player's Steam disk. Phase 7 in the plan draws that line: a from-scratch model can ship, and MD3 frames exported from `pak0` stay id's animation.

Sarge is the first family. The other 24 repeat this chapter after his pose check passes.

### Gameplay

The player hit box stays the stock box, so movement, jumps, and shots are unchanged.

| State | Hit box |
| --- | --- |
| Standing | mins (−15, −15, −24), maxs (15, 15, 32). 30 × 30 × 56 units, about 76 × 76 × 142 cm. `PLAYER_WIDTH` is 15, `MINS_Z` is −24, `DEFAULT_HEIGHT` is 32. Eyes sit at `DEFAULT_VIEWHEIGHT` (26). |
| Crouch | Top at `CROUCH_HEIGHT` (16). Eyes at `CROUCH_VIEWHEIGHT` (12). |
| Dead | Top at `DEAD_HEIGHT` (−8). Eyes at `DEAD_VIEWHEIGHT` (−16). |

Shoulders, the head, the gun, and the feet are visual. A shot hits the box. The mesh can extend past the box or sit inside it.

### Placement

| Constraint | Value |
| --- | --- |
| Scale | 2.54. One Quake unit is one inch. |
| Origin | The Quake player origin `cgame` already submits. The mesh is placed there. Its bounds are independent of the hit box. |
| Skins | Material slots on one mesh: `default`, `red`, `blue`. Team color is a mask. The mesh stays one. Extra skins on a family are further slots, still one mesh. |
| Gun | Sits on the `tag_weapon` origin `cgame` already submits. |
| Motion | The client sends a frame index and `backlerp`. Unreal blends those two frames. |

`pak0`, the MD3, and the retail skin images stay out of the mesh. Clip timing comes from the frame counts and speeds in `animation.cfg`, played as new motion on the new rig.

The live `import` picture still draws retail MD3 frame 0 for `lower`, `upper`, and `head`. In `remake`, a mesh at the path in [Picture mode](#picture-mode) replaces that part. Until the asset exists, the streamed mesh stays.

### Paths

- One body: `/Game/Remake/Models/players/<family>/<family>`. `lower` draws it. `upper` and `head` stay hidden.
- Three parts, when that body is absent: `/Game/Remake/Models/players/<family>/lower`, and the same for `upper` and `head`.

Sockets on the one-body mesh are `tag_weapon`, `tag_head`, and `tag_torso`. The pelvis is at the Quake origin.

### Clip set

These are the names the client already uses. Each clip uses the `firstFrame`, `numFrames`, `loopFrames`, and frame rate from `animation.cfg`.

Gameplay range, through `MAX_ANIMATIONS`:

- `BOTH_DEATH1`, `BOTH_DEAD1`, `BOTH_DEATH2`, `BOTH_DEAD2`, `BOTH_DEATH3`, `BOTH_DEAD3`
- `TORSO_GESTURE`
- `TORSO_ATTACK`, `TORSO_ATTACK2`
- `TORSO_DROP`, `TORSO_RAISE`
- `TORSO_STAND`, `TORSO_STAND2`
- `LEGS_WALKCR`, `LEGS_WALK`, `LEGS_RUN`, `LEGS_BACK`, `LEGS_SWIM`
- `LEGS_JUMP`, `LEGS_LAND`, `LEGS_JUMPB`, `LEGS_LANDB`
- `LEGS_IDLE`, `LEGS_IDLECR`, `LEGS_TURN`
- `TORSO_GETFLAG`, `TORSO_GUARDBASE`, `TORSO_PATROL`, `TORSO_FOLLOWME`, `TORSO_AFFIRMATIVE`, `TORSO_NEGATIVE`

Past `MAX_ANIMATIONS`, still named in `animNumber_t`:

- `LEGS_BACKCR`, `LEGS_BACKWALK`
- `FLAG_RUN`, `FLAG_STAND`, `FLAG_STAND2RUN`

`CG_MapTorsoToWeaponFrame` in `code/cgame/cg_weapons.c` maps the third-person torso onto the view-weapon hand. `TORSO_DROP` uses the first 9 frames of that clip. `TORSO_ATTACK` and `TORSO_ATTACK2` use the first 6. The new clips keep those windows, and the grip meets `tag_weapon` on those frames.

### Powerups

Invisibility, quad, battle suit, and regen stay overlay materials on that instance. They stay obvious. The game still applies the powerup.

### Sarge

The costume reads as the marine at arena distance: black beret, mustache, vest, boots, and a compact build.

Open choices:

1. **Likeness.** Arena-distance read (beret, mustache, vest, boots, same bulk), or a new soldier who only fills the same role.
2. **First skins.** `default` only, or `default` plus `red` and `blue` on a team-color mask.
3. **Assembly.** One skeletal mesh with the three sockets, or three parts named `head`, `upper`, and `lower`.
4. **First milestone.** A stand pose at the Quake origin, or that pose plus the clip set.

Recommended first pass: the arena-distance marine, all three skins, one mesh with those sockets, and the stand pose. Clips come after that pose is accepted. First-person arms stay with the view-weapon pass.

The first asset is a game-ready glTF for UE 5.9: clean topology and UVs, a skeleton, weights, the three sockets, and PBR textures (albedo, normal, roughness, team-color mask). The stand pose is at the Quake origin. The mesh may extend past the hit box or sit inside it.

A generated GLB from a turnaround is the sculpt. Retopology, the rig, the sockets, and the clips follow. A person checks that the gun meets the hand.

### The other families

Each family uses this chapter: the same hit box, the same clips, the same sockets, and its own costume read. Visor stays a visor. The path is `/Game/Remake/Models/players/<family>/`. The phase 5 exit for each family is the Sarge exit: a skeleton, the hit box in ioquake3 unchanged, the mesh allowed to be larger or smaller than that box, and the poses matching `animation.cfg`.

## Maps

A remake map is the same rooms, drawn with modern Unreal. The `.bsp` stays the clip. Doors, lifts, teleporters, and triggers keep using that BSP. The layout stays. A free redesign of the rooms is a new game.

### Gameplay geometry

The picture level has no collision. Players, rail slugs, and rockets hit the BSP. Doorways, ledges, jumps, and sightlines stay where the BSP puts them. A thicker wall, a trim piece in a sightline, or a moved doorway makes a shot look early or late.

The drawn shell follows those faces. It may add triangles so the rooms stop reading as boxes: bevels, ribs, cracked edges, skull relief, worn stone, mesh detail. Nanite holds that density. Those triangles sit on the face. They stay within a couple of Quake units of the BSP draw surface, about 5 cm at scale 2.54, anywhere a player walks or shoots. Caulk, nodraw, clip, hint, areaportal, and trigger brushes are not redrawn.

### Theme

The retail maps are neo-gothic horror: bone, iron, stained stone, skulls, flesh worked like architecture, the Beksiński sense of a building that grew. The remake keeps that theme and pushes it. Color, motif, and the skulls stay. A cleaner, brighter, or generic restyle is a different game.

Textures are painted for this project from that idea. A copy or an upscale of a `pak0` image stays out of the repo and out of the download.

### Motion that used to be a texture

Stock shaders fake motion with `animMap`, `tcMod`, and `rgbGen wave`. Fire is a flipbook on a flat face. Liquid is a scrolling image. A banner is a waving card.

The remake replaces the card with the Unreal feature that matches the motion. The effect stays on the same face. It does not become a new blocker.

| Stock surface | Remake |
| --- | --- |
| Fire, torches, lava flicker | Niagara fire, embers, and a real light. The face is the hearth, not the flame card. |
| Liquids, slime, water | A translucent material, a small wave, and depth. The surface stays at the BSP plane a player can fall through or walk on. |
| Energy sheets, conduits, teleporters | Emissive materials and Niagara, still on the old opening. |
| Banners, flags, cloth | A cloth mesh with motion, on the same hang. |
| Sky | A sky and atmosphere, with the old cloud read pushed further. |

### The level

| Mode | Level |
| --- | --- |
| `import` | `/Game/Porter/<map>_picture`, built from the player's `pak0`. Lightmap color. Lumen off. |
| `remake` | `/Game/Remake/<map>_picture`. Nanite detail, Lumen, Niagara, and materials. |

`q3dm1` in remake mode looks for `/Game/Remake/q3dm1_picture`. That level is not built. A missing level logs `remake level ... is not built` and leaves the porter shell hidden.

The remake level brings its own materials and dressing lights. It does not need the porter `sky_light` actor. Gameplay lights stay the ones the client sends: muzzle flashes, rockets, and BFG trails, unshadowed and additive, at the Quake radius. Lumen and the new fire lights must not hide those reads.

### Ornaments

Ornaments are statues, skulls, torches, banners, lamp flares, and the other props. A prop that arrives as an MD3 uses the [model path](#weapons-items-and-the-rest). A prop baked into the BSP is part of the remake level, at the same place in the rooms, rebuilt with the same theme and more mesh detail. The new prop can be a different shape. It must not become cover, a step, or a blocker the BSP does not already have.

### What can be committed

Project-owned materials, Niagara systems, and ornament meshes can be committed. The retail room shell stays out of git. Phase 8 builds that shell on the player's machine from their `pak0`.

An original layout this project designs can be shipped. A room-for-room recreation of `q3dm1` or `q3dm6`, even with new textures, is still id's map and stays out of a public download.

### Check

Play a match on the stock `.bsp`. Doors, jumps, teleporters, and shot endpoints match. The BSP overlay lists no silhouette break on a walk from each spawn. The rooms read as the same neo-gothic horror, no longer as flat BSP with a scrolling texture. One showcase map meets that check. The next map waits on it.

## Weapons, items, and the rest

These meshes are new work on the origins `cgame` already submits. The game keeps the stock weapon, projectile, and pickup behavior. A larger rocket mesh still hits with the stock rocket volume.

A model under `models/` maps to `/Game/Remake/Models/` plus that path, without `.md3`. `models/weapons2/rocketl/rocketl.md3` is `/Game/Remake/Models/weapons2/rocketl/rocketl`. The object name matches the asset name. A static mesh or a skeletal mesh both load. Until that asset exists, the streamed mesh stays.

### Weapons

The world gun and the view gun are both new meshes. The view gun stays a foreground primitive: clamped depth, drawn with the first-person pass, no extra world offset. `RF_THIRD_PERSON` hides the body in the eye view and still draws it in a mirror.

`CG_MapTorsoToWeaponFrame` keeps the hand on the torso attack, raise, and drop windows from the character chapter. The grip meets the hand on those frames. A barrel or other extra surface the client sends is its own model path.

Gauntlet, machinegun, shotgun, grenade launcher, rocket launcher, lightning gun, railgun, plasma gun, and BFG each get a world mesh and a view mesh. The view weapon is the one in front of the camera. Build that pair before the floor guns.

### Pickups

Health, armor, ammo boxes, weapons on the floor, powerups, holdables, and flags use the same path rule. They sit on the entity origin for that frame, including the spin and bob `cgame` already applies. They are not cover. Team and powerup color stay readable: red and blue flags, the quad glow, the regen cross.

### Ornaments

`models/mapobjects/` uses the same path rule. Brush-baked props are part of the [map](#ornaments), not a second mesh on top of the shell.

### Effects

Rail core, lightning, plasma, smoke, blood, shells, sprites, and wall marks keep the origin, old origin, radius, rotation, color, and kind the client already sent. The picture does not resimulate them. A new look is a material or a Niagara system keyed by that kind. Both picture modes still draw the current effects until that set is hooked to the kind. Marks are a deferred decal on the visible mesh.

### What this pass leaves alone

The HUD, menu, console, and RoQ cinematics stay the 2D replay. Crosshair and damage blobs stay in that pass. The 3D status-bar head stays undrawn.

### Check

The view gun stays in front of the world and meets the hand. A pickup reads on its pad. A shot that missed a prop in stock Quake still misses. Powerups stay obvious on the player from the character chapter.
