/*
===========================================================================
Read a Quake III BSP or MD3 into the spike mesh struct.

BSP draw indexes are local to each surface. Patches are tessellated at a
fixed level so the picture is stable from frame to frame. Inline brush
vertices stay in the space the file stored them in. The entity origin sent
later is the same offset the Quake renderer adds.
===========================================================================
*/
#ifndef UE_MESH_H
#define UE_MESH_H

#include "ue_proto.h"

#define UE_PATCH_LEVEL	4

typedef struct ueMd3Tag_s {
	char	name[UE_NAME_MAX];
	float	origin[3];
	float	axis[9];
} ueMd3Tag_t;

typedef struct ueMd3Pose_s {
	int		numFrames;
	int		numTags;
	ueMd3Tag_t	*tags;		/* frame-major, numTags each */
	float		mins[3];
	float		maxs[3];
} ueMd3Pose_t;

typedef struct ueSection_s {
	char	shader[64];
	int	firstIndex;
	int	numIndices;
} ueSection_t;

/* err receives a short reason on failure. */
int UE_LoadBspMeshes( const unsigned char *data, int size, ueMesh_t *world, ueMesh_t *door, char *doorName, int doorNameLen, char **entityString, char *err, int errLen );

/* modelIndex is the BSP inline model. sections may be NULL. */
int UE_CountBspModels( const unsigned char *data, int size, int *numModels, char *err, int errLen );
int UE_LoadBspModel( const unsigned char *data, int size, int modelIndex, ueMesh_t *mesh, ueSection_t *sections, int maxSections, int *numSections, char *err, int errLen );

/* NUL-terminated copy of the entity lump. Caller frees *text. */
int UE_CopyBspEntities( const unsigned char *data, int size, char **text, char *err, int errLen );

int UE_LoadMd3( const unsigned char *data, int size, const char *name, ueMesh_t *mesh, ueMd3Pose_t *pose, char *err, int errLen );

typedef struct ueMd3Surf_s {
	char	name[64];
	char	shader[64];
	int	firstVert;
	int	numVerts;
	int	firstIndex;
	int	numIndices;
} ueMd3Surf_t;

/* Frame 0 is the mesh. xyz and normals are Quake units, frame-major.
   frameNames is numFrames entries of 16 bytes. Caller frees the three buffers. */
int UE_LoadMd3Morph( const unsigned char *data, int size, const char *name, ueMesh_t *mesh, ueMd3Pose_t *pose, float **xyz, float **normals, char **frameNames, ueMd3Surf_t *surfs, int maxSurfs, int *numSurfs, char *err, int errLen );

void UE_FreePose( ueMd3Pose_t *pose );

/* 1 for models/players/sarge lower, upper, and head. Other players stay out. */
int UE_AcceptPlayerModel( const char *name );
void UE_ResetPlayerFilter( void );

/* 1 for a weapon, a muzzle flash, an impact model, a projectile, or a
   pickup under models/powerups/ (shards, armor, health, ammo, powerups). */
int UE_AcceptWeaponModel( const char *name );

#endif
