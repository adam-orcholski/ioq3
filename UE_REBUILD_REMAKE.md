# From-scratch remake models

Date: 17 December 2026.

This document is the art brief for meshes the project models itself. The idea is in [UE_REBUILD_PLAN.md](UE_REBUILD_PLAN.md). The phase log is in [UE_REBUILD_IMPL.md](UE_REBUILD_IMPL.md). Install and run the picture from [README.md](README.md#unreal-picture).

Sarge is the first player. The other families repeat this brief after his pose check passes.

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

## Sarge

The mesh is new work: a new sculpt, new textures, a new rig, and new clips. The costume reads as the marine at arena distance: black beret, mustache, vest, boots, and a compact build. A cleaned export of the retail MD3 stays on the player's Steam disk. Phase 7 in the plan draws that line: a from-scratch model can ship, and MD3 frames exported from `pak0` stay id's animation.

### Gameplay

Gameplay stays in ioquake3. The player hit box stays the stock box, so movement, jumps, and shots are unchanged. The picture adds no collision body for the mesh.

| State | Hit box |
| --- | --- |
| Standing | mins (−15, −15, −24), maxs (15, 15, 32). 30 × 30 × 56 units, about 76 × 76 × 142 cm. `PLAYER_WIDTH` is 15, `MINS_Z` is −24, `DEFAULT_HEIGHT` is 32. Eyes sit at `DEFAULT_VIEWHEIGHT` (26). |
| Crouch | Top at `CROUCH_HEIGHT` (16). Eyes at `CROUCH_VIEWHEIGHT` (12). |
| Dead | Top at `DEAD_HEIGHT` (−8). Eyes at `DEAD_VIEWHEIGHT` (−16). |

The visible mesh may be bigger or smaller than that box, the same way stock Quake III models already are. Shoulders, the head, the gun, and the feet are visual. A shot hits the box. The mesh can extend past the box or sit inside it.

The mesh is placed at the Quake origin `cgame` already submits. Scale stays 2.54.

### Already fixed

| Constraint | Value |
| --- | --- |
| Scale | 2.54. One Quake unit is one inch. |
| Origin | The Quake player origin. The mesh is placed there. Its bounds are independent of the hit box. |
| Skins | Material slots on one mesh: `default`, `red`, `blue`. Team color is a mask. The mesh stays one. |
| Gun | Sits on the `tag_weapon` origin `cgame` already submits. |
| Motion | The client sends a frame index and `backlerp`. Unreal blends those two frames. |

`pak0`, the MD3, and the retail skin images stay out of the mesh. Clip timing comes from the frame counts and speeds in `animation.cfg`, played as new motion on the new rig.

The live picture still draws retail MD3 frame 0 for `lower`, `upper`, and `head`. The spike latches the first `models/players/<name>/` family. A new mesh appears in a match after that path plays the skeleton. Until then the check is the asset placed at the Quake origin in Ioq3Spike. The mesh may extend past the hit box or sit inside it.

### Open choices

1. **Likeness.** Arena-distance read (beret, mustache, vest, boots, same bulk), or a new soldier who only fills the same role.
2. **First skins.** `default` only, or `default` plus `red` and `blue` on a team-color mask.
3. **Assembly.** One skeletal mesh with sockets `tag_weapon`, `tag_head`, and `tag_torso`, or three parts named `head`, `upper`, and `lower` so they match the slots the spike already accepts.
4. **First milestone.** A stand pose at the Quake origin, or that pose plus the clip set in `animNumber_t` (`code/game/bg_public.h`).

Recommended first pass: the arena-distance marine, all three skins, one mesh with those sockets, and the stand pose. Clips come after that pose is accepted. First-person arms stay with the view-weapon pass.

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

### First asset

A game-ready glTF for UE 5.9:

- Clean topology and UVs.
- A skeleton whose pelvis is at the Quake origin.
- Weights.
- Sockets `tag_weapon`, `tag_head`, and `tag_torso`.
- PBR textures: albedo, normal, roughness, and a team-color mask.
- The stand pose at the Quake origin. The mesh may extend past the hit box or sit inside it.

A generated GLB from a turnaround is the sculpt. Retopology, the rig, the sockets, and the clips follow. A person checks that the gun meets the hand. The hit box in ioquake3 stays the stock box.

Powerup reads (invisibility, quad, battle suit, regen) stay overlay materials on that instance. They land on the accepted mesh. The phase 5 exit is still: lower, upper, and head are a skeleton, the hit box in ioquake3 is unchanged, the mesh may be larger or smaller than that box, and the poses match `animation.cfg`.
