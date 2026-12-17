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
	int at = mesh->numVerts;
	if ( at % 1024 == 0 ) {
		int cap = at + 1024;
		ueVertex_t *grown = (ueVertex_t *)realloc( mesh->verts, (size_t)cap * sizeof( ueVertex_t ) );
		float *st = (float *)realloc( mesh->lightSt, (size_t)cap * 2 * sizeof( float ) );
		int *page = (int *)realloc( mesh->lightPage, (size_t)cap * sizeof( int ) );
		unsigned char *color = (unsigned char *)realloc( mesh->color, (size_t)cap * 4 );
		if ( !grown || !st || !page || !color ) {
			if ( grown ) {
				mesh->verts = grown;
			}
			if ( st ) {
				mesh->lightSt = st;
			}
			if ( page ) {
				mesh->lightPage = page;
			}
			if ( color ) {
				mesh->color = color;
			}
			return 0;
		}
		mesh->verts = grown;
		mesh->lightSt = st;
		mesh->lightPage = page;
		mesh->color = color;
	}
	if ( !mesh->lightSt || !mesh->lightPage || !mesh->color ) {
		return 0;
	}
	mesh->lightPage[at] = -1;
	mesh->lightSt[at * 2] = 0.0f;
	mesh->lightSt[at * 2 + 1] = 0.0f;
	mesh->color[at * 4 + 0] = 255;
	mesh->color[at * 4 + 1] = 255;
	mesh->color[at * 4 + 2] = 255;
	mesh->color[at * 4 + 3] = 255;
	mesh->verts[at] = *v;
	mesh->numVerts = at + 1;
	return 1;
}

static void UE_WriteLight( ueMesh_t *mesh, float s, float t, int page ) {
	int at = mesh->numVerts - 1;
	if ( at < 0 || !mesh->lightSt || !mesh->lightPage ) {
		return;
	}
	mesh->lightSt[at * 2] = s;
	mesh->lightSt[at * 2 + 1] = t;
	mesh->lightPage[at] = page;
}

static void UE_WriteColor( ueMesh_t *mesh, const byte *rgba ) {
	int at = mesh->numVerts - 1;
	if ( at < 0 || !mesh->color || !rgba ) {
		return;
	}
	mesh->color[at * 4 + 0] = rgba[0];
	mesh->color[at * 4 + 1] = rgba[1];
	mesh->color[at * 4 + 2] = rgba[2];
	mesh->color[at * 4 + 3] = rgba[3];
}

static void UE_LerpByte3( const byte *a, const byte *b, const byte *c, float t, byte *o ) {
	int k;
	float k0 = ( 1.0f - t ) * ( 1.0f - t );
	float k1 = 2.0f * ( 1.0f - t ) * t;
	float k2 = t * t;
	for ( k = 0; k < 4; k++ ) {
		float v = k0 * (float)a[k] + k1 * (float)b[k] + k2 * (float)c[k];
		if ( v < 0.0f ) {
			v = 0.0f;
		}
		if ( v > 255.0f ) {
			v = 255.0f;
		}
		o[k] = (byte)( v + 0.5f );
	}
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

static int UE_EmitPatch( ueMesh_t *mesh, const drawVert_t *ctrl, int width, int height, int lightmapNum ) {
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
			float lm[5 * 5][2];
			byte colr[5 * 5][4];
			int base;
			int row0 = ( py * 2 ) * width + ( px * 2 );

			if ( dim > 5 ) {
				return 0;
			}
			for ( t = 0; t < dim; t++ ) {
				float vt = (float)t / (float)level;
				ueVertex_t col[3];
				float lmcol[3][2];
				byte bytecol[3][4];
				int i;
				/* width is s, height is t. Interpolate each column first. */
				for ( i = 0; i < 3; i++ ) {
					const drawVert_t *c0 = &ctrl[row0 + 0 * width + i];
					const drawVert_t *c1 = &ctrl[row0 + 1 * width + i];
					const drawVert_t *c2 = &ctrl[row0 + 2 * width + i];
					float a[2], b[2], c[2];
					UE_Lerp3( c0->xyz, c1->xyz, c2->xyz, vt, col[i].xyz );
					UE_Lerp3( c0->normal, c1->normal, c2->normal, vt, col[i].normal );
					UE_Lerp2( c0->st, c1->st, c2->st, vt, col[i].st );
					a[0] = LittleFloat( c0->lightmap[0] );
					a[1] = LittleFloat( c0->lightmap[1] );
					b[0] = LittleFloat( c1->lightmap[0] );
					b[1] = LittleFloat( c1->lightmap[1] );
					c[0] = LittleFloat( c2->lightmap[0] );
					c[1] = LittleFloat( c2->lightmap[1] );
					UE_Lerp2( a, b, c, vt, lmcol[i] );
					UE_LerpByte3( c0->color, c1->color, c2->color, vt, bytecol[i] );
				}
				for ( s = 0; s < dim; s++ ) {
					float us = (float)s / (float)level;
					ueVertex_t *dst = &grid[t * dim + s];
					UE_Lerp3( col[0].xyz, col[1].xyz, col[2].xyz, us, dst->xyz );
					UE_Lerp3( col[0].normal, col[1].normal, col[2].normal, us, dst->normal );
					UE_Lerp2( col[0].st, col[1].st, col[2].st, us, dst->st );
					UE_Lerp2( lmcol[0], lmcol[1], lmcol[2], us, lm[t * dim + s] );
					UE_LerpByte3( bytecol[0], bytecol[1], bytecol[2], us, colr[t * dim + s] );
				}
			}
			base = mesh->numVerts;
			for ( t = 0; t < dim * dim; t++ ) {
				if ( !UE_AddVert( mesh, &grid[t] ) ) {
					return 0;
				}
				UE_WriteLight( mesh, lm[t][0], lm[t][1], lightmapNum );
				UE_WriteColor( mesh, colr[t] );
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

static int UE_EmitIndexed( ueMesh_t *mesh, const drawVert_t *verts, int numVerts, const int *indexes, int numIndexes, int lightmapNum ) {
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
		UE_WriteLight( mesh, LittleFloat( verts[i].lightmap[0] ), LittleFloat( verts[i].lightmap[1] ), lightmapNum );
		UE_WriteColor( mesh, verts[i].color );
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
			/* COM_Parse returns one static buffer. Copy the key before the value. */
			char key[64];
			char *val;
			Q_strncpyz( key, tok, sizeof( key ) );
			val = COM_Parse( &p );
			if ( !Q_stricmp( key, "classname" ) && !Q_stricmp( val, "func_door" ) ) {
				inDoor = 1;
			}
			if ( !Q_stricmp( key, "model" ) ) {
				Q_strncpyz( model, val, sizeof( model ) );
			}
		}
	}
}

static int UE_FillModel( ueMesh_t *mesh, const dmodel_t *models, int numModels, const dsurface_t *surfs, int numSurfs, const drawVert_t *verts, int numVerts, const int *indexes, int numIndexes, const dshader_t *shaders, int numShaders, int modelIndex, ueSection_t *sections, int maxSections, int *numSections ) {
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
		{
			int indexBefore = mesh->numIndices;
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
			if ( !UE_EmitPatch( mesh, verts + vert0, pw, ph, LittleLong( ds->lightmapNum ) ) ) {
				return 0;
			}
		} else if ( type == MST_PLANAR || type == MST_TRIANGLE_SOUP ) {
			if ( index0 < 0 || nindex < 0 || index0 > numIndexes || nindex > numIndexes - index0 ) {
				continue;
			}
			if ( !UE_EmitIndexed( mesh, verts + vert0, nvert, indexes + index0, nindex, LittleLong( ds->lightmapNum ) ) ) {
				return 0;
			}
		}
		if ( sections && numSections && mesh->numIndices > indexBefore ) {
			ueSection_t *sec;
			if ( *numSections >= maxSections ) {
				return 0;
			}
			sec = &sections[*numSections];
			sec->shader[0] = '\0';
			if ( shaderNum >= 0 && shaderNum < numShaders ) {
				/* shader names are a fixed 64-byte field */
				Q_strncpyz( sec->shader, shaders[shaderNum].shader, sizeof( sec->shader ) );
			}
			sec->firstIndex = indexBefore;
			sec->numIndices = mesh->numIndices - indexBefore;
			(*numSections)++;
		}
		}
	}
	if ( mesh->numVerts == 0 ) {
		mesh->mins[0] = mesh->mins[1] = mesh->mins[2] = 0;
		mesh->maxs[0] = mesh->maxs[1] = mesh->maxs[2] = 0;
	}
	return 1;
}

typedef struct ueBspDraw_s {
	const dmodel_t		*models;
	const dsurface_t	*surfs;
	const drawVert_t	*verts;
	const int		*indexes;
	const dshader_t		*shaders;
	int			numModels;
	int			numSurfs;
	int			numVerts;
	int			numIndexes;
	int			numShaders;
} ueBspDraw_t;

static int UE_OpenDraw( const unsigned char *data, int size, ueBspDraw_t *draw, const char **ents, int *entLen, char *err, int errLen ) {
	dheader_t header;

	memset( draw, 0, sizeof( *draw ) );
	if ( ents ) {
		*ents = NULL;
	}
	if ( entLen ) {
		*entLen = 0;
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
	draw->models = (const dmodel_t *)UE_Lump( data, size, header.lumps[LUMP_MODELS], (int)sizeof( dmodel_t ), &draw->numModels, err, errLen );
	draw->surfs = (const dsurface_t *)UE_Lump( data, size, header.lumps[LUMP_SURFACES], (int)sizeof( dsurface_t ), &draw->numSurfs, err, errLen );
	draw->verts = (const drawVert_t *)UE_Lump( data, size, header.lumps[LUMP_DRAWVERTS], (int)sizeof( drawVert_t ), &draw->numVerts, err, errLen );
	draw->indexes = (const int *)UE_Lump( data, size, header.lumps[LUMP_DRAWINDEXES], (int)sizeof( int ), &draw->numIndexes, err, errLen );
	draw->shaders = (const dshader_t *)UE_Lump( data, size, header.lumps[LUMP_SHADERS], (int)sizeof( dshader_t ), &draw->numShaders, err, errLen );
	if ( ents ) {
		*ents = (const char *)UE_Lump( data, size, header.lumps[LUMP_ENTITIES], 0, entLen, err, errLen );
		if ( !*ents ) {
			return 0;
		}
	}
	if ( !draw->models || !draw->surfs || !draw->verts || !draw->indexes || !draw->shaders ) {
		return 0;
	}
	return 1;
}

int UE_LoadBspMeshes( const unsigned char *data, int size, ueMesh_t *world, ueMesh_t *door, char *doorName, int doorNameLen, char **entityString, char *err, int errLen ) {
	ueBspDraw_t draw;
	const char *ents;
	int entLen = 0;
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
	if ( !UE_OpenDraw( data, size, &draw, &ents, &entLen, err, errLen ) ) {
		return 0;
	}
	if ( !UE_FillModel( world, draw.models, draw.numModels, draw.surfs, draw.numSurfs, draw.verts, draw.numVerts, draw.indexes, draw.numIndexes, draw.shaders, draw.numShaders, 0, NULL, 0, NULL ) ) {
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
	if ( doorIndex > 0 && doorIndex < draw.numModels ) {
		Com_sprintf( door->name, sizeof( door->name ), "*%d", doorIndex );
		if ( !UE_FillModel( door, draw.models, draw.numModels, draw.surfs, draw.numSurfs, draw.verts, draw.numVerts, draw.indexes, draw.numIndexes, draw.shaders, draw.numShaders, doorIndex, NULL, 0, NULL ) ) {
			UE_SetErr( err, errLen, "out of memory reading the door" );
			return 0;
		}
	}
	/* Retail q3dm1 has no inline models. Any other drawn *N still proves motion. */
	if ( door->numVerts == 0 ) {
		int i;
		for ( i = 1; i < draw.numModels; i++ ) {
			UE_FreeMesh( door );
			UE_ClearMesh( door, "*1" );
			Com_sprintf( door->name, sizeof( door->name ), "*%d", i );
			if ( !UE_FillModel( door, draw.models, draw.numModels, draw.surfs, draw.numSurfs, draw.verts, draw.numVerts, draw.indexes, draw.numIndexes, draw.shaders, draw.numShaders, i, NULL, 0, NULL ) ) {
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

int UE_CountBspModels( const unsigned char *data, int size, int *numModels, char *err, int errLen ) {
	ueBspDraw_t draw;

	if ( !numModels ) {
		UE_SetErr( err, errLen, "model count pointer is missing" );
		return 0;
	}
	*numModels = 0;
	if ( !UE_OpenDraw( data, size, &draw, NULL, NULL, err, errLen ) ) {
		return 0;
	}
	*numModels = draw.numModels;
	return 1;
}

int UE_LoadBspModel( const unsigned char *data, int size, int modelIndex, ueMesh_t *mesh, ueSection_t *sections, int maxSections, int *numSections, char *err, int errLen ) {
	ueBspDraw_t draw;
	char name[UE_NAME_MAX];

	if ( numSections ) {
		*numSections = 0;
	}
	if ( !mesh ) {
		UE_SetErr( err, errLen, "mesh pointer is missing" );
		return 0;
	}
	memset( mesh, 0, sizeof( *mesh ) );
	if ( !UE_OpenDraw( data, size, &draw, NULL, NULL, err, errLen ) ) {
		return 0;
	}
	if ( modelIndex < 0 || modelIndex >= draw.numModels ) {
		UE_SetErr( err, errLen, "model index is out of range" );
		return 0;
	}
	Com_sprintf( name, sizeof( name ), "*%d", modelIndex );
	UE_ClearMesh( mesh, name );
	if ( !UE_FillModel( mesh, draw.models, draw.numModels, draw.surfs, draw.numSurfs, draw.verts, draw.numVerts, draw.indexes, draw.numIndexes, draw.shaders, draw.numShaders, modelIndex, sections, maxSections, numSections ) ) {
		UE_FreeMesh( mesh );
		if ( sections && numSections && maxSections > 0 && *numSections >= maxSections ) {
			UE_SetErr( err, errLen, "section table is full" );
		} else {
			UE_SetErr( err, errLen, "out of memory reading the model" );
		}
		return 0;
	}
	return 1;
}

int UE_CopyBspEntities( const unsigned char *data, int size, char **text, char *err, int errLen ) {
	ueBspDraw_t draw;
	const char *ents = NULL;
	int entLen = 0;
	char *copy;

	if ( !text ) {
		UE_SetErr( err, errLen, "entity pointer is missing" );
		return 0;
	}
	*text = NULL;
	if ( !UE_OpenDraw( data, size, &draw, &ents, &entLen, err, errLen ) ) {
		return 0;
	}
	if ( entLen < 0 ) {
		entLen = 0;
	}
	copy = (char *)malloc( (size_t)entLen + 1 );
	if ( !copy ) {
		UE_SetErr( err, errLen, "out of memory copying entities" );
		return 0;
	}
	if ( entLen > 0 && ents ) {
		memcpy( copy, ents, (size_t)entLen );
	}
	copy[entLen] = '\0';
	*text = copy;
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

static int UE_SpanOk( const unsigned char *data, int size, const void *ptr, int bytes ) {
	const unsigned char *begin = (const unsigned char *)ptr;
	if ( bytes < 0 || begin < data ) {
		return 0;
	}
	if ( (size_t)( begin - data ) > (size_t)size ) {
		return 0;
	}
	if ( (size_t)bytes > (size_t)size - (size_t)( begin - data ) ) {
		return 0;
	}
	return 1;
}

int UE_LoadMd3Morph( const unsigned char *data, int size, const char *name, ueMesh_t *mesh, ueMd3Pose_t *pose, float **xyz, float **normals, char **frameNames, ueMd3Surf_t *surfs, int maxSurfs, int *numSurfs, char *err, int errLen ) {
	const md3Header_t *header;
	const md3Frame_t *frames;
	int numFrames, numTags, numSurfaces, i, f, v;
	int totalVerts = 0;
	int surfaceOfs;

	if ( xyz ) {
		*xyz = NULL;
	}
	if ( normals ) {
		*normals = NULL;
	}
	if ( frameNames ) {
		*frameNames = NULL;
	}
	if ( numSurfs ) {
		*numSurfs = 0;
	}
	memset( pose, 0, sizeof( *pose ) );
	UE_ClearMesh( mesh, name );
	if ( !xyz || !normals || !frameNames || !surfs || !numSurfs ) {
		UE_SetErr( err, errLen, "MD3 morph output is missing" );
		return 0;
	}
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
	if ( !UE_SpanOk( data, size, frames, numFrames * (int)sizeof( md3Frame_t ) ) ) {
		UE_SetErr( err, errLen, "MD3 frames are out of range" );
		return 0;
	}
	*frameNames = (char *)malloc( (size_t)numFrames * 16 );
	if ( !*frameNames ) {
		UE_SetErr( err, errLen, "out of memory copying MD3 frame names" );
		return 0;
	}
	for ( f = 0; f < numFrames; f++ ) {
		memcpy( *frameNames + f * 16, frames[f].name, 16 );
		( *frameNames )[f * 16 + 15] = '\0';
	}
	VectorCopy( frames[0].bounds[0], mesh->mins );
	VectorCopy( frames[0].bounds[1], mesh->maxs );
	VectorCopy( frames[0].bounds[0], pose->mins );
	VectorCopy( frames[0].bounds[1], pose->maxs );
	pose->numFrames = numFrames;
	pose->numTags = numTags;
	if ( numTags > 0 ) {
		const md3Tag_t *src = (const md3Tag_t *)( data + LittleLong( header->ofsTags ) );
		if ( !UE_SpanOk( data, size, src, numFrames * numTags * (int)sizeof( md3Tag_t ) ) ) {
			UE_SetErr( err, errLen, "MD3 tags are out of range" );
			free( *frameNames );
			*frameNames = NULL;
			return 0;
		}
		pose->tags = (ueMd3Tag_t *)malloc( (size_t)numFrames * (size_t)numTags * sizeof( ueMd3Tag_t ) );
		if ( !pose->tags ) {
			UE_SetErr( err, errLen, "out of memory copying MD3 tags" );
			free( *frameNames );
			*frameNames = NULL;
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
	for ( i = 0; i < numSurfaces; i++ ) {
		const md3Surface_t *surf;
		int numVerts, numTris;
		if ( surfaceOfs < 0 || surfaceOfs > size - (int)sizeof( md3Surface_t ) ) {
			UE_SetErr( err, errLen, "MD3 surface is out of range" );
			goto fail;
		}
		surf = (const md3Surface_t *)( data + surfaceOfs );
		numVerts = LittleLong( surf->numVerts );
		numTris = LittleLong( surf->numTriangles );
		if ( LittleLong( surf->numFrames ) != numFrames || numVerts < 0 || numTris < 0 || numVerts > MD3_MAX_VERTS || numTris > MD3_MAX_TRIANGLES ) {
			UE_SetErr( err, errLen, "MD3 surface counts are out of range" );
			goto fail;
		}
		if ( i >= maxSurfs ) {
			UE_SetErr( err, errLen, "MD3 surface table is full" );
			goto fail;
		}
		if ( LittleLong( surf->ofsEnd ) < (int)sizeof( md3Surface_t ) ) {
			UE_SetErr( err, errLen, "MD3 surface end is out of range" );
			goto fail;
		}
		totalVerts += numVerts;
		surfaceOfs += LittleLong( surf->ofsEnd );
	}
	if ( totalVerts > 0 ) {
		*xyz = (float *)malloc( (size_t)numFrames * (size_t)totalVerts * 3 * sizeof( float ) );
		*normals = (float *)malloc( (size_t)numFrames * (size_t)totalVerts * 3 * sizeof( float ) );
		if ( !*xyz || !*normals ) {
			UE_SetErr( err, errLen, "out of memory reading MD3 frames" );
			goto fail;
		}
	}
	surfaceOfs = LittleLong( header->ofsSurfaces );
	for ( i = 0; i < numSurfaces; i++ ) {
		const md3Surface_t *surf = (const md3Surface_t *)( data + surfaceOfs );
		int numVerts = LittleLong( surf->numVerts );
		int numTris = LittleLong( surf->numTriangles );
		int numShaders = LittleLong( surf->numShaders );
		const md3Triangle_t *tris = (const md3Triangle_t *)( (const unsigned char *)surf + LittleLong( surf->ofsTriangles ) );
		const md3St_t *sts = (const md3St_t *)( (const unsigned char *)surf + LittleLong( surf->ofsSt ) );
		const md3XyzNormal_t *xyzNormals = (const md3XyzNormal_t *)( (const unsigned char *)surf + LittleLong( surf->ofsXyzNormals ) );
		const md3Shader_t *shaders = (const md3Shader_t *)( (const unsigned char *)surf + LittleLong( surf->ofsShaders ) );
		ueMd3Surf_t *out = &surfs[*numSurfs];
		int base = mesh->numVerts;
		if ( numVerts > 0 && ( !UE_SpanOk( data, size, sts, numVerts * (int)sizeof( md3St_t ) ) ||
		     !UE_SpanOk( data, size, xyzNormals, numFrames * numVerts * (int)sizeof( md3XyzNormal_t ) ) ) ) {
			UE_SetErr( err, errLen, "MD3 vertices are out of range" );
			goto fail;
		}
		if ( numTris > 0 && !UE_SpanOk( data, size, tris, numTris * (int)sizeof( md3Triangle_t ) ) ) {
			UE_SetErr( err, errLen, "MD3 triangles are out of range" );
			goto fail;
		}
		memset( out, 0, sizeof( *out ) );
		Q_strncpyz( out->name, surf->name, sizeof( out->name ) );
		if ( numShaders > 0 && UE_SpanOk( data, size, shaders, (int)sizeof( md3Shader_t ) ) ) {
			Q_strncpyz( out->shader, shaders[0].name, sizeof( out->shader ) );
		}
		out->firstVert = base;
		out->numVerts = numVerts;
		out->firstIndex = mesh->numIndices;
		for ( v = 0; v < numVerts; v++ ) {
			ueVertex_t vert;
			vert.xyz[0] = (float)LittleShort( xyzNormals[v].xyz[0] ) * MD3_XYZ_SCALE;
			vert.xyz[1] = (float)LittleShort( xyzNormals[v].xyz[1] ) * MD3_XYZ_SCALE;
			vert.xyz[2] = (float)LittleShort( xyzNormals[v].xyz[2] ) * MD3_XYZ_SCALE;
			vert.st[0] = sts[v].st[0];
			vert.st[1] = sts[v].st[1];
			UE_DecodeNormal( LittleShort( xyzNormals[v].normal ), vert.normal );
			if ( !UE_AddVert( mesh, &vert ) ) {
				UE_SetErr( err, errLen, "out of memory reading MD3 vertices" );
				goto fail;
			}
			for ( f = 0; f < numFrames; f++ ) {
				const md3XyzNormal_t *src = &xyzNormals[f * numVerts + v];
				float *dst = *xyz + ( ( f * totalVerts + base + v ) * 3 );
				float decoded[3];
				dst[0] = (float)LittleShort( src->xyz[0] ) * MD3_XYZ_SCALE;
				dst[1] = (float)LittleShort( src->xyz[1] ) * MD3_XYZ_SCALE;
				dst[2] = (float)LittleShort( src->xyz[2] ) * MD3_XYZ_SCALE;
				UE_DecodeNormal( LittleShort( src->normal ), decoded );
				( *normals )[( f * totalVerts + base + v ) * 3 + 0] = decoded[0];
				( *normals )[( f * totalVerts + base + v ) * 3 + 1] = decoded[1];
				( *normals )[( f * totalVerts + base + v ) * 3 + 2] = decoded[2];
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
				goto fail;
			}
		}
		out->numIndices = mesh->numIndices - out->firstIndex;
		( *numSurfs )++;
		surfaceOfs += LittleLong( surf->ofsEnd );
	}
	if ( mesh->numVerts == 0 ) {
		mesh->mins[0] = mesh->mins[1] = mesh->mins[2] = 0;
		mesh->maxs[0] = mesh->maxs[1] = mesh->maxs[2] = 0;
	}
	return 1;
fail:
	UE_FreeMesh( mesh );
	UE_FreePose( pose );
	free( *xyz );
	free( *normals );
	free( *frameNames );
	*xyz = NULL;
	*normals = NULL;
	*frameNames = NULL;
	*numSurfs = 0;
	return 0;
}

void UE_FreePose( ueMd3Pose_t *pose ) {
	free( pose->tags );
	pose->tags = NULL;
	pose->numTags = 0;
	pose->numFrames = 0;
}

void UE_ResetPlayerFilter( void ) {
}

static int UE_HasPrefix( const char *name, const char *prefix ) {
	if ( !name || !prefix ) {
		return 0;
	}
	return !Q_stricmpn( name, prefix, (int)strlen( prefix ) );
}

int UE_AcceptPlayerModel( const char *name ) {
	/* Every family, including characters/ and heads/. cgame asks for the
	   lower, upper, and head it needs. A missing file returns handle 0. */
	if ( !name || strstr( name, ".skin" ) || strstr( name, ".shader" ) ) {
		return 0;
	}
	return UE_HasPrefix( name, "models/players/" );
}

int UE_AcceptWeaponModel( const char *name ) {
	if ( !name ) {
		return 0;
	}
	if ( strstr( name, ".skin" ) || strstr( name, ".shader" ) ) {
		return 0;
	}
	if ( UE_HasPrefix( name, "models/weapons2/" ) ) {
		return 1;
	}
	if ( UE_HasPrefix( name, "models/weaphits/" ) ) {
		return 1;
	}
	if ( UE_HasPrefix( name, "models/ammo/" ) ) {
		return 1;
	}
	/* Armor shards, health, ammo boxes, and powerups. cgame already submits
	   these entities. Without a mesh the picture drops them. */
	if ( UE_HasPrefix( name, "models/powerups/" ) ) {
		return 1;
	}
	/* Gibs, CTF flags, map ornaments, and the teleporter model. */
	if ( UE_HasPrefix( name, "models/gibs/" ) || UE_HasPrefix( name, "models/flags/" )
		|| UE_HasPrefix( name, "models/mapobjects/" ) || UE_HasPrefix( name, "models/misc/" ) ) {
		return 1;
	}
	return 0;
}
