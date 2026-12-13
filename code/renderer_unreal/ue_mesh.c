#include "ue_mesh.h"

#include "../qcommon/q_shared.h"
#include "../qcommon/qfiles.h"
#include "../qcommon/surfaceflags.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void UE_SetErr( char *err, int errLen, const char *text ) {
	if ( err && errLen > 0 ) {
		Q_strncpyz( err, text, errLen );
	}
}

static void UE_ClearMesh( ueMesh_t *mesh, const char *name ) {
	memset( mesh, 0, sizeof( *mesh ) );
	Q_strncpyz( mesh->name, name, sizeof( mesh->name ) );
	mesh->mins[0] = mesh->mins[1] = mesh->mins[2] = 1e30f;
	mesh->maxs[0] = mesh->maxs[1] = mesh->maxs[2] = -1e30f;
}

static int UE_AddVert( ueMesh_t *mesh, const ueVertex_t *v ) {
	if ( mesh->numVerts % 1024 == 0 ) {
		int cap = mesh->numVerts + 1024;
		ueVertex_t *grown = (ueVertex_t *)realloc( mesh->verts, (size_t)cap * sizeof( ueVertex_t ) );
		if ( !grown ) {
			return 0;
		}
		mesh->verts = grown;
	}
	mesh->verts[mesh->numVerts++] = *v;
	return 1;
}

static int UE_AddIndex( ueMesh_t *mesh, unsigned index ) {
	if ( mesh->numIndices % 1024 == 0 ) {
		int cap = mesh->numIndices + 1024;
		unsigned *grown = (unsigned *)realloc( mesh->indices, (size_t)cap * sizeof( unsigned ) );
		if ( !grown ) {
			return 0;
		}
		mesh->indices = grown;
	}
	mesh->indices[mesh->numIndices++] = index;
	return 1;
}

static void UE_Bound( ueMesh_t *mesh, const float *xyz ) {
	int i;
	for ( i = 0; i < 3; i++ ) {
		if ( xyz[i] < mesh->mins[i] ) {
			mesh->mins[i] = xyz[i];
		}
		if ( xyz[i] > mesh->maxs[i] ) {
			mesh->maxs[i] = xyz[i];
		}
	}
}

static void UE_Lerp3( const float *a, const float *b, const float *c, float t, float *o ) {
	float k0 = ( 1.0f - t ) * ( 1.0f - t );
	float k1 = 2.0f * ( 1.0f - t ) * t;
	float k2 = t * t;
	o[0] = k0 * a[0] + k1 * b[0] + k2 * c[0];
	o[1] = k0 * a[1] + k1 * b[1] + k2 * c[1];
	o[2] = k0 * a[2] + k1 * b[2] + k2 * c[2];
}

static void UE_Lerp2( const float *a, const float *b, const float *c, float t, float *o ) {
	float k0 = ( 1.0f - t ) * ( 1.0f - t );
	float k1 = 2.0f * ( 1.0f - t ) * t;
	float k2 = t * t;
	o[0] = k0 * a[0] + k1 * b[0] + k2 * c[0];
	o[1] = k0 * a[1] + k1 * b[1] + k2 * c[1];
}

static int UE_EmitPatch( ueMesh_t *mesh, const drawVert_t *ctrl, int width, int height ) {
	int patchesX, patchesY, px, py, s, t;
	const int level = UE_PATCH_LEVEL;
	const int dim = level + 1;

	if ( width < 3 || height < 3 || ( width & 1 ) == 0 || ( height & 1 ) == 0 ) {
		return 1;
	}
	patchesX = ( width - 1 ) / 2;
	patchesY = ( height - 1 ) / 2;
	for ( py = 0; py < patchesY; py++ ) {
		for ( px = 0; px < patchesX; px++ ) {
			ueVertex_t grid[5 * 5];
			int base;
			int row0 = ( py * 2 ) * width + ( px * 2 );

			if ( dim > 5 ) {
				return 0;
			}
			for ( t = 0; t < dim; t++ ) {
				float vt = (float)t / (float)level;
				ueVertex_t col[3];
				int i;
				/* width is s, height is t. Interpolate each column first. */
				for ( i = 0; i < 3; i++ ) {
					const drawVert_t *c0 = &ctrl[row0 + 0 * width + i];
					const drawVert_t *c1 = &ctrl[row0 + 1 * width + i];
					const drawVert_t *c2 = &ctrl[row0 + 2 * width + i];
					UE_Lerp3( c0->xyz, c1->xyz, c2->xyz, vt, col[i].xyz );
					UE_Lerp3( c0->normal, c1->normal, c2->normal, vt, col[i].normal );
					UE_Lerp2( c0->st, c1->st, c2->st, vt, col[i].st );
				}
				for ( s = 0; s < dim; s++ ) {
					float us = (float)s / (float)level;
					ueVertex_t *dst = &grid[t * dim + s];
					UE_Lerp3( col[0].xyz, col[1].xyz, col[2].xyz, us, dst->xyz );
					UE_Lerp3( col[0].normal, col[1].normal, col[2].normal, us, dst->normal );
					UE_Lerp2( col[0].st, col[1].st, col[2].st, us, dst->st );
				}
			}
			base = mesh->numVerts;
			for ( t = 0; t < dim * dim; t++ ) {
				if ( !UE_AddVert( mesh, &grid[t] ) ) {
					return 0;
				}
				UE_Bound( mesh, grid[t].xyz );
			}
			for ( t = 0; t < level; t++ ) {
				for ( s = 0; s < level; s++ ) {
					unsigned i0 = (unsigned)( base + t * dim + s );
					unsigned i1 = i0 + 1;
					unsigned i2 = i0 + (unsigned)dim;
					unsigned i3 = i2 + 1;
					if ( !UE_AddIndex( mesh, i0 ) || !UE_AddIndex( mesh, i2 ) || !UE_AddIndex( mesh, i1 ) ) {
						return 0;
					}
					if ( !UE_AddIndex( mesh, i1 ) || !UE_AddIndex( mesh, i2 ) || !UE_AddIndex( mesh, i3 ) ) {
						return 0;
					}
				}
			}
		}
	}
	return 1;
}

static int UE_EmitIndexed( ueMesh_t *mesh, const drawVert_t *verts, int numVerts, const int *indexes, int numIndexes ) {
	int base = mesh->numVerts;
	int i;

	for ( i = 0; i < numVerts; i++ ) {
		ueVertex_t v;
		VectorCopy( verts[i].xyz, v.xyz );
		VectorCopy( verts[i].normal, v.normal );
		v.st[0] = verts[i].st[0];
		v.st[1] = verts[i].st[1];
		if ( !UE_AddVert( mesh, &v ) ) {
			return 0;
		}
		UE_Bound( mesh, v.xyz );
	}
	for ( i = 0; i + 2 < numIndexes; i += 3 ) {
		int a = indexes[i];
		int b = indexes[i + 1];
		int c = indexes[i + 2];
		if ( a < 0 || b < 0 || c < 0 || a >= numVerts || b >= numVerts || c >= numVerts ) {
			continue;
		}
		if ( !UE_AddIndex( mesh, (unsigned)( base + a ) ) ||
		     !UE_AddIndex( mesh, (unsigned)( base + b ) ) ||
		     !UE_AddIndex( mesh, (unsigned)( base + c ) ) ) {
			return 0;
		}
	}
	return 1;
}

static const void *UE_Lump( const unsigned char *data, int size, lump_t lump, int elem, int *count, char *err, int errLen ) {
	int ofs = LittleLong( lump.fileofs );
	int len = LittleLong( lump.filelen );
	if ( ofs < 0 || len < 0 || ofs > size || len > size - ofs ) {
		UE_SetErr( err, errLen, "BSP lump is out of range" );
		return NULL;
	}
	if ( elem > 0 && ( len % elem ) != 0 ) {
		UE_SetErr( err, errLen, "BSP lump size is not a multiple of its element" );
		return NULL;
	}
	*count = elem > 0 ? len / elem : len;
	return data + ofs;
}

static void UE_FindDoorName( char *ents, char *doorName, int doorNameLen ) {
	char *p = ents;
	int inDoor = 0;
	char model[UE_NAME_MAX];

	model[0] = '\0';
	doorName[0] = '\0';
	for ( ;; ) {
		char *tok = COM_Parse( &p );
		if ( !p && !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' ) {
			inDoor = 0;
			model[0] = '\0';
			continue;
		}
		if ( tok[0] == '}' ) {
			if ( inDoor && model[0] == '*' ) {
				Q_strncpyz( doorName, model, doorNameLen );
				return;
			}
			continue;
		}
		{
			char *val = COM_Parse( &p );
			if ( !Q_stricmp( tok, "classname" ) && !Q_stricmp( val, "func_door" ) ) {
				inDoor = 1;
			}
			if ( !Q_stricmp( tok, "model" ) ) {
				Q_strncpyz( model, val, sizeof( model ) );
			}
		}
	}
}

static int UE_FillModel( ueMesh_t *mesh, const dmodel_t *models, int numModels, const dsurface_t *surfs, int numSurfs, const drawVert_t *verts, int numVerts, const int *indexes, int numIndexes, const dshader_t *shaders, int numShaders, int modelIndex ) {
	const dmodel_t *model;
	int s;
	int first, count;

	if ( modelIndex < 0 || modelIndex >= numModels ) {
		return 0;
	}
	model = &models[modelIndex];
	first = LittleLong( model->firstSurface );
	count = LittleLong( model->numSurfaces );
	for ( s = 0; s < count; s++ ) {
		const dsurface_t *ds;
		int surfIndex = first + s;
		int shaderNum, flags, type;
		int vert0, nvert, index0, nindex;
		if ( surfIndex < 0 || surfIndex >= numSurfs ) {
			continue;
		}
		ds = &surfs[surfIndex];
		shaderNum = LittleLong( ds->shaderNum );
		flags = 0;
		if ( shaderNum >= 0 && shaderNum < numShaders ) {
			flags = LittleLong( shaders[shaderNum].surfaceFlags );
		}
		if ( flags & SURF_NODRAW ) {
			continue;
		}
		type = LittleLong( ds->surfaceType );
		vert0 = LittleLong( ds->firstVert );
		nvert = LittleLong( ds->numVerts );
		index0 = LittleLong( ds->firstIndex );
		nindex = LittleLong( ds->numIndexes );
		if ( type == MST_FLARE ) {
			continue;
		}
		if ( vert0 < 0 || nvert < 0 || vert0 > numVerts || nvert > numVerts - vert0 ) {
			continue;
		}
		if ( type == MST_PATCH ) {
			int pw = LittleLong( ds->patchWidth );
			int ph = LittleLong( ds->patchHeight );
			if ( pw * ph != nvert ) {
				continue;
			}
			if ( !UE_EmitPatch( mesh, verts + vert0, pw, ph ) ) {
				return 0;
			}
		} else if ( type == MST_PLANAR || type == MST_TRIANGLE_SOUP ) {
			if ( index0 < 0 || nindex < 0 || index0 > numIndexes || nindex > numIndexes - index0 ) {
				continue;
			}
			if ( !UE_EmitIndexed( mesh, verts + vert0, nvert, indexes + index0, nindex ) ) {
				return 0;
			}
		}
	}
	if ( mesh->numVerts == 0 ) {
		mesh->mins[0] = mesh->mins[1] = mesh->mins[2] = 0;
		mesh->maxs[0] = mesh->maxs[1] = mesh->maxs[2] = 0;
	}
	return 1;
}

int UE_LoadBspMeshes( const unsigned char *data, int size, ueMesh_t *world, ueMesh_t *door, char *doorName, int doorNameLen, char **entityString, char *err, int errLen ) {
	dheader_t header;
	const dmodel_t *models;
	const dsurface_t *surfs;
	const drawVert_t *verts;
	const int *indexes;
	const dshader_t *shaders;
	const char *ents;
	int numModels, numSurfs, numVerts, numIndexes, numShaders, entLen;
	int doorIndex = 1;
	char localDoor[UE_NAME_MAX];

	UE_ClearMesh( world, "*0" );
	UE_ClearMesh( door, "*1" );
	if ( doorName && doorNameLen > 0 ) {
		doorName[0] = '\0';
	}
	if ( entityString ) {
		*entityString = NULL;
	}
	if ( size < (int)sizeof( header ) ) {
		UE_SetErr( err, errLen, "BSP is too small" );
		return 0;
	}
	memcpy( &header, data, sizeof( header ) );
	if ( LittleLong( header.ident ) != BSP_IDENT || LittleLong( header.version ) != BSP_VERSION ) {
		UE_SetErr( err, errLen, "BSP ident or version is not Quake III" );
		return 0;
	}
	models = (const dmodel_t *)UE_Lump( data, size, header.lumps[LUMP_MODELS], (int)sizeof( dmodel_t ), &numModels, err, errLen );
	surfs = (const dsurface_t *)UE_Lump( data, size, header.lumps[LUMP_SURFACES], (int)sizeof( dsurface_t ), &numSurfs, err, errLen );
	verts = (const drawVert_t *)UE_Lump( data, size, header.lumps[LUMP_DRAWVERTS], (int)sizeof( drawVert_t ), &numVerts, err, errLen );
	indexes = (const int *)UE_Lump( data, size, header.lumps[LUMP_DRAWINDEXES], (int)sizeof( int ), &numIndexes, err, errLen );
	shaders = (const dshader_t *)UE_Lump( data, size, header.lumps[LUMP_SHADERS], (int)sizeof( dshader_t ), &numShaders, err, errLen );
	ents = (const char *)UE_Lump( data, size, header.lumps[LUMP_ENTITIES], 0, &entLen, err, errLen );
	if ( !models || !surfs || !verts || !indexes || !shaders || !ents ) {
		return 0;
	}
	if ( !UE_FillModel( world, models, numModels, surfs, numSurfs, verts, numVerts, indexes, numIndexes, shaders, numShaders, 0 ) ) {
		UE_SetErr( err, errLen, "out of memory reading the world" );
		return 0;
	}
	localDoor[0] = '\0';
	doorIndex = -1;
	if ( entLen > 0 ) {
		char *copy = (char *)malloc( (size_t)entLen + 1 );
		if ( !copy ) {
			UE_SetErr( err, errLen, "out of memory copying entities" );
			return 0;
		}
		memcpy( copy, ents, (size_t)entLen );
		copy[entLen] = '\0';
		UE_FindDoorName( copy, localDoor, sizeof( localDoor ) );
		if ( entityString ) {
			*entityString = copy;
		} else {
			free( copy );
		}
	}
	if ( localDoor[0] == '*' ) {
		doorIndex = atoi( localDoor + 1 );
	}
	if ( doorIndex > 0 && doorIndex < numModels ) {
		Com_sprintf( door->name, sizeof( door->name ), "*%d", doorIndex );
		if ( !UE_FillModel( door, models, numModels, surfs, numSurfs, verts, numVerts, indexes, numIndexes, shaders, numShaders, doorIndex ) ) {
			UE_SetErr( err, errLen, "out of memory reading the door" );
			return 0;
		}
	}
	/* Retail q3dm1 has no inline models. Any other drawn *N still proves motion. */
	if ( door->numVerts == 0 ) {
		int i;
		for ( i = 1; i < numModels; i++ ) {
			UE_FreeMesh( door );
			UE_ClearMesh( door, "*1" );
			Com_sprintf( door->name, sizeof( door->name ), "*%d", i );
			if ( !UE_FillModel( door, models, numModels, surfs, numSurfs, verts, numVerts, indexes, numIndexes, shaders, numShaders, i ) ) {
				UE_SetErr( err, errLen, "out of memory reading an inline model" );
				return 0;
			}
			if ( door->numVerts > 0 ) {
				break;
			}
		}
	}
	if ( doorName ) {
		Q_strncpyz( doorName, door->name, doorNameLen );
	}
	return 1;
}

static int UE_DecodeNormal( short packed, float *n ) {
	float lat = ( ( packed >> 8 ) & 255 ) * ( 6.2831853f / 255.0f );
	float lng = ( packed & 255 ) * ( 6.2831853f / 255.0f );
	n[0] = cosf( lat ) * sinf( lng );
	n[1] = sinf( lat ) * sinf( lng );
	n[2] = cosf( lng );
	return 1;
}

int UE_LoadMd3( const unsigned char *data, int size, const char *name, ueMesh_t *mesh, ueMd3Pose_t *pose, char *err, int errLen ) {
	const md3Header_t *header;
	const md3Frame_t *frames;
	const md3Surface_t *surf;
	int numFrames, numTags, numSurfaces, i, f;
	int surfaceOfs;

	memset( pose, 0, sizeof( *pose ) );
	UE_ClearMesh( mesh, name );
	if ( size < (int)sizeof( md3Header_t ) ) {
		UE_SetErr( err, errLen, "MD3 is too small" );
		return 0;
	}
	header = (const md3Header_t *)data;
	if ( LittleLong( header->ident ) != MD3_IDENT || LittleLong( header->version ) != MD3_VERSION ) {
		UE_SetErr( err, errLen, "MD3 ident or version is wrong" );
		return 0;
	}
	numFrames = LittleLong( header->numFrames );
	numTags = LittleLong( header->numTags );
	numSurfaces = LittleLong( header->numSurfaces );
	if ( numFrames < 1 || numFrames > MD3_MAX_FRAMES || numTags < 0 || numTags > MD3_MAX_TAGS || numSurfaces < 0 || numSurfaces > MD3_MAX_SURFACES ) {
		UE_SetErr( err, errLen, "MD3 counts are out of range" );
		return 0;
	}
	frames = (const md3Frame_t *)( data + LittleLong( header->ofsFrames ) );
	if ( (const unsigned char *)frames < data || (const unsigned char *)( frames + numFrames ) > data + size ) {
		UE_SetErr( err, errLen, "MD3 frames are out of range" );
		return 0;
	}
	VectorCopy( frames[0].bounds[0], mesh->mins );
	VectorCopy( frames[0].bounds[1], mesh->maxs );
	VectorCopy( frames[0].bounds[0], pose->mins );
	VectorCopy( frames[0].bounds[1], pose->maxs );
	pose->numFrames = numFrames;
	pose->numTags = numTags;
	if ( numTags > 0 ) {
		const md3Tag_t *src = (const md3Tag_t *)( data + LittleLong( header->ofsTags ) );
		if ( (const unsigned char *)src < data || (const unsigned char *)( src + numFrames * numTags ) > data + size ) {
			UE_SetErr( err, errLen, "MD3 tags are out of range" );
			return 0;
		}
		pose->tags = (ueMd3Tag_t *)malloc( (size_t)numFrames * (size_t)numTags * sizeof( ueMd3Tag_t ) );
		if ( !pose->tags ) {
			UE_SetErr( err, errLen, "out of memory copying MD3 tags" );
			return 0;
		}
		for ( f = 0; f < numFrames; f++ ) {
			for ( i = 0; i < numTags; i++ ) {
				const md3Tag_t *tag = &src[f * numTags + i];
				ueMd3Tag_t *dst = &pose->tags[f * numTags + i];
				int a;
				Q_strncpyz( dst->name, tag->name, sizeof( dst->name ) );
				VectorCopy( tag->origin, dst->origin );
				for ( a = 0; a < 3; a++ ) {
					dst->axis[a * 3 + 0] = tag->axis[a][0];
					dst->axis[a * 3 + 1] = tag->axis[a][1];
					dst->axis[a * 3 + 2] = tag->axis[a][2];
				}
			}
		}
	}
	surfaceOfs = LittleLong( header->ofsSurfaces );
	surf = (const md3Surface_t *)( data + surfaceOfs );
	for ( i = 0; i < numSurfaces; i++ ) {
		int numVerts = LittleLong( surf->numVerts );
		int numTris = LittleLong( surf->numTriangles );
		const md3Triangle_t *tris;
		const md3St_t *sts;
		const md3XyzNormal_t *xyz;
		int v;
		int base;
		if ( (const unsigned char *)surf < data || (const unsigned char *)( surf + 1 ) > data + size ) {
			UE_SetErr( err, errLen, "MD3 surface is out of range" );
			return 0;
		}
		tris = (const md3Triangle_t *)( (const unsigned char *)surf + LittleLong( surf->ofsTriangles ) );
		sts = (const md3St_t *)( (const unsigned char *)surf + LittleLong( surf->ofsSt ) );
		xyz = (const md3XyzNormal_t *)( (const unsigned char *)surf + LittleLong( surf->ofsXyzNormals ) );
		base = mesh->numVerts;
		for ( v = 0; v < numVerts; v++ ) {
			ueVertex_t vert;
			vert.xyz[0] = (float)LittleShort( xyz[v].xyz[0] ) * MD3_XYZ_SCALE;
			vert.xyz[1] = (float)LittleShort( xyz[v].xyz[1] ) * MD3_XYZ_SCALE;
			vert.xyz[2] = (float)LittleShort( xyz[v].xyz[2] ) * MD3_XYZ_SCALE;
			vert.st[0] = sts[v].st[0];
			vert.st[1] = sts[v].st[1];
			UE_DecodeNormal( LittleShort( xyz[v].normal ), vert.normal );
			if ( !UE_AddVert( mesh, &vert ) ) {
				UE_SetErr( err, errLen, "out of memory reading MD3 vertices" );
				return 0;
			}
		}
		for ( v = 0; v < numTris; v++ ) {
			int a = LittleLong( tris[v].indexes[0] );
			int b = LittleLong( tris[v].indexes[1] );
			int c = LittleLong( tris[v].indexes[2] );
			if ( a < 0 || b < 0 || c < 0 || a >= numVerts || b >= numVerts || c >= numVerts ) {
				continue;
			}
			if ( !UE_AddIndex( mesh, (unsigned)( base + a ) ) ||
			     !UE_AddIndex( mesh, (unsigned)( base + b ) ) ||
			     !UE_AddIndex( mesh, (unsigned)( base + c ) ) ) {
				UE_SetErr( err, errLen, "out of memory reading MD3 triangles" );
				return 0;
			}
		}
		surf = (const md3Surface_t *)( (const unsigned char *)surf + LittleLong( surf->ofsEnd ) );
	}
	return 1;
}

void UE_FreePose( ueMd3Pose_t *pose ) {
	free( pose->tags );
	pose->tags = NULL;
	pose->numTags = 0;
	pose->numFrames = 0;
}

static char ue_playerRoot[64];

void UE_ResetPlayerFilter( void ) {
	ue_playerRoot[0] = '\0';
}

int UE_AcceptPlayerModel( const char *name ) {
	const char *players = "models/players/";
	const char *rest;
	const char *slash;
	char root[64];
	int rootLen;

	if ( Q_stricmpn( name, players, (int)strlen( players ) ) ) {
		return 0;
	}
	rest = name + strlen( players );
	if ( !Q_stricmpn( rest, "heads/", 6 ) ) {
		const char *head = rest + 6;
		const char *slash2 = strchr( head, '/' );
		if ( !slash2 ) {
			return 0;
		}
		rootLen = (int)( slash2 - head );
		if ( rootLen <= 0 || rootLen >= (int)sizeof( root ) ) {
			return 0;
		}
		memcpy( root, head, (size_t)rootLen );
		root[rootLen] = '\0';
		if ( !ue_playerRoot[0] ) {
			Q_strncpyz( ue_playerRoot, root, sizeof( ue_playerRoot ) );
		}
		return !Q_stricmp( root, ue_playerRoot );
	}
	slash = strchr( rest, '/' );
	if ( !slash ) {
		return 0;
	}
	rootLen = (int)( slash - rest );
	if ( rootLen <= 0 || rootLen >= (int)sizeof( root ) ) {
		return 0;
	}
	memcpy( root, rest, (size_t)rootLen );
	root[rootLen] = '\0';
	if ( !ue_playerRoot[0] ) {
		Q_strncpyz( ue_playerRoot, root, sizeof( ue_playerRoot ) );
	}
	if ( Q_stricmp( root, ue_playerRoot ) ) {
		return 0;
	}
	return !Q_stricmp( slash + 1, "lower.md3" ) || !Q_stricmp( slash + 1, "upper.md3" ) || !Q_stricmp( slash + 1, "head.md3" );
}

int UE_AcceptWeaponModel( const char *name ) {
	const char *prefix = "models/weapons2/";

	if ( !name || Q_stricmpn( name, prefix, (int)strlen( prefix ) ) ) {
		return 0;
	}
	if ( strstr( name, ".skin" ) || strstr( name, ".shader" ) ) {
		return 0;
	}
	return 1;
}
