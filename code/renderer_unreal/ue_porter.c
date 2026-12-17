/*
===========================================================================
List retail maps that have a BSP and no Radiant .map, and check each BSP
with the same draw-surface reader the live picture uses.

  ue_porter <pak0.pk3> <report.txt>
  ue_porter export <pak0.pk3> <maps/name.bsp> <outdir>
  ue_porter batch <pak0.pk3> <outdir> <report.txt>
  ue_porter md3 <pak0.pk3> <models/players/sarge/lower.md3> <outdir>

Export writes one glTF plus a shader manifest. Positions are meters in
the space Unreal Interchange turns into the live picture's centimeters.
Families and texture paths come from scripts/*.shader. Opaque sections
are mesh modelN. Translucent and additive sections are modelN_blend, so
a later import can enable Nanite on the opaque mesh only. Sky triangles
are omitted and a sphere around the world uses the first sky image.
Each of those meshes has one primitive per texture. The albedo image is
written next to the glTF.
The mesh is retail geometry and stays out of the repository.
q3map2 is not invoked.
===========================================================================
*/

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <direct.h>

#include "ue_mesh.h"
#include "../qcommon/q_shared.h"
#include "../qcommon/qfiles.h"
#include "../renderercommon/puff.h"

/* q_shared.c calls these. The porter is not linked to the client. */
void QDECL Com_Printf( const char *msg, ... ) {
	va_list ap;
	va_start( ap, msg );
	vfprintf( stdout, msg, ap );
	va_end( ap );
}

void QDECL Com_Error( int level, const char *error, ... ) {
	va_list ap;
	fprintf( stderr, "Com_Error %d: ", level );
	va_start( ap, error );
	vfprintf( stderr, error, ap );
	va_end( ap );
	fprintf( stderr, "\n" );
	exit( 1 );
}

#define PORTER_MAX_MAPS 512
#define PORTER_NAME 96

typedef struct porterMap_s {
	char		name[PORTER_NAME];
	int		isMap;
	unsigned	method;
	unsigned	comp;
	unsigned	uncomp;
	unsigned	localOff;
	unsigned	crc;
} porterMap_t;

static unsigned PU32( const unsigned char *p ) {
	return (unsigned)p[0] | ( (unsigned)p[1] << 8 ) | ( (unsigned)p[2] << 16 ) | ( (unsigned)p[3] << 24 );
}

static unsigned PU16( const unsigned char *p ) {
	return (unsigned)p[0] | ( (unsigned)p[1] << 8 );
}

static void PorterLower( char *s ) {
	for ( ; *s; s++ ) {
		*s = (char)tolower( (unsigned char)*s );
	}
}

static int PorterEnds( const char *name, const char *ext ) {
	size_t n = strlen( name );
	size_t e = strlen( ext );
	if ( n < e ) {
		return 0;
	}
	return strcmp( name + n - e, ext ) == 0;
}

static void PorterBase( const char *name, char *out, int outLen ) {
	size_t n = strlen( name );
	if ( PorterEnds( name, ".bsp" ) || PorterEnds( name, ".map" ) ) {
		n -= 4;
	}
	if ( (int)n >= outLen ) {
		n = (size_t)outLen - 1;
	}
	memcpy( out, name, n );
	out[n] = '\0';
}

static int FindEocd( FILE *fp, long *cdOff, int *cdCount, long *cdSize ) {
	unsigned char buf[22];
	long fileSize;
	long back;
	unsigned char window[65557];
	size_t got;
	long i;

	if ( fseek( fp, 0, SEEK_END ) != 0 ) {
		return 0;
	}
	fileSize = ftell( fp );
	if ( fileSize < 22 ) {
		return 0;
	}
	back = fileSize < 65557 ? fileSize : 65557;
	if ( fseek( fp, fileSize - back, SEEK_SET ) != 0 ) {
		return 0;
	}
	got = fread( window, 1, (size_t)back, fp );
	for ( i = (long)got - 22; i >= 0; i-- ) {
		if ( PU32( window + i ) != 0x06054b50 ) {
			continue;
		}
		memcpy( buf, window + i, 22 );
		*cdCount = (int)PU16( buf + 10 );
		*cdSize = (long)PU32( buf + 12 );
		*cdOff = (long)PU32( buf + 16 );
		return 1;
	}
	return 0;
}

static int ReadEntries( FILE *fp, porterMap_t *maps, int maxMaps, int *outCount, int scripts, char *err, int errLen ) {
	long cdOff, cdSize;
	int cdCount, i, n = 0;
	unsigned char *dir;
	unsigned char *p;

	if ( !FindEocd( fp, &cdOff, &cdCount, &cdSize ) ) {
		snprintf( err, errLen, "zip directory was not found" );
		return 0;
	}
	if ( cdSize < 0 || cdSize > 32 * 1024 * 1024 ) {
		snprintf( err, errLen, "zip directory is an unexpected size" );
		return 0;
	}
	dir = (unsigned char *)malloc( (size_t)cdSize );
	if ( !dir ) {
		snprintf( err, errLen, "out of memory" );
		return 0;
	}
	if ( fseek( fp, cdOff, SEEK_SET ) != 0 || fread( dir, 1, (size_t)cdSize, fp ) != (size_t)cdSize ) {
		free( dir );
		snprintf( err, errLen, "cannot read the zip directory" );
		return 0;
	}
	p = dir;
	for ( i = 0; i < cdCount; i++ ) {
		unsigned method, comp, uncomp, nameLen, extraLen, commentLen, localOff, crc;
		char name[PORTER_NAME];
		if ( p + 46 > dir + cdSize || PU32( p ) != 0x02014b50 ) {
			free( dir );
			snprintf( err, errLen, "zip directory entry %d is truncated", i );
			return 0;
		}
		method = PU16( p + 10 );
		crc = PU32( p + 16 );
		comp = PU32( p + 20 );
		uncomp = PU32( p + 24 );
		nameLen = PU16( p + 28 );
		extraLen = PU16( p + 30 );
		commentLen = PU16( p + 32 );
		localOff = PU32( p + 42 );
		p += 46;
		if ( p + nameLen + extraLen + commentLen > dir + cdSize ) {
			free( dir );
			snprintf( err, errLen, "zip name is truncated" );
			return 0;
		}
		if ( nameLen > 0 && nameLen < sizeof( name ) ) {
			memcpy( name, p, nameLen );
			name[nameLen] = '\0';
			PorterLower( name );
			if ( ( !scripts && strncmp( name, "maps/", 5 ) == 0 && ( PorterEnds( name, ".bsp" ) || PorterEnds( name, ".map" ) ) ) ||
			     ( scripts && strncmp( name, "scripts/", 8 ) == 0 && PorterEnds( name, ".shader" ) ) ) {
				if ( n >= maxMaps ) {
					free( dir );
					snprintf( err, errLen, scripts ? "too many shader scripts" : "too many maps" );
					return 0;
				}
				memset( &maps[n], 0, sizeof( maps[n] ) );
				memcpy( maps[n].name, name, strlen( name ) + 1 );
				maps[n].isMap = PorterEnds( name, ".map" );
				maps[n].method = method;
				maps[n].comp = comp;
				maps[n].uncomp = uncomp;
				maps[n].localOff = localOff;
				maps[n].crc = crc;
				n++;
			}
		}
		p += nameLen + extraLen + commentLen;
	}
	free( dir );
	*outCount = n;
	return 1;
}

static int ReadMaps( FILE *fp, porterMap_t *maps, int maxMaps, int *outCount, char *err, int errLen ) {
	return ReadEntries( fp, maps, maxMaps, outCount, 0, err, errLen );
}

/* exact is one file. prefix collects names that start with it and end in .skin. */
static int ReadNamed( FILE *fp, const char *exact, const char *skinPrefix, porterMap_t *exactOut, porterMap_t *skins, int maxSkins, int *skinCount, char *err, int errLen ) {
	long cdOff, cdSize;
	int cdCount, i;
	unsigned char *dir;
	unsigned char *p;
	int found = 0;

	*skinCount = 0;
	memset( exactOut, 0, sizeof( *exactOut ) );
	if ( !FindEocd( fp, &cdOff, &cdCount, &cdSize ) ) {
		snprintf( err, errLen, "zip directory was not found" );
		return 0;
	}
	if ( cdSize < 0 || cdSize > 32 * 1024 * 1024 ) {
		snprintf( err, errLen, "zip directory is an unexpected size" );
		return 0;
	}
	dir = (unsigned char *)malloc( (size_t)cdSize );
	if ( !dir ) {
		snprintf( err, errLen, "out of memory" );
		return 0;
	}
	if ( fseek( fp, cdOff, SEEK_SET ) != 0 || fread( dir, 1, (size_t)cdSize, fp ) != (size_t)cdSize ) {
		free( dir );
		snprintf( err, errLen, "cannot read the zip directory" );
		return 0;
	}
	p = dir;
	for ( i = 0; i < cdCount; i++ ) {
		unsigned method, comp, uncomp, nameLen, extraLen, commentLen, localOff, crc;
		char name[PORTER_NAME];
		porterMap_t *slot = NULL;
		if ( p + 46 > dir + cdSize || PU32( p ) != 0x02014b50 ) {
			free( dir );
			snprintf( err, errLen, "zip directory entry %d is truncated", i );
			return 0;
		}
		method = PU16( p + 10 );
		crc = PU32( p + 16 );
		comp = PU32( p + 20 );
		uncomp = PU32( p + 24 );
		nameLen = PU16( p + 28 );
		extraLen = PU16( p + 30 );
		commentLen = PU16( p + 32 );
		localOff = PU32( p + 42 );
		p += 46;
		if ( p + nameLen + extraLen + commentLen > dir + cdSize ) {
			free( dir );
			snprintf( err, errLen, "zip name is truncated" );
			return 0;
		}
		if ( nameLen > 0 && nameLen < sizeof( name ) ) {
			memcpy( name, p, nameLen );
			name[nameLen] = '\0';
			PorterLower( name );
			if ( !found && strcmp( name, exact ) == 0 ) {
				slot = exactOut;
				found = 1;
			} else if ( skinPrefix && skinPrefix[0] && strncmp( name, skinPrefix, strlen( skinPrefix ) ) == 0 && PorterEnds( name, ".skin" ) && *skinCount < maxSkins ) {
				slot = &skins[*skinCount];
				( *skinCount )++;
			}
			if ( slot ) {
				memset( slot, 0, sizeof( *slot ) );
				memcpy( slot->name, name, strlen( name ) + 1 );
				slot->method = method;
				slot->comp = comp;
				slot->uncomp = uncomp;
				slot->localOff = localOff;
				slot->crc = crc;
			}
		}
		p += nameLen + extraLen + commentLen;
	}
	free( dir );
	if ( !found ) {
		snprintf( err, errLen, "md3 was not found" );
		return 0;
	}
	return 1;
}

static int CmpMap( const void *a, const void *b ) {
	const porterMap_t *ma = (const porterMap_t *)a;
	const porterMap_t *mb = (const porterMap_t *)b;
	int c = strcmp( ma->name, mb->name );
	if ( c != 0 ) {
		return c;
	}
	return ma->isMap - mb->isMap;
}

static int HasMapSource( const porterMap_t *maps, int count, const char *bspName ) {
	char base[PORTER_NAME];
	char want[PORTER_NAME];
	int i;
	PorterBase( bspName, base, sizeof( base ) );
	snprintf( want, sizeof( want ), "%s.map", base );
	for ( i = 0; i < count; i++ ) {
		if ( maps[i].isMap && strcmp( maps[i].name, want ) == 0 ) {
			return 1;
		}
	}
	return 0;
}

static unsigned char *Extract( FILE *fp, const porterMap_t *map, int *outSize, char *err, int errLen ) {
	unsigned char local[30];
	unsigned nameLen, extraLen;
	unsigned char *comp = NULL;
	unsigned char *raw = NULL;
	uint32_t destLen, srcLen;
	int32_t puffResult;

	if ( map->uncomp == 0 || map->uncomp > 64u * 1024u * 1024u ) {
		snprintf( err, errLen, "uncompressed size %u is not usable", map->uncomp );
		return NULL;
	}
	if ( fseek( fp, (long)map->localOff, SEEK_SET ) != 0 || fread( local, 1, 30, fp ) != 30 ) {
		snprintf( err, errLen, "cannot read the local zip header" );
		return NULL;
	}
	if ( PU32( local ) != 0x04034b50 ) {
		snprintf( err, errLen, "local zip header is missing" );
		return NULL;
	}
	nameLen = PU16( local + 26 );
	extraLen = PU16( local + 28 );
	if ( fseek( fp, (long)nameLen + (long)extraLen, SEEK_CUR ) != 0 ) {
		snprintf( err, errLen, "cannot skip the local zip name" );
		return NULL;
	}
	if ( map->method == 0 ) {
		raw = (unsigned char *)malloc( map->uncomp );
		if ( !raw || fread( raw, 1, map->uncomp, fp ) != map->uncomp ) {
			free( raw );
			snprintf( err, errLen, "cannot read a stored file" );
			return NULL;
		}
		*outSize = (int)map->uncomp;
		return raw;
	}
	if ( map->method != 8 ) {
		snprintf( err, errLen, "zip method %u is not deflate", map->method );
		return NULL;
	}
	comp = (unsigned char *)malloc( map->comp ? map->comp : 1 );
	raw = (unsigned char *)malloc( map->uncomp );
	if ( !comp || !raw || fread( comp, 1, map->comp, fp ) != map->comp ) {
		free( comp );
		free( raw );
		snprintf( err, errLen, "cannot read deflate data" );
		return NULL;
	}
	destLen = map->uncomp;
	srcLen = map->comp;
	puffResult = puff( raw, &destLen, comp, &srcLen );
	free( comp );
	if ( puffResult != 0 || destLen != map->uncomp ) {
		free( raw );
		snprintf( err, errLen, "inflate failed (%d)", (int)puffResult );
		return NULL;
	}
	*outSize = (int)destLen;
	return raw;
}

static int PorterRun( const char *pakPath, const char *reportPath ) {
	FILE *fp;
	FILE *out;
	porterMap_t *maps;
	int count = 0;
	int i;
	int bspOnly = 0;
	int withMap = 0;
	int failed = 0;
	char err[160];

	fp = fopen( pakPath, "rb" );
	if ( !fp ) {
		fprintf( stderr, "cannot open %s\n", pakPath );
		return 1;
	}
	maps = (porterMap_t *)calloc( PORTER_MAX_MAPS, sizeof( *maps ) );
	if ( !maps ) {
		fclose( fp );
		fprintf( stderr, "out of memory\n" );
		return 1;
	}
	err[0] = '\0';
	if ( !ReadMaps( fp, maps, PORTER_MAX_MAPS, &count, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", err );
		free( maps );
		fclose( fp );
		return 1;
	}
	qsort( maps, (size_t)count, sizeof( *maps ), CmpMap );
	out = fopen( reportPath, "wb" );
	if ( !out ) {
		fprintf( stderr, "cannot write %s\n", reportPath );
		free( maps );
		fclose( fp );
		return 1;
	}
	{
		const char *base = pakPath;
		const char *slash = strrchr( pakPath, '/' );
		const char *back = strrchr( pakPath, '\\' );
		if ( back && ( !slash || back > slash ) ) {
			slash = back;
		}
		if ( slash && slash[1] ) {
			base = slash + 1;
		}
		fprintf( out, "Retail map scan of %s\n", base );
	}
	fprintf( out, "q3map2 was not run. A .map is recorded and not converted.\n" );
	fprintf( out, "BSP rows use the same draw-surface reader as the live picture.\n" );
	fprintf( out, "Nodraw and flares are skipped. Patches use the spike tessellation.\n\n" );
	fprintf( out, "BSP with no .map\n" );
	for ( i = 0; i < count; i++ ) {
		ueMesh_t world, door;
		char doorName[UE_NAME_MAX];
		char *ents = NULL;
		unsigned char *data;
		int size = 0;
		if ( maps[i].isMap ) {
			continue;
		}
		if ( HasMapSource( maps, count, maps[i].name ) ) {
			withMap++;
			fprintf( out, "%s  has-map  crc %08x  left for the brush path\n", maps[i].name, maps[i].crc );
			continue;
		}
		bspOnly++;
		data = Extract( fp, &maps[i], &size, err, sizeof( err ) );
		if ( !data ) {
			failed++;
			fprintf( out, "%s  FAIL  %s\n", maps[i].name, err );
			continue;
		}
		err[0] = '\0';
		if ( !UE_LoadBspMeshes( data, size, &world, &door, doorName, sizeof( doorName ), &ents, err, sizeof( err ) ) ) {
			failed++;
			fprintf( out, "%s  FAIL  %s\n", maps[i].name, err[0] ? err : "load failed" );
			free( data );
			free( ents );
			continue;
		}
		free( data );
		free( ents );
		fprintf( out, "%s  bsp-only  crc %08x  world %d verts %d tris",
			maps[i].name, maps[i].crc, world.numVerts, world.numIndices / 3 );
		if ( door.numVerts > 0 ) {
			fprintf( out, "  inline %s %d verts %d tris", door.name, door.numVerts, door.numIndices / 3 );
		} else {
			fprintf( out, "  inline none" );
		}
		fprintf( out, "\n" );
		UE_FreeMesh( &world );
		UE_FreeMesh( &door );
	}
	fprintf( out, "\nmaps with a .map: %d\n", withMap );
	fprintf( out, "maps with only a .bsp: %d\n", bspOnly );
	fprintf( out, "failures: %d\n", failed );
	fclose( out );
	fclose( fp );
	free( maps );
	printf( "wrote %s  bsp-only %d  with-map %d  failures %d\n", reportPath, bspOnly, withMap, failed );
	return failed ? 1 : 0;
}

#define PORTER_MAX_SECTIONS 32768

typedef struct porterBlob_s {
	unsigned char	*data;
	int		n;
	int		cap;
} porterBlob_t;

typedef struct porterText_s {
	char	*data;
	int	n;
	int	cap;
} porterText_t;

/* The last GL_ONE GL_ONE stage after a lightmap multiply. wave and stretch
   use 0 for none, 1 sin, 2 square, 3 triangle, 4 sawtooth, 5 inverse sawtooth.
   scale stays 1, 1 when the stage has no tcMod scale. */
typedef struct porterGlow_s {
	int	present;
	int	clampTex;
	char	texture[96];
	char	uri[160];
	int	wave;
	float	waveBase;
	float	waveAmp;
	float	wavePhase;
	float	waveFreq;
	float	scroll[2];
	float	scale[2];
	int	stretch;
	float	stretchBase;
	float	stretchAmp;
	float	stretchPhase;
	float	stretchFreq;
} porterGlow_t;

typedef struct expPrim_s {
	int	mesh;
	int	idxOff;
	int	idxCount;
	char	shader[64];
	char	family[16];
	char	texture[96];
	char	source[12];
	char	odd[32];
	porterGlow_t	glow;
	/* 1 autosprite, 2 autosprite2. 0 is a baked quad. */
	int	sprite;
	/* A see-through shader that still multiplies by the lightmap. */
	int	lightBlend;
	/* Every vertex on this primitive has no lightmap page. */
	int	vertexLit;
} expPrim_t;

typedef struct porterShader_s {
	char	name[64];
	char	texture[96];
	char	family[16];
	char	odd[32];
	int	hasFog;
	float	fogColor[3];
	float	fogDepth;
	porterGlow_t	glow;
	int	sprite;
	int	lightBlend;
} porterShader_t;

typedef struct expMesh_s {
	char	name[UE_NAME_MAX];
	int	modelIndex;
	int	verts;
	int	tris;
	int	posOff;
	int	nrmOff;
	int	uvOff;
	int	lmOff;
	int	colorOff;
	float	pmin[3];
	float	pmax[3];
	int	prim0;
	int	primCount;
	int	opaqueOff;
	int	opaqueCount;
	int	blendOff;
	int	blendCount;
} expMesh_t;

#define PORTER_MAX_SLOTS 2048

typedef struct expSlot_s {
	int	mesh;
	int	opaque;
	char	texture[96];
	char	family[16];
	char	uri[160];
	porterGlow_t	glow;
	int	sprite;
	int	lightBlend;
	int	vertexLit;
	int	spriteOff;
	int	posOff;
	int	nrmOff;
	int	uvOff;
	int	lmOff;
	int	colorOff;
	int	idxOff;
	int	verts;
	int	idxCount;
	float	pmin[3];
	float	pmax[3];
} expSlot_t;

typedef struct expModel_s {
	int	index;
	int	verts;
	int	tris;
	int	meshSlot;
} expModel_t;

static void PorterBlobFree( porterBlob_t *b ) {
	free( b->data );
	b->data = NULL;
	b->n = 0;
	b->cap = 0;
}

static int PorterBlobGrow( porterBlob_t *b, int need ) {
	int cap;
	unsigned char *p;
	if ( need <= b->cap ) {
		return 1;
	}
	cap = b->cap > 0 ? b->cap : 65536;
	while ( cap < need ) {
		if ( cap > 256 * 1024 * 1024 ) {
			return 0;
		}
		cap *= 2;
	}
	p = (unsigned char *)realloc( b->data, (size_t)cap );
	if ( !p ) {
		return 0;
	}
	b->data = p;
	b->cap = cap;
	return 1;
}

static int PorterBlobAdd( porterBlob_t *b, const void *src, int len ) {
	int off;
	int pad = ( 4 - ( b->n & 3 ) ) & 3;
	if ( len < 0 || !PorterBlobGrow( b, b->n + pad + len ) ) {
		return -1;
	}
	if ( pad ) {
		memset( b->data + b->n, 0, (size_t)pad );
		b->n += pad;
	}
	off = b->n;
	if ( len > 0 && src ) {
		memcpy( b->data + off, src, (size_t)len );
	}
	b->n += len;
	return off;
}

static int PorterPrimIsOpaque( const expPrim_t *prim );

/* Copy one family's already-swapped index runs into a single glTF primitive. */
static int PorterConcatFamily( porterBlob_t *bin, const expPrim_t *prims, int prim0, int primCount, int wantOpaque, int *outOff, int *outCount ) {
	int p;
	int total = 0;
	int cursor = 0;
	unsigned *buf;
	for ( p = 0; p < primCount; p++ ) {
		const expPrim_t *prim = &prims[prim0 + p];
		int opaque = PorterPrimIsOpaque( prim );
		if ( wantOpaque ? opaque : !opaque ) {
			total += prim->idxCount;
		}
	}
	*outCount = total;
	*outOff = 0;
	if ( total <= 0 ) {
		return 1;
	}
	buf = (unsigned *)malloc( (size_t)total * sizeof( unsigned ) );
	if ( !buf ) {
		return 0;
	}
	for ( p = 0; p < primCount; p++ ) {
		const expPrim_t *prim = &prims[prim0 + p];
		int opaque = PorterPrimIsOpaque( prim );
		if ( wantOpaque ? !opaque : opaque ) {
			continue;
		}
		if ( prim->idxCount > 0 ) {
			memcpy( buf + cursor, bin->data + prim->idxOff, (size_t)prim->idxCount * sizeof( unsigned ) );
			cursor += prim->idxCount;
		}
	}
	*outOff = PorterBlobAdd( bin, buf, total * (int)sizeof( unsigned ) );
	free( buf );
	return *outOff >= 0 && cursor == total;
}

static void PorterTextFree( porterText_t *t ) {
	free( t->data );
	t->data = NULL;
	t->n = 0;
	t->cap = 0;
}

static int PorterTextAdd( porterText_t *t, const char *s ) {
	int len = (int)strlen( s );
	int need = t->n + len + 1;
	if ( need > t->cap ) {
		int cap = t->cap > 0 ? t->cap : 8192;
		char *p;
		while ( cap < need ) {
			cap *= 2;
		}
		p = (char *)realloc( t->data, (size_t)cap );
		if ( !p ) {
			return 0;
		}
		t->data = p;
		t->cap = cap;
	}
	memcpy( t->data + t->n, s, (size_t)len );
	t->n += len;
	t->data[t->n] = '\0';
	return 1;
}

static int PorterTextAddf( porterText_t *t, const char *fmt, ... ) {
	char stack[1024];
	va_list ap;
	int n;
	va_start( ap, fmt );
	n = vsnprintf( stack, sizeof( stack ), fmt, ap );
	va_end( ap );
	if ( n < 0 ) {
		return 0;
	}
	if ( n < (int)sizeof( stack ) ) {
		return PorterTextAdd( t, stack );
	}
	{
		char *big = (char *)malloc( (size_t)n + 1 );
		int ok;
		if ( !big ) {
			return 0;
		}
		va_start( ap, fmt );
		vsnprintf( big, (size_t)n + 1, fmt, ap );
		va_end( ap );
		ok = PorterTextAdd( t, big );
		free( big );
		return ok;
	}
}

static int PorterJsonString( porterText_t *t, const char *s ) {
	char tmp[8];
	if ( !PorterTextAdd( t, "\"" ) ) {
		return 0;
	}
	if ( !s ) {
		s = "";
	}
	for ( ; *s; s++ ) {
		unsigned char c = (unsigned char)*s;
		if ( c == '\\' || c == '"' ) {
			tmp[0] = '\\';
			tmp[1] = (char)c;
			tmp[2] = '\0';
			if ( !PorterTextAdd( t, tmp ) ) {
				return 0;
			}
		} else if ( c < 32 ) {
			snprintf( tmp, sizeof( tmp ), "\\u%04x", c );
			if ( !PorterTextAdd( t, tmp ) ) {
				return 0;
			}
		} else {
			tmp[0] = (char)c;
			tmp[1] = '\0';
			if ( !PorterTextAdd( t, tmp ) ) {
				return 0;
			}
		}
	}
	return PorterTextAdd( t, "\"" );
}

static void PorterToPos( const float *q, float *g ) {
	/* Meters, glTF Y-up. Interchange (gx, gz, gy) * 100 == (qx, -qy, qz) * 2.54. */
	g[0] = q[0] * 0.0254f;
	g[1] = q[2] * 0.0254f;
	g[2] = -q[1] * 0.0254f;
}

static void PorterToNrm( const float *q, float *g ) {
	g[0] = q[0];
	g[1] = q[2];
	g[2] = -q[1];
}

static int PorterFactor( const char *token, const char *a, const char *b ) {
	return !Q_stricmp( token, a ) || !Q_stricmp( token, b );
}

/* 2 additive, 1 see-through, 0 lightmap multiply or no blend. */
static int PorterBlendRank( const char *a, const char *b ) {
	if ( !a || !a[0] ) {
		return 1;
	}
	if ( !Q_stricmp( a, "add" ) || !Q_stricmp( a, "GL_add" ) ) {
		return 2;
	}
	if ( !Q_stricmp( a, "blend" ) ) {
		return 1;
	}
	/* filter is lightmap * albedo (GL_DST_COLOR, GL_ZERO). The surface is
	   solid. Quake uses the name "trans" here for nonsolid, not for alpha. */
	if ( !Q_stricmp( a, "filter" ) ) {
		return 0;
	}
	if ( !b || !b[0] ) {
		return 1;
	}
	if ( PorterFactor( a, "GL_DST_COLOR", "dst_color" ) &&
		( PorterFactor( b, "GL_ZERO", "zero" ) ||
		  PorterFactor( b, "GL_ONE_MINUS_DST_ALPHA", "one_minus_dst_alpha" ) ) ) {
		return 0;
	}
	if ( PorterFactor( a, "GL_ZERO", "zero" ) && PorterFactor( b, "GL_SRC_COLOR", "src_color" ) ) {
		return 0;
	}
	if ( PorterFactor( a, "GL_ONE", "one" ) && PorterFactor( b, "GL_ONE", "one" ) ) {
		return 2;
	}
	if ( PorterFactor( a, "GL_SRC_ALPHA", "src_alpha" ) && PorterFactor( b, "GL_ONE", "one" ) ) {
		return 2;
	}
	return 1;
}

static void PorterRankFamily( int rank, char *out, int outLen ) {
	const char *name = "opaque";
	if ( rank >= 3 ) {
		name = "sky";
	} else if ( rank >= 2 ) {
		name = "additive";
	} else if ( rank >= 1 ) {
		name = "translucent";
	}
	snprintf( out, (size_t)outLen, "%s", name );
}

static void PorterOddText( char *out, int outLen, int deform, int turb, int anim ) {
	snprintf( out, (size_t)outLen, "%s%s%s%s%s",
		deform ? "deform" : "",
		deform && ( turb || anim ) ? " " : "",
		turb ? "turb" : "",
		turb && anim ? " " : "",
		anim ? "anim" : "" );
}

static int PorterShaderCmp( const void *a, const void *b ) {
	return strcmp( ( (const porterShader_t *)a )->name, ( (const porterShader_t *)b )->name );
}

static int PorterAddShader( porterShader_t **tab, int *count, int *cap, const porterShader_t *src ) {
	int i;
	porterShader_t *grown;
	for ( i = 0; i < *count; i++ ) {
		if ( strcmp( ( *tab )[i].name, src->name ) == 0 ) {
			return 1;
		}
	}
	if ( *count >= *cap ) {
		int next = *cap > 0 ? *cap * 2 : 1024;
		grown = (porterShader_t *)realloc( *tab, (size_t)next * sizeof( *grown ) );
		if ( !grown ) {
			return 0;
		}
		*tab = grown;
		*cap = next;
	}
	( *tab )[( *count )++] = *src;
	return 1;
}

static const porterShader_t *PorterFindShader( const porterShader_t *tab, int count, const char *name ) {
	porterShader_t key;
	char folded[64];
	int i;
	if ( !tab || count <= 0 || !name || !name[0] ) {
		return NULL;
	}
	for ( i = 0; name[i] && i < (int)sizeof( folded ) - 1; i++ ) {
		folded[i] = (char)tolower( (unsigned char)name[i] );
	}
	folded[i] = '\0';
	memset( &key, 0, sizeof( key ) );
	Q_strncpyz( key.name, folded, sizeof( key.name ) );
	return (const porterShader_t *)bsearch( &key, tab, (size_t)count, sizeof( *tab ), PorterShaderCmp );
}

static void PorterDescribe( const porterShader_t *tab, int count, expPrim_t *prim ) {
	const porterShader_t *hit = PorterFindShader( tab, count, prim->shader );
	if ( hit ) {
		Q_strncpyz( prim->family, hit->family, sizeof( prim->family ) );
		Q_strncpyz( prim->texture, hit->texture, sizeof( prim->texture ) );
		Q_strncpyz( prim->source, "script", sizeof( prim->source ) );
		Q_strncpyz( prim->odd, hit->odd, sizeof( prim->odd ) );
		prim->glow = hit->glow;
		prim->glow.uri[0] = '\0';
		prim->sprite = hit->sprite;
		prim->lightBlend = hit->lightBlend;
		return;
	}
	Q_strncpyz( prim->family, "opaque", sizeof( prim->family ) );
	Q_strncpyz( prim->texture, prim->shader, sizeof( prim->texture ) );
	Q_strncpyz( prim->source, "implicit", sizeof( prim->source ) );
	prim->odd[0] = '\0';
	memset( &prim->glow, 0, sizeof( prim->glow ) );
}

/* The albedo is the stage whose file stem is the shader's last path
   component. Effect underlays (firegorre, proto_gruel) are earlier maps
   and are not that picture. Comparison ignores case and the suffix. */
static int PorterStemMatch( const char *shaderName, const char *imagePath ) {
	const char *base = shaderName;
	const char *file = imagePath;
	const char *scan;
	char stem[96];
	char *dot;
	if ( !shaderName || !shaderName[0] || !imagePath || !imagePath[0] ) {
		return 0;
	}
	for ( scan = shaderName; *scan; scan++ ) {
		if ( *scan == '/' || *scan == '\\' ) {
			base = scan + 1;
		}
	}
	for ( scan = imagePath; *scan; scan++ ) {
		if ( *scan == '/' || *scan == '\\' ) {
			file = scan + 1;
		}
	}
	Q_strncpyz( stem, file, sizeof( stem ) );
	dot = strrchr( stem, '.' );
	if ( dot && dot != stem ) {
		*dot = '\0';
	}
	return !Q_stricmp( base, stem );
}

/* Keep the first real image until a stage is named like the shader. */
static void PorterNoteImage( char *texture, int textureLen, int *named, const char *shaderName, const char *imagePath ) {
	if ( !imagePath || !imagePath[0] || imagePath[0] == '$' ) {
		return;
	}
	if ( PorterStemMatch( shaderName, imagePath ) ) {
		Q_strncpyz( texture, imagePath, textureLen );
		*named = 1;
		return;
	}
	if ( !texture[0] && !*named ) {
		Q_strncpyz( texture, imagePath, textureLen );
	}
}

static int PorterWaveId( const char *func ) {
	if ( !Q_stricmp( func, "sin" ) ) {
		return 1;
	}
	if ( !Q_stricmp( func, "square" ) ) {
		return 2;
	}
	if ( !Q_stricmp( func, "triangle" ) ) {
		return 3;
	}
	if ( !Q_stricmp( func, "sawtooth" ) ) {
		return 4;
	}
	if ( !Q_stricmp( func, "inversesawtooth" ) ) {
		return 5;
	}
	return 0;
}

/* One shader stage. The glow is whichever additive stage closed last, after
   the lightmap multiply had already been seen. */
typedef struct porterStage_s {
	char	image[96];
	int	clampTex;
	int	additive;
	int	wave;
	float	waveBase;
	float	waveAmp;
	float	wavePhase;
	float	waveFreq;
	float	scroll[2];
	int	hasScroll;
	float	scale[2];
	int	hasScale;
	int	stretch;
	float	stretchBase;
	float	stretchAmp;
	float	stretchPhase;
	float	stretchFreq;
} porterStage_t;

static void PorterStageReset( porterStage_t *stage ) {
	memset( stage, 0, sizeof( *stage ) );
	stage->scale[0] = 1.0f;
	stage->scale[1] = 1.0f;
}

static void PorterStageCommit( porterGlow_t *glow, const porterStage_t *stage, int sawFilter ) {
	if ( !sawFilter || !stage->additive || !stage->image[0] || stage->image[0] == '$' ) {
		return;
	}
	memset( glow, 0, sizeof( *glow ) );
	glow->present = 1;
	glow->clampTex = stage->clampTex;
	Q_strncpyz( glow->texture, stage->image, sizeof( glow->texture ) );
	glow->wave = stage->wave;
	glow->waveBase = stage->waveBase;
	glow->waveAmp = stage->waveAmp;
	glow->wavePhase = stage->wavePhase;
	glow->waveFreq = stage->waveFreq;
	if ( stage->hasScroll ) {
		glow->scroll[0] = stage->scroll[0];
		glow->scroll[1] = stage->scroll[1];
	}
	glow->scale[0] = stage->hasScale ? stage->scale[0] : 1.0f;
	glow->scale[1] = stage->hasScale ? stage->scale[1] : 1.0f;
	if ( stage->stretch ) {
		glow->stretch = stage->stretch;
		glow->stretchBase = stage->stretchBase;
		glow->stretchAmp = stage->stretchAmp;
		glow->stretchPhase = stage->stretchPhase;
		glow->stretchFreq = stage->stretchFreq;
	}
}

/* One token on this line. A brace is left for the structure parser. */
static int PorterLineArg( char **p, char *out, int outLen ) {
	char *tok = COM_ParseExt( p, qfalse );
	out[0] = '\0';
	if ( !tok[0] || tok[0] == '{' || tok[0] == '}' ) {
		return 0;
	}
	Q_strncpyz( out, tok, outLen );
	return 1;
}

/* An argument that is a brace belongs to the shader structure, not the keyword. */
static void PorterArg( char **p, int *depth, char *out, int outLen ) {
	char *tok = COM_ParseExt( p, qtrue );
	out[0] = '\0';
	if ( tok[0] == '{' ) {
		( *depth )++;
		return;
	}
	if ( tok[0] == '}' ) {
		( *depth )--;
		return;
	}
	Q_strncpyz( out, tok, outLen );
}

/* First definition of a name wins. Pictures are not read. */
static int PorterParseScript( char *text, porterShader_t **tab, int *count, int *cap ) {
	char *p = text;
	for ( ;; ) {
		char *tok;
		char name[64];
		porterShader_t rec;
		char texture[96];
		int depth;
		int rank = 0;
		int deform = 0;
		int sprite = 0;
		int turb = 0;
		int anim = 0;
		int named = 0;
		int hasFog = 0;
		int sawAlpha = 0;
		int sawFilter = 0;
		int sawSrcAlpha = 0;
		int nonsolid = 0;
		int cover = 0;
		float fogColor[3];
		float fogDepth = 0;
		porterGlow_t glow;
		porterStage_t stage;
		tok = COM_ParseExt( &p, qtrue );
		if ( !tok[0] && !p ) {
			break;
		}
		if ( tok[0] == '{' ) {
			SkipBracedSection( &p, 1 );
			continue;
		}
		if ( tok[0] == '}' ) {
			continue;
		}
		Q_strncpyz( name, tok, sizeof( name ) );
		PorterLower( name );
		tok = COM_ParseExt( &p, qtrue );
		if ( tok[0] != '{' ) {
			continue;
		}
		depth = 1;
		texture[0] = '\0';
		named = 0;
		memset( &glow, 0, sizeof( glow ) );
		PorterStageReset( &stage );
		while ( depth > 0 ) {
			char key[64];
			tok = COM_ParseExt( &p, qtrue );
			if ( !tok[0] && !p ) {
				break;
			}
			if ( tok[0] == '{' ) {
				if ( depth == 1 ) {
					PorterStageReset( &stage );
				}
				depth++;
				continue;
			}
			if ( tok[0] == '}' ) {
				if ( depth == 2 ) {
					PorterStageCommit( &glow, &stage, sawFilter );
				}
				depth--;
				continue;
			}
			Q_strncpyz( key, tok, sizeof( key ) );
			if ( !Q_stricmp( key, "surfaceparm" ) ) {
				char arg[64];
				PorterArg( &p, &depth, arg, (int)sizeof( arg ) );
				if ( !Q_stricmp( arg, "sky" ) ) {
					rank = 3;
				} else if ( !Q_stricmp( arg, "fog" ) || !Q_stricmp( arg, "water" ) ) {
					/* Fog and water sheets stay see-through. A solid skin
					   that only multiplies the lightmap does not. */
					cover = 1;
				} else if ( !Q_stricmp( arg, "nonsolid" ) ) {
					nonsolid = 1;
				}
			} else if ( !Q_stricmp( key, "skyparms" ) ) {
				rank = 3;
			} else if ( !Q_stricmp( key, "deformvertexes" ) ) {
				char arg[64];
				deform = 1;
				/* autoSprite2 shares a prefix with autoSprite. The argument
				   stays on this line. Wave and bulge deforms are not sprites. */
				if ( PorterLineArg( &p, arg, (int)sizeof( arg ) ) ) {
					if ( !Q_stricmp( arg, "autosprite2" ) ) {
						sprite = 2;
					} else if ( !Q_stricmp( arg, "autosprite" ) ) {
						sprite = 1;
					}
				}
			} else if ( !Q_stricmp( key, "tcmod" ) ) {
				char arg[64];
				PorterArg( &p, &depth, arg, (int)sizeof( arg ) );
				if ( !Q_stricmp( arg, "turb" ) ) {
					turb = 1;
				} else if ( depth == 2 && !Q_stricmp( arg, "scroll" ) ) {
					char a[32];
					char b[32];
					if ( PorterLineArg( &p, a, (int)sizeof( a ) ) && PorterLineArg( &p, b, (int)sizeof( b ) ) ) {
						stage.scroll[0] = (float)atof( a );
						stage.scroll[1] = (float)atof( b );
						stage.hasScroll = 1;
					}
				} else if ( depth == 2 && !Q_stricmp( arg, "scale" ) ) {
					char a[32];
					char b[32];
					if ( PorterLineArg( &p, a, (int)sizeof( a ) ) && PorterLineArg( &p, b, (int)sizeof( b ) ) ) {
						stage.scale[0] = (float)atof( a );
						stage.scale[1] = (float)atof( b );
						stage.hasScale = 1;
					}
				} else if ( depth == 2 && !Q_stricmp( arg, "stretch" ) ) {
					char func[32];
					char n0[32];
					char n1[32];
					char n2[32];
					char n3[32];
					int id;
					if ( PorterLineArg( &p, func, (int)sizeof( func ) ) &&
						PorterLineArg( &p, n0, (int)sizeof( n0 ) ) &&
						PorterLineArg( &p, n1, (int)sizeof( n1 ) ) &&
						PorterLineArg( &p, n2, (int)sizeof( n2 ) ) &&
						PorterLineArg( &p, n3, (int)sizeof( n3 ) ) &&
						( id = PorterWaveId( func ) ) != 0 ) {
						stage.stretch = id;
						stage.stretchBase = (float)atof( n0 );
						stage.stretchAmp = (float)atof( n1 );
						stage.stretchPhase = (float)atof( n2 );
						stage.stretchFreq = (float)atof( n3 );
					}
				}
			} else if ( !Q_stricmp( key, "rgbGen" ) ) {
				char kind[32];
				if ( PorterLineArg( &p, kind, (int)sizeof( kind ) ) && depth == 2 && !Q_stricmp( kind, "wave" ) ) {
					char func[32];
					char n0[32];
					char n1[32];
					char n2[32];
					char n3[32];
					int id;
					if ( PorterLineArg( &p, func, (int)sizeof( func ) ) &&
						PorterLineArg( &p, n0, (int)sizeof( n0 ) ) &&
						PorterLineArg( &p, n1, (int)sizeof( n1 ) ) &&
						PorterLineArg( &p, n2, (int)sizeof( n2 ) ) &&
						PorterLineArg( &p, n3, (int)sizeof( n3 ) ) &&
						( id = PorterWaveId( func ) ) != 0 ) {
						stage.wave = id;
						stage.waveBase = (float)atof( n0 );
						stage.waveAmp = (float)atof( n1 );
						stage.wavePhase = (float)atof( n2 );
						stage.waveFreq = (float)atof( n3 );
					}
				}
			} else if ( !Q_stricmp( key, "blendfunc" ) ) {
				char a[64];
				char b[64];
				int blend;
				PorterArg( &p, &depth, a, (int)sizeof( a ) );
				b[0] = '\0';
				if ( a[0] && Q_stricmp( a, "add" ) && Q_stricmp( a, "GL_add" ) && Q_stricmp( a, "filter" ) && Q_stricmp( a, "blend" ) ) {
					PorterArg( &p, &depth, b, (int)sizeof( b ) );
				}
				blend = PorterBlendRank( a, b );
				if ( blend == 0 ) {
					sawFilter = 1;
				}
				if ( !Q_stricmp( a, "blend" ) ||
					( PorterFactor( a, "GL_SRC_ALPHA", "src_alpha" ) &&
					  PorterFactor( b, "GL_ONE_MINUS_SRC_ALPHA", "one_minus_src_alpha" ) ) ) {
					sawSrcAlpha = 1;
				}
				if ( rank < 3 && blend > rank ) {
					rank = blend;
				}
				if ( depth == 2 && blend == 2 &&
					( !Q_stricmp( a, "add" ) || !Q_stricmp( a, "GL_add" ) ||
					  ( PorterFactor( a, "GL_ONE", "one" ) && PorterFactor( b, "GL_ONE", "one" ) ) ) ) {
					stage.additive = 1;
				}
			} else if ( !Q_stricmp( key, "alphafunc" ) ) {
				/* Cutout. A following lightmap filter must not turn the
				   grate into an opaque card. alphaFunc with no blend stays
				   opaque until a masked family exists. */
				char arg[64];
				PorterArg( &p, &depth, arg, (int)sizeof( arg ) );
				sawAlpha = 1;
			} else if ( !Q_stricmp( key, "map" ) || !Q_stricmp( key, "clampmap" ) ) {
				char arg[96];
				PorterArg( &p, &depth, arg, (int)sizeof( arg ) );
				PorterNoteImage( texture, (int)sizeof( texture ), &named, name, arg );
				if ( depth == 2 && arg[0] && arg[0] != '$' ) {
					Q_strncpyz( stage.image, arg, sizeof( stage.image ) );
					stage.clampTex = !Q_stricmp( key, "clampmap" );
				}
			} else if ( !Q_stricmp( key, "fogparms" ) ) {
				char *t;
				float color[3];
				float depthForOpaque = 0;
				int ok = 1;
				int vi;
				t = COM_ParseExt( &p, qfalse );
				if ( strcmp( t, "(" ) ) {
					ok = 0;
				}
				for ( vi = 0; ok && vi < 3; vi++ ) {
					t = COM_ParseExt( &p, qfalse );
					if ( !t[0] ) {
						ok = 0;
					} else {
						color[vi] = (float)atof( t );
					}
				}
				if ( ok ) {
					t = COM_ParseExt( &p, qfalse );
					if ( strcmp( t, ")" ) ) {
						ok = 0;
					}
				}
				if ( ok ) {
					t = COM_ParseExt( &p, qfalse );
					if ( !t[0] ) {
						ok = 0;
					} else {
						depthForOpaque = (float)atof( t );
					}
				}
				SkipRestOfLine( &p );
				if ( ok && !hasFog ) {
					hasFog = 1;
					fogColor[0] = color[0];
					fogColor[1] = color[1];
					fogColor[2] = color[2];
					fogDepth = depthForOpaque;
				}
			} else if ( !Q_stricmp( key, "animmap" ) ) {
				char arg[96];
				anim = 1;
				/* Frequency, then every frame on this line. A later frame can
				   be the surface (flame2) while frame 1 is the underlay. */
				PorterArg( &p, &depth, arg, (int)sizeof( arg ) );
				for ( ;; ) {
					char *frame = COM_ParseExt( &p, qfalse );
					if ( !frame[0] ) {
						break;
					}
					if ( frame[0] == '{' || frame[0] == '}' ) {
						if ( frame[0] == '{' ) {
							depth++;
						} else {
							depth--;
						}
						break;
					}
					PorterNoteImage( texture, (int)sizeof( texture ), &named, name, frame );
					if ( depth == 2 && frame[0] && frame[0] != '$' && frame[0] != '{' && frame[0] != '}' && !stage.image[0] ) {
						Q_strncpyz( stage.image, frame, sizeof( stage.image ) );
						stage.clampTex = 0;
					}
				}
			}
		}
		memset( &rec, 0, sizeof( rec ) );
		Q_strncpyz( rec.name, name, sizeof( rec.name ) );
		Q_strncpyz( rec.texture, texture, sizeof( rec.texture ) );
		/* A lightmap modulate is the surface. Earlier decorative blends
		   were sending the carved door to the see-through mesh, so the
		   atlas never reached it. A nonsolid alpha card such as
		   chapthroatooz stays see-through. Fog, water, sky, and cutout
		   grates stay see-through. The last additive pulse stays with the
		   solid surface. */
		{
			int keepGlow = sawFilter && !cover && !sawAlpha && !( nonsolid && sawSrcAlpha ) && rank > 0 && rank < 3;
			if ( keepGlow ) {
				rank = 0;
			} else {
				memset( &glow, 0, sizeof( glow ) );
			}
		}
		if ( cover && rank < 1 ) {
			rank = 1;
		}
		if ( sawAlpha && sawFilter && rank < 1 ) {
			rank = 1;
		}
		/* Ornate door face: lightmap, then GL_DST_COLOR GL_SRC_ALPHA with
		   alphaGen lightingSpecular. The product is texture * lightmap plus
		   a specular add, so a dark mask texel is still solid. The same
		   factor pair is the shiny-wall pattern on a lot of world surfaces;
		   only this face is forced, or those sections would move. */
		if ( !Q_stricmp( name, "textures/gothic_door/door02_i_ornate5_fin" ) ) {
			rank = 0;
		}
		PorterRankFamily( rank, rec.family, (int)sizeof( rec.family ) );
		PorterOddText( rec.odd, (int)sizeof( rec.odd ), deform, turb, anim );
		rec.hasFog = hasFog;
		rec.glow = glow;
		rec.sprite = sprite;
		/* Opaque lightmap slots already sample the atlas. What stays
		   see-through and still had a lightmap stage is a lit blend. */
		rec.lightBlend = ( sawFilter && rank >= 1 && rank < 3 ) ? 1 : 0;
		if ( hasFog ) {
			rec.fogColor[0] = fogColor[0];
			rec.fogColor[1] = fogColor[1];
			rec.fogColor[2] = fogColor[2];
			rec.fogDepth = fogDepth;
		}
		if ( !PorterAddShader( tab, count, cap, &rec ) ) {
			return 0;
		}
	}
	return 1;
}

static int PorterFindBsp( const porterMap_t *maps, int count, const char *wantName ) {
	char key[PORTER_NAME];
	char alt[PORTER_NAME];
	int i;
	int n = (int)strlen( wantName );
	if ( n <= 0 || n >= PORTER_NAME ) {
		return -1;
	}
	memcpy( key, wantName, (size_t)n + 1 );
	PorterLower( key );
	for ( i = 0; key[i]; i++ ) {
		if ( key[i] == '\\' ) {
			key[i] = '/';
		}
	}
	snprintf( alt, sizeof( alt ), "maps/%s", key );
	for ( i = 0; i < count; i++ ) {
		if ( maps[i].isMap ) {
			continue;
		}
		if ( strcmp( maps[i].name, key ) == 0 || strcmp( maps[i].name, alt ) == 0 ) {
			return i;
		}
	}
	return -1;
}

static void PorterStem( const char *zipName, char *out, int outLen ) {
	const char *slash = strrchr( zipName, '/' );
	const char *base = slash ? slash + 1 : zipName;
	PorterBase( base, out, outLen );
}

static void PorterJoin( char *out, int outLen, const char *dir, const char *file ) {
	size_t n = strlen( dir );
	int bare = ( n == 0 ) || dir[n - 1] == '/' || dir[n - 1] == '\\';
	if ( bare ) {
		snprintf( out, (size_t)outLen, "%s%s", dir, file );
	} else {
		snprintf( out, (size_t)outLen, "%s/%s", dir, file );
	}
}

static const char *PorterPakBase( const char *pakPath ) {
	const char *slash = strrchr( pakPath, '/' );
	const char *back = strrchr( pakPath, '\\' );
	if ( back && ( !slash || back > slash ) ) {
		slash = back;
	}
	if ( slash && slash[1] ) {
		return slash + 1;
	}
	return pakPath;
}

static int PorterPrimIsOpaque( const expPrim_t *prim ) {
	return strcmp( prim->family, "opaque" ) == 0;
}

static int PorterGlowSame( const porterGlow_t *a, const porterGlow_t *b ) {
	if ( !a->present && !b->present ) {
		return 1;
	}
	if ( !a->present || !b->present || a->clampTex != b->clampTex || a->wave != b->wave || a->stretch != b->stretch ) {
		return 0;
	}
	if ( strcmp( a->texture, b->texture ) != 0 ) {
		return 0;
	}
	if ( a->waveBase != b->waveBase || a->waveAmp != b->waveAmp || a->wavePhase != b->wavePhase || a->waveFreq != b->waveFreq ) {
		return 0;
	}
	if ( a->scroll[0] != b->scroll[0] || a->scroll[1] != b->scroll[1] ) {
		return 0;
	}
	if ( a->scale[0] != b->scale[0] || a->scale[1] != b->scale[1] ) {
		return 0;
	}
	if ( a->stretchBase != b->stretchBase || a->stretchAmp != b->stretchAmp || a->stretchPhase != b->stretchPhase || a->stretchFreq != b->stretchFreq ) {
		return 0;
	}
	return 1;
}

static int PorterSlotMatches( const expSlot_t *slot, const expPrim_t *prim, int wantOpaque ) {
	const char *tex = prim->texture[0] ? prim->texture : "(none)";
	int opaque = PorterPrimIsOpaque( prim );
	if ( !strcmp( prim->family, "sky" ) || ( wantOpaque ? !opaque : opaque ) ) {
		return 0;
	}
	if ( strcmp( tex, slot->texture ) != 0 || strcmp( prim->family, slot->family ) != 0 || !PorterGlowSame( &slot->glow, &prim->glow ) ) {
		return 0;
	}
	/* A flare quad and a lit grate must not share a slot with a plain surface. */
	if ( slot->sprite != prim->sprite || slot->lightBlend != prim->lightBlend ) {
		return 0;
	}
	return 1;
}

static int PorterReadAt( const porterBlob_t *bin, int off, const void *unused, int bytes, void *dst ) {
	(void)unused;
	if ( off < 0 || bytes < 0 || off > bin->n || bytes > bin->n - off ) {
		return 0;
	}
	memcpy( dst, bin->data + off, (size_t)bytes );
	return 1;
}

static void PorterSortIds( unsigned *ids, int n ) {
	int i;
	for ( i = 1; i < n; i++ ) {
		unsigned x = ids[i];
		int j = i;
		while ( j > 0 && ids[j - 1] > x ) {
			ids[j] = ids[j - 1];
			j--;
		}
		ids[j] = x;
	}
}

static int PorterIdRank( const unsigned *ids, int n, unsigned id ) {
	int i;
	for ( i = 0; i < n; i++ ) {
		if ( ids[i] == id ) {
			return i;
		}
	}
	return -1;
}

/* One quad per six indices, with its own center. Shared corners cannot hold
   two centers, so each quad gets four new vertices. Positions stay the baked
   corners: the solid triangle count does not change, and WPO moves them.
   The blob stores four planar VEC2 streams, which is how the glTF writer
   slices spriteOff. TEXCOORD_2 is (gltfX, gltfY) and TEXCOORD_3 is (gltfZ,
   radius or signed half). The material rebuilds local cm as
   (u2.x, u3.x, u2.y) * 100. */
static int PorterFillSpriteSlot( porterBlob_t *bin, const expMesh_t *mesh, expSlot_t *slot, const expPrim_t *prims, int *quads ) {
	static const int edgeVerts[6][2] = {
		{ 0, 1 }, { 0, 2 }, { 0, 3 }, { 1, 2 }, { 1, 3 }, { 2, 3 }
	};
	static const unsigned stamp[6] = { 0, 3, 1, 3, 2, 1 };
	int total = 0;
	int p;
	int hasLm = mesh->lmOff >= 0;
	int maxVerts;
	int used = 0;
	int idxN = 0;
	float *pos;
	float *nrm;
	float *uv;
	float *lm;
	float *spr;
	unsigned *idx;
	for ( p = 0; p < mesh->primCount; p++ ) {
		const expPrim_t *prim = &prims[mesh->prim0 + p];
		if ( !PorterSlotMatches( slot, prim, slot->opaque ) ) {
			continue;
		}
		total += prim->idxCount;
	}
	if ( total <= 0 ) {
		return 0;
	}
	maxVerts = total > 0 ? total : 1;
	pos = (float *)malloc( (size_t)maxVerts * 3 * sizeof( float ) );
	nrm = (float *)malloc( (size_t)maxVerts * 3 * sizeof( float ) );
	uv = (float *)malloc( (size_t)maxVerts * 2 * sizeof( float ) );
	lm = hasLm ? (float *)malloc( (size_t)maxVerts * 2 * sizeof( float ) ) : NULL;
	spr = (float *)malloc( (size_t)maxVerts * 8 * sizeof( float ) );
	idx = (unsigned *)malloc( (size_t)( total > 0 ? total : 1 ) * sizeof( unsigned ) );
	if ( !pos || !nrm || !uv || !spr || !idx || ( hasLm && !lm ) ) {
		free( pos );
		free( nrm );
		free( uv );
		free( lm );
		free( spr );
		free( idx );
		fprintf( stderr, "out of memory\n" );
		return -1;
	}
	slot->pmin[0] = slot->pmin[1] = slot->pmin[2] = 1e30f;
	slot->pmax[0] = slot->pmax[1] = slot->pmax[2] = -1e30f;
	for ( p = 0; p < mesh->primCount; p++ ) {
		const expPrim_t *prim = &prims[mesh->prim0 + p];
		int cursor = 0;
		if ( !PorterSlotMatches( slot, prim, slot->opaque ) ) {
			continue;
		}
		if ( prim->idxCount % 6 != 0 ) {
			fprintf( stderr, "sprite %s index count %d is not a set of quads\n", slot->texture, prim->idxCount );
		}
		while ( cursor + 2 < prim->idxCount ) {
			int group = ( prim->idxCount - cursor ) >= 6 ? 6 : 3;
			unsigned st[6];
			unsigned order[6];
			int nunique = 0;
			int t;
			int good;
			int base;
			float corner[6][3];
			float srcUv[6][2];
			float srcLm[6][2];
			float srcNrm[6][3];
			int a;
			if ( group == 3 && ( ( prim->idxCount - cursor ) % 3 ) != 0 ) {
				break;
			}
			memset( st, 0, sizeof( st ) );
			for ( t = 0; t < group; t++ ) {
				if ( !PorterReadAt( bin, prim->idxOff + ( cursor + t ) * (int)sizeof( unsigned ), NULL, (int)sizeof( unsigned ), &st[t] ) || st[t] >= (unsigned)mesh->verts ) {
					free( pos );
					free( nrm );
					free( uv );
					free( lm );
					free( spr );
					free( idx );
					fprintf( stderr, "sprite index is out of range\n" );
					return -1;
				}
				if ( PorterIdRank( order, nunique, st[t] ) < 0 ) {
					if ( nunique < 6 ) {
						order[nunique++] = st[t];
					}
				}
			}
			cursor += group;
			good = slot->sprite == 1 || slot->sprite == 2;
			if ( group != 6 || nunique != 4 ) {
				good = 0;
			}
			PorterSortIds( order, nunique );
			base = used;
			if ( used + ( nunique > 0 ? nunique : 1 ) > maxVerts || idxN + group > total ) {
				free( pos );
				free( nrm );
				free( uv );
				free( lm );
				free( spr );
				free( idx );
				fprintf( stderr, "sprite slot overflow\n" );
				return -1;
			}
			for ( t = 0; t < nunique; t++ ) {
				float xyz[3];
				float nrm3[3];
				float st2[2];
				float lm2[2];
				if ( !PorterReadAt( bin, mesh->posOff + (int)order[t] * 12, NULL, 12, xyz ) ||
					!PorterReadAt( bin, mesh->nrmOff + (int)order[t] * 12, NULL, 12, nrm3 ) ||
					!PorterReadAt( bin, mesh->uvOff + (int)order[t] * 8, NULL, 8, st2 ) ||
					( hasLm && !PorterReadAt( bin, mesh->lmOff + (int)order[t] * 8, NULL, 8, lm2 ) ) ) {
					free( pos );
					free( nrm );
					free( uv );
					free( lm );
					free( spr );
					free( idx );
					fprintf( stderr, "sprite vertex is out of range\n" );
					return -1;
				}
				memcpy( corner[t], xyz, sizeof( xyz ) );
				memcpy( srcNrm[t], nrm3, sizeof( nrm3 ) );
				memcpy( srcUv[t], st2, sizeof( st2 ) );
				if ( hasLm ) {
					memcpy( srcLm[t], lm2, sizeof( lm2 ) );
				}
			}
			if ( good && slot->sprite == 2 ) {
				/* Original tess order is the sorted vertex ids. Stored
				   triangles are A, C, B. Unswap before Quake's edge walk. */
				unsigned orig[6];
				int localOrig[6];
				float mid[2][3];
				float major[3];
				float lengths[2];
				int nums[2];
				int j;
				int k;
				orig[0] = st[0];
				orig[1] = st[2];
				orig[2] = st[1];
				orig[3] = st[3];
				orig[4] = st[5];
				orig[5] = st[4];
				for ( t = 0; t < 6; t++ ) {
					localOrig[t] = PorterIdRank( order, 4, orig[t] );
					if ( localOrig[t] < 0 ) {
						good = 0;
					}
				}
				nums[0] = nums[1] = 0;
				lengths[0] = lengths[1] = 1e30f;
				if ( good ) {
					for ( j = 0; j < 6; j++ ) {
						float delta[3];
						float len;
						delta[0] = corner[edgeVerts[j][0]][0] - corner[edgeVerts[j][1]][0];
						delta[1] = corner[edgeVerts[j][0]][1] - corner[edgeVerts[j][1]][1];
						delta[2] = corner[edgeVerts[j][0]][2] - corner[edgeVerts[j][1]][2];
						len = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2];
						if ( len < lengths[0] ) {
							nums[1] = nums[0];
							lengths[1] = lengths[0];
							nums[0] = j;
							lengths[0] = len;
						} else if ( len < lengths[1] ) {
							nums[1] = j;
							lengths[1] = len;
						}
					}
					for ( j = 0; j < 2; j++ ) {
						int e0 = edgeVerts[nums[j]][0];
						int e1 = edgeVerts[nums[j]][1];
						mid[j][0] = 0.5f * ( corner[e0][0] + corner[e1][0] );
						mid[j][1] = 0.5f * ( corner[e0][1] + corner[e1][1] );
						mid[j][2] = 0.5f * ( corner[e0][2] + corner[e1][2] );
					}
					major[0] = mid[1][0] - mid[0][0];
					major[1] = mid[1][1] - mid[0][1];
					major[2] = mid[1][2] - mid[0][2];
					for ( t = 0; t < 4; t++ ) {
						float *s = spr + ( base + t ) * 8;
						s[0] = corner[t][0];
						s[1] = corner[t][1];
						s[2] = corner[t][2];
						s[3] = 0.0f;
						s[4] = major[0];
						s[5] = major[1];
						s[6] = major[2];
						s[7] = 0.0f;
					}
					for ( j = 0; j < 2; j++ ) {
						int e0 = edgeVerts[nums[j]][0];
						int e1 = edgeVerts[nums[j]][1];
						float half = 0.5f * sqrtf( lengths[j] );
						int found = 0;
						float s0;
						float s1;
						for ( k = 0; k < 5; k++ ) {
							if ( localOrig[k] == e0 && localOrig[k + 1] == e1 ) {
								found = 1;
								break;
							}
						}
						s0 = found ? -half : half;
						s1 = found ? half : -half;
						spr[( base + e0 ) * 8 + 0] = mid[j][0];
						spr[( base + e0 ) * 8 + 1] = mid[j][1];
						spr[( base + e0 ) * 8 + 2] = mid[j][2];
						spr[( base + e0 ) * 8 + 3] = s0;
						spr[( base + e1 ) * 8 + 0] = mid[j][0];
						spr[( base + e1 ) * 8 + 1] = mid[j][1];
						spr[( base + e1 ) * 8 + 2] = mid[j][2];
						spr[( base + e1 ) * 8 + 3] = s1;
					}
				}
			}
			for ( t = 0; t < nunique; t++ ) {
				int dst = base + t;
				float *s = spr + dst * 8;
				memcpy( pos + dst * 3, corner[t], 12 );
				memcpy( nrm + dst * 3, srcNrm[t], 12 );
				if ( good && slot->sprite == 1 ) {
					static const float stampUv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
					uv[dst * 2] = stampUv[t][0];
					uv[dst * 2 + 1] = stampUv[t][1];
				} else {
					uv[dst * 2] = srcUv[t][0];
					uv[dst * 2 + 1] = srcUv[t][1];
				}
				if ( hasLm ) {
					lm[dst * 2] = srcLm[t][0];
					lm[dst * 2 + 1] = srcLm[t][1];
				}
				if ( !( good && slot->sprite == 2 ) ) {
					float center[3];
					float radius = 0.0f;
					if ( good && slot->sprite == 1 ) {
						center[0] = 0.25f * ( corner[0][0] + corner[1][0] + corner[2][0] + corner[3][0] );
						center[1] = 0.25f * ( corner[0][1] + corner[1][1] + corner[2][1] + corner[3][1] );
						center[2] = 0.25f * ( corner[0][2] + corner[1][2] + corner[2][2] + corner[3][2] );
						{
							float dx = corner[0][0] - center[0];
							float dy = corner[0][1] - center[1];
							float dz = corner[0][2] - center[2];
							radius = sqrtf( dx * dx + dy * dy + dz * dz ) * 0.70710678f;
						}
					} else {
						center[0] = corner[t][0];
						center[1] = corner[t][1];
						center[2] = corner[t][2];
					}
					s[0] = center[0];
					s[1] = center[1];
					s[2] = center[2];
					s[3] = radius;
					s[4] = s[5] = s[6] = s[7] = 0.0f;
				}
				for ( a = 0; a < 3; a++ ) {
					if ( pos[dst * 3 + a] < slot->pmin[a] ) {
						slot->pmin[a] = pos[dst * 3 + a];
					}
					if ( pos[dst * 3 + a] > slot->pmax[a] ) {
						slot->pmax[a] = pos[dst * 3 + a];
					}
				}
			}
			used += nunique;
			if ( good && slot->sprite == 1 ) {
				for ( t = 0; t < 6; t++ ) {
					idx[idxN++] = (unsigned)( base + stamp[t] );
				}
				if ( quads ) {
					( *quads )++;
				}
			} else {
				for ( t = 0; t < group; t++ ) {
					int rank = PorterIdRank( order, nunique, st[t] );
					if ( rank < 0 || rank >= nunique ) {
						free( pos );
						free( nrm );
						free( uv );
						free( lm );
						free( spr );
						free( idx );
						fprintf( stderr, "sprite index remap failed\n" );
						return -1;
					}
					idx[idxN++] = (unsigned)( base + rank );
				}
				if ( good && quads ) {
					( *quads )++;
				}
			}
		}
	}
	if ( used <= 0 || idxN <= 0 ) {
		free( pos );
		free( nrm );
		free( uv );
		free( lm );
		free( spr );
		free( idx );
		return 0;
	}
	slot->verts = used;
	slot->idxCount = idxN;
	slot->posOff = PorterBlobAdd( bin, pos, used * 12 );
	slot->nrmOff = PorterBlobAdd( bin, nrm, used * 12 );
	slot->uvOff = PorterBlobAdd( bin, uv, used * 8 );
	slot->lmOff = hasLm ? PorterBlobAdd( bin, lm, used * 8 ) : -1;
	{
		/* spr[] is interleaved per vertex. The writer emits four planar
		   VEC2 views of verts*8 bytes each. */
		float *planar = (float *)malloc( (size_t)used * 8 * sizeof( float ) );
		int v;
		if ( !planar ) {
			free( pos );
			free( nrm );
			free( uv );
			free( lm );
			free( spr );
			free( idx );
			fprintf( stderr, "out of memory\n" );
			return -1;
		}
		for ( v = 0; v < used; v++ ) {
			const float *s = spr + v * 8;
			int ch;
			for ( ch = 0; ch < 4; ch++ ) {
				planar[( ch * used + v ) * 2] = s[ch * 2];
				planar[( ch * used + v ) * 2 + 1] = s[ch * 2 + 1];
			}
		}
		slot->spriteOff = PorterBlobAdd( bin, planar, used * 32 );
		free( planar );
	}
	slot->idxOff = PorterBlobAdd( bin, idx, idxN * (int)sizeof( unsigned ) );
	free( pos );
	free( nrm );
	free( uv );
	free( lm );
	free( spr );
	free( idx );
	if ( slot->posOff < 0 || slot->nrmOff < 0 || slot->uvOff < 0 || slot->spriteOff < 0 || slot->idxOff < 0 || ( hasLm && slot->lmOff < 0 ) ) {
		fprintf( stderr, "out of memory\n" );
		return -1;
	}
	return 1;
}

/* One glTF primitive per texture. Vertices are compacted so Interchange does not copy the whole model into every section. */
static int PorterBuildSlots( porterBlob_t *bin, const expMesh_t *meshes, int numMeshes, const expPrim_t *prims, expSlot_t *slots, int maxSlots, int *outCount ) {
	int mi;
	int part;
	int spriteQuads = 0;
	int lightBlendSlots = 0;
	int s;
	*outCount = 0;
	for ( mi = 0; mi < numMeshes; mi++ ) {
		for ( part = 0; part < 2; part++ ) {
			int wantOpaque = part == 0;
			int begin = *outCount;
			int p;
			int s;
			for ( p = 0; p < meshes[mi].primCount; p++ ) {
				const expPrim_t *prim = &prims[meshes[mi].prim0 + p];
				const char *tex = prim->texture[0] ? prim->texture : "(none)";
				int found = 0;
				if ( !strcmp( prim->family, "sky" ) ) {
					continue;
				}
				if ( wantOpaque ? !PorterPrimIsOpaque( prim ) : PorterPrimIsOpaque( prim ) ) {
					continue;
				}
				for ( s = begin; s < *outCount; s++ ) {
					if ( PorterSlotMatches( &slots[s], prim, wantOpaque ) ) {
						found = 1;
						break;
					}
				}
				if ( found ) {
					continue;
				}
				if ( *outCount >= maxSlots ) {
					fprintf( stderr, "too many texture slots\n" );
					return 0;
				}
				memset( &slots[*outCount], 0, sizeof( slots[*outCount] ) );
				slots[*outCount].mesh = mi;
				slots[*outCount].opaque = wantOpaque;
				Q_strncpyz( slots[*outCount].texture, tex, sizeof( slots[*outCount].texture ) );
				Q_strncpyz( slots[*outCount].family, prim->family, sizeof( slots[*outCount].family ) );
				slots[*outCount].glow = prim->glow;
				slots[*outCount].glow.uri[0] = '\0';
				slots[*outCount].sprite = prim->sprite;
				slots[*outCount].lightBlend = prim->lightBlend;
				slots[*outCount].vertexLit = prim->vertexLit;
				slots[*outCount].spriteOff = -1;
				slots[*outCount].colorOff = -1;
				( *outCount )++;
			}
			for ( s = begin; s < *outCount; s++ ) {
				expSlot_t *slot = &slots[s];
				int verts = meshes[mi].verts;
				int filled;
				if ( slot->sprite ) {
					filled = PorterFillSpriteSlot( bin, &meshes[mi], slot, prims, &spriteQuads );
					if ( filled < 0 ) {
						return 0;
					}
					if ( !filled ) {
						memmove( &slots[s], &slots[s + 1], (size_t)( *outCount - s - 1 ) * sizeof( *slots ) );
						( *outCount )--;
						s--;
					}
					continue;
				}
				int *remap;
				int used = 0;
				int total = 0;
				int v;
				float *pos;
				float *nrm;
				float *uv;
				float *lm;
				unsigned char *color;
				unsigned *idx;
				const unsigned char *posSrc;
				const unsigned char *nrmSrc;
				const unsigned char *uvSrc;
				const unsigned char *lmSrc;
				const unsigned char *colorSrc;
				int hasLm = meshes[mi].lmOff >= 0;
				int hasColor = meshes[mi].colorOff >= 0;
				remap = (int *)malloc( (size_t)( verts > 0 ? verts : 1 ) * sizeof( int ) );
				if ( !remap ) {
					fprintf( stderr, "out of memory\n" );
					return 0;
				}
				for ( v = 0; v < verts; v++ ) {
					remap[v] = -1;
				}
				for ( p = 0; p < meshes[mi].primCount; p++ ) {
					const expPrim_t *prim = &prims[meshes[mi].prim0 + p];
					int t;
					if ( !PorterSlotMatches( slot, prim, wantOpaque ) ) {
						continue;
					}
					if ( !prim->vertexLit ) {
						slot->vertexLit = 0;
					}
					total += prim->idxCount;
					for ( t = 0; t < prim->idxCount; t++ ) {
						unsigned id;
						memcpy( &id, bin->data + prim->idxOff + t * (int)sizeof( unsigned ), sizeof( id ) );
						if ( id >= (unsigned)verts ) {
							free( remap );
							fprintf( stderr, "texture slot index is out of range\n" );
							return 0;
						}
						if ( remap[id] < 0 ) {
							remap[id] = used++;
						}
					}
				}
				if ( used <= 0 || total <= 0 ) {
					free( remap );
					memmove( &slots[s], &slots[s + 1], (size_t)( *outCount - s - 1 ) * sizeof( *slots ) );
					( *outCount )--;
					s--;
					continue;
				}
				pos = (float *)malloc( (size_t)used * 3 * sizeof( float ) );
				nrm = (float *)malloc( (size_t)used * 3 * sizeof( float ) );
				uv = (float *)malloc( (size_t)used * 2 * sizeof( float ) );
				lm = hasLm ? (float *)malloc( (size_t)used * 2 * sizeof( float ) ) : NULL;
				color = (unsigned char *)malloc( (size_t)( used > 0 ? used : 1 ) * 4 );
				idx = (unsigned *)malloc( (size_t)total * sizeof( unsigned ) );
				if ( !pos || !nrm || !uv || !color || !idx || ( hasLm && !lm ) ) {
					free( pos );
					free( nrm );
					free( uv );
					free( lm );
					free( color );
					free( idx );
					free( remap );
					fprintf( stderr, "out of memory\n" );
					return 0;
				}
				posSrc = bin->data + meshes[mi].posOff;
				nrmSrc = bin->data + meshes[mi].nrmOff;
				uvSrc = bin->data + meshes[mi].uvOff;
				lmSrc = hasLm ? bin->data + meshes[mi].lmOff : NULL;
				colorSrc = hasColor ? bin->data + meshes[mi].colorOff : NULL;
				slot->pmin[0] = slot->pmin[1] = slot->pmin[2] = 1e30f;
				slot->pmax[0] = slot->pmax[1] = slot->pmax[2] = -1e30f;
				for ( v = 0; v < verts; v++ ) {
					int dst;
					int a;
					if ( remap[v] < 0 ) {
						continue;
					}
					dst = remap[v];
					memcpy( pos + dst * 3, posSrc + v * 12, 12 );
					memcpy( nrm + dst * 3, nrmSrc + v * 12, 12 );
					memcpy( uv + dst * 2, uvSrc + v * 8, 8 );
					if ( hasLm ) {
						memcpy( lm + dst * 2, lmSrc + v * 8, 8 );
					}
					if ( colorSrc ) {
						memcpy( color + dst * 4, colorSrc + v * 4, 4 );
					} else {
						color[dst * 4 + 0] = 255;
						color[dst * 4 + 1] = 255;
						color[dst * 4 + 2] = 255;
						color[dst * 4 + 3] = 255;
					}
					for ( a = 0; a < 3; a++ ) {
						if ( pos[dst * 3 + a] < slot->pmin[a] ) {
							slot->pmin[a] = pos[dst * 3 + a];
						}
						if ( pos[dst * 3 + a] > slot->pmax[a] ) {
							slot->pmax[a] = pos[dst * 3 + a];
						}
					}
				}
				total = 0;
				for ( p = 0; p < meshes[mi].primCount; p++ ) {
					const expPrim_t *prim = &prims[meshes[mi].prim0 + p];
					int t;
					if ( !PorterSlotMatches( slot, prim, wantOpaque ) ) {
						continue;
					}
					for ( t = 0; t < prim->idxCount; t++ ) {
						unsigned id;
						memcpy( &id, bin->data + prim->idxOff + t * (int)sizeof( unsigned ), sizeof( id ) );
						idx[total++] = (unsigned)remap[id];
					}
				}
				slot->verts = used;
				slot->idxCount = total;
				slot->posOff = PorterBlobAdd( bin, pos, used * 12 );
				slot->nrmOff = PorterBlobAdd( bin, nrm, used * 12 );
				slot->uvOff = PorterBlobAdd( bin, uv, used * 8 );
				slot->lmOff = hasLm ? PorterBlobAdd( bin, lm, used * 8 ) : -1;
				slot->colorOff = PorterBlobAdd( bin, color, used * 4 );
				slot->idxOff = PorterBlobAdd( bin, idx, total * (int)sizeof( unsigned ) );
				free( pos );
				free( nrm );
				free( uv );
				free( lm );
				free( color );
				free( idx );
				free( remap );
				if ( slot->posOff < 0 || slot->nrmOff < 0 || slot->uvOff < 0 || slot->lmOff < -1 || ( hasLm && slot->lmOff < 0 ) || slot->colorOff < 0 || slot->idxOff < 0 ) {
					fprintf( stderr, "out of memory\n" );
					return 0;
				}
			}
		}
	}
	for ( s = 0; s < *outCount; s++ ) {
		if ( slots[s].lightBlend ) {
			lightBlendSlots++;
		}
	}
	printf( "sprite quads %d\n", spriteQuads );
	printf( "lightblend slots %d\n", lightBlendSlots );
	{
		int vertexSlots = 0;
		for ( s = 0; s < *outCount; s++ ) {
			if ( slots[s].vertexLit ) {
				vertexSlots++;
			}
		}
		printf( "vertexlit slots %d\n", vertexSlots );
	}
	return 1;
}

static int PorterEnsureParent( const char *filePath ) {
	char buf[520];
	int i;
	int n = (int)strlen( filePath );
	if ( n <= 0 || n >= (int)sizeof( buf ) ) {
		return 0;
	}
	memcpy( buf, filePath, (size_t)n + 1 );
	for ( i = 1; i < n; i++ ) {
		if ( buf[i] == '/' || buf[i] == '\\' ) {
			buf[i] = '\0';
			_mkdir( buf );
			buf[i] = '\\';
		}
	}
	return 1;
}

/* Shader scripts name a .tga that pak0 often stores as .jpg. Try the named file, then the other picture suffixes. */
static int PorterLoadTexture( FILE *fp, const char *texture, porterMap_t *out ) {
	char base[PORTER_NAME];
	char stem[PORTER_NAME];
	char want[PORTER_NAME];
	char err[80];
	int skins = 0;
	int n = 0;
	int i;
	static const char *exts[] = { ".tga", ".jpg", ".jpeg", ".png" };
	if ( !texture || !texture[0] || !strcmp( texture, "(none)" ) ) {
		return 0;
	}
	for ( ; texture[n] && n < PORTER_NAME - 1; n++ ) {
		char c = texture[n] == '\\' ? '/' : texture[n];
		base[n] = (char)tolower( (unsigned char)c );
	}
	base[n] = '\0';
	Q_strncpyz( stem, base, sizeof( stem ) );
	if ( PorterEnds( base, ".tga" ) || PorterEnds( base, ".jpg" ) || PorterEnds( base, ".jpeg" ) || PorterEnds( base, ".png" ) ) {
		char *dot = strrchr( stem, '.' );
		if ( dot ) {
			*dot = '\0';
		}
		skins = 0;
		if ( ReadNamed( fp, base, NULL, out, NULL, 0, &skins, err, (int)sizeof( err ) ) ) {
			return 1;
		}
	}
	n = (int)strlen( stem );
	for ( i = 0; i < 4; i++ ) {
		if ( n + (int)strlen( exts[i] ) >= PORTER_NAME ) {
			continue;
		}
		snprintf( want, sizeof( want ), "%s%s", stem, exts[i] );
		if ( strcmp( want, base ) == 0 ) {
			continue;
		}
		skins = 0;
		if ( ReadNamed( fp, want, NULL, out, NULL, 0, &skins, err, (int)sizeof( err ) ) ) {
			return 1;
		}
	}
	return 0;
}

static uint32_t PorterCrc32( const unsigned char *data, int len ) {
	uint32_t crc = 0xffffffffu;
	int i;
	for ( i = 0; i < len; i++ ) {
		int bit;
		crc ^= data[i];
		for ( bit = 0; bit < 8; bit++ ) {
			uint32_t mask = (uint32_t)-(int)( crc & 1u );
			crc = ( crc >> 1 ) ^ ( 0xedb88320u & mask );
		}
	}
	return crc ^ 0xffffffffu;
}

static int PorterPngChunk( FILE *out, const char type[4], const unsigned char *data, int len ) {
	unsigned char lenb[4];
	unsigned char crcb[4];
	unsigned char *buf;
	uint32_t crc;
	int ok;
	buf = (unsigned char *)malloc( (size_t)len + 4 );
	if ( !buf ) {
		return 0;
	}
	lenb[0] = (unsigned char)( ( len >> 24 ) & 255 );
	lenb[1] = (unsigned char)( ( len >> 16 ) & 255 );
	lenb[2] = (unsigned char)( ( len >> 8 ) & 255 );
	lenb[3] = (unsigned char)( len & 255 );
	memcpy( buf, type, 4 );
	if ( len > 0 ) {
		memcpy( buf + 4, data, (size_t)len );
	}
	crc = PorterCrc32( buf, len + 4 );
	crcb[0] = (unsigned char)( ( crc >> 24 ) & 255 );
	crcb[1] = (unsigned char)( ( crc >> 16 ) & 255 );
	crcb[2] = (unsigned char)( ( crc >> 8 ) & 255 );
	crcb[3] = (unsigned char)( crc & 255 );
	ok = fwrite( lenb, 1, 4, out ) == 4 && fwrite( buf, 1, (size_t)len + 4, out ) == (size_t)len + 4 && fwrite( crcb, 1, 4, out ) == 4;
	free( buf );
	return ok;
}

/* glTF images are PNG or JPEG. Store the pixels uncompressed inside a zlib wrapper. */
static int PorterWritePng( const char *path, const unsigned char *rgba, int w, int h ) {
	static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	unsigned char ihdr[13];
	unsigned char *rows = NULL;
	unsigned char *z = NULL;
	int stride = w * 4;
	int rawLen = h * ( stride + 1 );
	int zLen = 0;
	int y;
	int src;
	int dst;
	int blocks;
	uint32_t a = 1;
	uint32_t b = 0;
	FILE *out;
	int ok = 0;
	if ( w <= 0 || h <= 0 ) {
		return 0;
	}
	rows = (unsigned char *)malloc( (size_t)rawLen );
	if ( !rows ) {
		return 0;
	}
	for ( y = 0; y < h; y++ ) {
		rows[y * ( stride + 1 )] = 0;
		memcpy( rows + y * ( stride + 1 ) + 1, rgba + (size_t)y * stride, (size_t)stride );
	}
	blocks = rawLen == 0 ? 1 : ( rawLen + 65534 ) / 65535;
	z = (unsigned char *)malloc( (size_t)( 2 + blocks * 5 + rawLen + 4 ) );
	if ( !z ) {
		free( rows );
		return 0;
	}
	z[0] = 0x78;
	z[1] = 0x01;
	dst = 2;
	src = 0;
	if ( rawLen == 0 ) {
		z[dst++] = 1;
		z[dst++] = 0;
		z[dst++] = 0;
		z[dst++] = 0xff;
		z[dst++] = 0xff;
	}
	while ( src < rawLen ) {
		int n = rawLen - src;
		int final;
		if ( n > 65535 ) {
			n = 65535;
		}
		final = src + n >= rawLen;
		z[dst++] = (unsigned char)( final ? 1 : 0 );
		z[dst++] = (unsigned char)( n & 255 );
		z[dst++] = (unsigned char)( ( n >> 8 ) & 255 );
		z[dst++] = (unsigned char)( ( ~n ) & 255 );
		z[dst++] = (unsigned char)( ( ( ~n ) >> 8 ) & 255 );
		memcpy( z + dst, rows + src, (size_t)n );
		dst += n;
		src += n;
	}
	for ( src = 0; src < rawLen; src++ ) {
		a += rows[src];
		if ( a >= 65521 ) {
			a -= 65521;
		}
		b += a;
		b %= 65521;
	}
	z[dst++] = (unsigned char)( ( b >> 8 ) & 255 );
	z[dst++] = (unsigned char)( b & 255 );
	z[dst++] = (unsigned char)( ( a >> 8 ) & 255 );
	z[dst++] = (unsigned char)( a & 255 );
	zLen = dst;
	ihdr[0] = (unsigned char)( ( w >> 24 ) & 255 );
	ihdr[1] = (unsigned char)( ( w >> 16 ) & 255 );
	ihdr[2] = (unsigned char)( ( w >> 8 ) & 255 );
	ihdr[3] = (unsigned char)( w & 255 );
	ihdr[4] = (unsigned char)( ( h >> 24 ) & 255 );
	ihdr[5] = (unsigned char)( ( h >> 16 ) & 255 );
	ihdr[6] = (unsigned char)( ( h >> 8 ) & 255 );
	ihdr[7] = (unsigned char)( h & 255 );
	ihdr[8] = 8;
	ihdr[9] = 6;
	ihdr[10] = 0;
	ihdr[11] = 0;
	ihdr[12] = 0;
	out = fopen( path, "wb" );
	if ( out ) {
		ok = fwrite( sig, 1, 8, out ) == 8 && PorterPngChunk( out, "IHDR", ihdr, 13 ) && PorterPngChunk( out, "IDAT", z, zLen ) && PorterPngChunk( out, "IEND", NULL, 0 );
		fclose( out );
	}
	free( rows );
	free( z );
	return ok;
}

static void PorterPutPixel( unsigned char *rgba, int index, const unsigned char *bgr, int pixelBytes ) {
	rgba[index * 4] = bgr[2];
	rgba[index * 4 + 1] = bgr[1];
	rgba[index * 4 + 2] = bgr[0];
	rgba[index * 4 + 3] = pixelBytes == 4 ? bgr[3] : 255;
}

/* Uncompressed and RLE truecolor. Row 0 of the result is the top. */
static unsigned char *PorterDecodeTga( const unsigned char *raw, int size, int *outW, int *outH ) {
	int idLen;
	int type;
	int bpp;
	int desc;
	int width;
	int height;
	int pixelBytes;
	int top;
	int total;
	int written = 0;
	const unsigned char *p;
	const unsigned char *end;
	unsigned char *rgba;
	if ( size < 18 || raw[1] != 0 ) {
		return NULL;
	}
	idLen = raw[0];
	type = raw[2];
	if ( type != 2 && type != 10 ) {
		return NULL;
	}
	width = raw[12] | ( raw[13] << 8 );
	height = raw[14] | ( raw[15] << 8 );
	bpp = raw[16];
	desc = raw[17];
	if ( ( desc & 0x10 ) || width <= 0 || height <= 0 || width > 4096 || height > 4096 ) {
		return NULL;
	}
	if ( bpp != 24 && bpp != 32 ) {
		return NULL;
	}
	pixelBytes = bpp / 8;
	if ( 18 + idLen > size ) {
		return NULL;
	}
	p = raw + 18 + idLen;
	end = raw + size;
	total = width * height;
	rgba = (unsigned char *)malloc( (size_t)total * 4 );
	if ( !rgba ) {
		return NULL;
	}
	top = ( desc & 0x20 ) != 0;
	if ( type == 2 ) {
		if ( end - p < (ptrdiff_t)total * pixelBytes ) {
			free( rgba );
			return NULL;
		}
	}
	while ( written < total ) {
		int run = 1;
		int repeat = 0;
		int i;
		unsigned char pixel[4];
		if ( type == 10 ) {
			int header;
			if ( p >= end ) {
				free( rgba );
				return NULL;
			}
			header = *p++;
			run = ( header & 0x7f ) + 1;
			repeat = ( header & 0x80 ) != 0;
			if ( written + run > total ) {
				free( rgba );
				return NULL;
			}
		} else {
			run = total - written;
		}
		if ( repeat ) {
			if ( end - p < pixelBytes ) {
				free( rgba );
				return NULL;
			}
			memcpy( pixel, p, (size_t)pixelBytes );
			p += pixelBytes;
		}
		for ( i = 0; i < run; i++ ) {
			int fileY = written / width;
			int fileX = written % width;
			int y = top ? fileY : height - 1 - fileY;
			if ( !repeat ) {
				if ( end - p < pixelBytes ) {
					free( rgba );
					return NULL;
				}
				memcpy( pixel, p, (size_t)pixelBytes );
				p += pixelBytes;
			}
			PorterPutPixel( rgba, y * width + fileX, pixel, pixelBytes );
			written++;
		}
	}
	*outW = width;
	*outH = height;
	return rgba;
}

/* Copy one pak picture beside the glTF. TGA is rewritten as PNG. A missing file leaves uri empty. */
static int PorterStoreImage( FILE *fp, const char *outDir, const char *texture, char *uri, int uriLen ) {
	porterMap_t file;
	unsigned char *raw;
	char err[120];
	char dirPath[520];
	char full[520];
	int size = 0;
	int k;
	FILE *out;
	uri[0] = '\0';
	if ( !texture || !texture[0] || texture[0] == '$' || !strcmp( texture, "(none)" ) ) {
		return 0;
	}
	if ( !PorterLoadTexture( fp, texture, &file ) ) {
		return 0;
	}
	raw = Extract( fp, &file, &size, err, (int)sizeof( err ) );
	if ( !raw ) {
		return 0;
	}
	{
		char stored[PORTER_NAME];
		unsigned char *rgba = NULL;
		int tw = 0;
		int th = 0;
		int isTga;
		Q_strncpyz( stored, file.name, sizeof( stored ) );
		isTga = PorterEnds( stored, ".tga" );
		if ( isTga ) {
			rgba = PorterDecodeTga( raw, size, &tw, &th );
			free( raw );
			raw = NULL;
			if ( !rgba || (int)strlen( stored ) < 4 ) {
				free( rgba );
				return 0;
			}
			memcpy( stored + strlen( stored ) - 4, ".png", 5 );
		}
		PorterJoin( dirPath, (int)sizeof( dirPath ), outDir, "tex" );
		if ( (int)strlen( dirPath ) + 1 + (int)strlen( stored ) + 1 >= (int)sizeof( full ) ) {
			free( raw );
			free( rgba );
			return 0;
		}
		snprintf( full, sizeof( full ), "%s/%s", dirPath, stored );
		for ( k = 0; full[k]; k++ ) {
			if ( full[k] == '/' ) {
				full[k] = '\\';
			}
		}
		PorterEnsureParent( full );
		if ( isTga ) {
			if ( !PorterWritePng( full, rgba, tw, th ) ) {
				free( rgba );
				return 0;
			}
			free( rgba );
		} else {
			out = fopen( full, "wb" );
			if ( !out || fwrite( raw, 1, (size_t)size, out ) != (size_t)size ) {
				if ( out ) {
					fclose( out );
				}
				free( raw );
				return 0;
			}
			fclose( out );
			free( raw );
		}
		snprintf( uri, (size_t)uriLen, "tex/%s", stored );
		return 1;
	}
}

/* Copy the pak bytes beside the glTF. A missing file leaves the slot gray and does not fail the export. */
static void PorterExtractAlbedo( FILE *fp, const char *outDir, expSlot_t *slots, int nslots, int *ok, int *miss ) {
	int s;
	*ok = 0;
	*miss = 0;
	for ( s = 0; s < nslots; s++ ) {
		slots[s].uri[0] = '\0';
		if ( slots[s].verts <= 0 ) {
			continue;
		}
		if ( !PorterStoreImage( fp, outDir, slots[s].texture, slots[s].uri, (int)sizeof( slots[s].uri ) ) ) {
			( *miss )++;
			continue;
		}
		( *ok )++;
	}
}

static void PorterExtractGlow( FILE *fp, const char *outDir, expSlot_t *slots, int nslots, int *ok, int *miss ) {
	int s;
	*ok = 0;
	*miss = 0;
	for ( s = 0; s < nslots; s++ ) {
		slots[s].glow.uri[0] = '\0';
		if ( !slots[s].glow.present || slots[s].verts <= 0 ) {
			continue;
		}
		if ( !PorterStoreImage( fp, outDir, slots[s].glow.texture, slots[s].glow.uri, (int)sizeof( slots[s].glow.uri ) ) ) {
			( *miss )++;
			continue;
		}
		( *ok )++;
	}
}

typedef struct expSky_s {
	int	present;
	char	texture[96];
	char	uri[160];
	int	posOff;
	int	nrmOff;
	int	uvOff;
	int	idxOff;
	int	verts;
	int	idxCount;
	float	pmin[3];
	float	pmax[3];
} expSky_t;

/* A sphere just outside the world. Sky brush faces are left out of the level mesh, so the dome shows through those openings. */
static int PorterBuildSky( porterBlob_t *bin, FILE *fp, const char *outDir, const expMesh_t *meshes, int numMeshes, const expPrim_t *prims, int numPrims, expSky_t *sky, int *imageOk, int *imageMiss ) {
	int p;
	int mi;
	int stacks = 16;
	int slices = 24;
	int stack;
	int slice;
	int vertCount;
	int idxCount;
	float center[3];
	float radius;
	float *pos;
	float *nrm;
	float *uv;
	unsigned *idx;
	int n = 0;
	memset( sky, 0, sizeof( *sky ) );
	for ( p = 0; p < numPrims; p++ ) {
		if ( !strcmp( prims[p].family, "sky" ) && prims[p].texture[0] ) {
			Q_strncpyz( sky->texture, prims[p].texture, sizeof( sky->texture ) );
			break;
		}
	}
	if ( !sky->texture[0] ) {
		return 1;
	}
	center[0] = center[1] = center[2] = 0;
	radius = 0;
	for ( mi = 0; mi < numMeshes; mi++ ) {
		const unsigned char *src;
		int v;
		if ( meshes[mi].modelIndex != 0 || meshes[mi].verts <= 0 ) {
			continue;
		}
		src = bin->data + meshes[mi].posOff;
		for ( v = 0; v < meshes[mi].verts; v++ ) {
			float xyz[3];
			int a;
			memcpy( xyz, src + v * 12, 12 );
			for ( a = 0; a < 3; a++ ) {
				if ( n == 0 || xyz[a] < sky->pmin[a] ) {
					sky->pmin[a] = xyz[a];
				}
				if ( n == 0 || xyz[a] > sky->pmax[a] ) {
					sky->pmax[a] = xyz[a];
				}
			}
			n++;
		}
	}
	if ( n <= 0 ) {
		return 1;
	}
	for ( p = 0; p < 3; p++ ) {
		float reach;
		center[p] = ( sky->pmin[p] + sky->pmax[p] ) * 0.5f;
		reach = sky->pmax[p] - center[p];
		radius += reach * reach;
	}
	radius = sqrtf( radius ) * 1.05f;
	if ( radius < 1.0f ) {
		return 1;
	}
	vertCount = ( stacks + 1 ) * ( slices + 1 );
	idxCount = stacks * slices * 6;
	pos = (float *)malloc( (size_t)vertCount * 3 * sizeof( float ) );
	nrm = (float *)malloc( (size_t)vertCount * 3 * sizeof( float ) );
	uv = (float *)malloc( (size_t)vertCount * 2 * sizeof( float ) );
	idx = (unsigned *)malloc( (size_t)idxCount * sizeof( unsigned ) );
	if ( !pos || !nrm || !uv || !idx ) {
		free( pos );
		free( nrm );
		free( uv );
		free( idx );
		fprintf( stderr, "out of memory\n" );
		return 0;
	}
	for ( stack = 0; stack <= stacks; stack++ ) {
		float v = (float)stack / (float)stacks;
		float phi = v * 3.14159265f;
		for ( slice = 0; slice <= slices; slice++ ) {
			float u = (float)slice / (float)slices;
			float theta = u * 6.2831853f;
			float x = sinf( phi ) * cosf( theta );
			float y = sinf( phi ) * sinf( theta );
			float z = cosf( phi );
			int vi = stack * ( slices + 1 ) + slice;
			pos[vi * 3] = center[0] + x * radius;
			pos[vi * 3 + 1] = center[1] + y * radius;
			pos[vi * 3 + 2] = center[2] + z * radius;
			nrm[vi * 3] = -x;
			nrm[vi * 3 + 1] = -y;
			nrm[vi * 3 + 2] = -z;
			uv[vi * 2] = u * 3.0f;
			uv[vi * 2 + 1] = v * 2.0f;
		}
	}
	n = 0;
	for ( stack = 0; stack < stacks; stack++ ) {
		for ( slice = 0; slice < slices; slice++ ) {
			unsigned a = (unsigned)( stack * ( slices + 1 ) + slice );
			unsigned b = a + (unsigned)( slices + 1 );
			idx[n++] = a;
			idx[n++] = a + 1;
			idx[n++] = b;
			idx[n++] = a + 1;
			idx[n++] = b + 1;
			idx[n++] = b;
		}
	}
	sky->pmin[0] = sky->pmin[1] = sky->pmin[2] = 1e30f;
	sky->pmax[0] = sky->pmax[1] = sky->pmax[2] = -1e30f;
	for ( p = 0; p < vertCount; p++ ) {
		int a;
		for ( a = 0; a < 3; a++ ) {
			if ( pos[p * 3 + a] < sky->pmin[a] ) {
				sky->pmin[a] = pos[p * 3 + a];
			}
			if ( pos[p * 3 + a] > sky->pmax[a] ) {
				sky->pmax[a] = pos[p * 3 + a];
			}
		}
	}
	sky->verts = vertCount;
	sky->idxCount = idxCount;
	sky->posOff = PorterBlobAdd( bin, pos, vertCount * 12 );
	sky->nrmOff = PorterBlobAdd( bin, nrm, vertCount * 12 );
	sky->uvOff = PorterBlobAdd( bin, uv, vertCount * 8 );
	sky->idxOff = PorterBlobAdd( bin, idx, idxCount * (int)sizeof( unsigned ) );
	free( pos );
	free( nrm );
	free( uv );
	free( idx );
	if ( sky->posOff < 0 || sky->nrmOff < 0 || sky->uvOff < 0 || sky->idxOff < 0 ) {
		fprintf( stderr, "out of memory\n" );
		return 0;
	}
	{
		expSlot_t one;
		int ok = 0;
		int miss = 0;
		memset( &one, 0, sizeof( one ) );
		one.verts = 1;
		Q_strncpyz( one.texture, sky->texture, sizeof( one.texture ) );
		PorterExtractAlbedo( fp, outDir, &one, 1, &ok, &miss );
		Q_strncpyz( sky->uri, one.uri, sizeof( sky->uri ) );
		*imageOk += ok;
		*imageMiss += miss;
	}
	sky->present = 1;
	printf( "sky dome verts %d tris %d\n", sky->verts, sky->idxCount / 3 );
	return 1;
}

/* Nanite refuses a static mesh with more than 64 material sections. */
#define PORTER_SECTION_LIMIT 64

static int PorterFamilySlotCount( const expSlot_t *slots, const int *matOf, int nslots, int mesh, int opaque ) {
	int s;
	int n = 0;
	for ( s = 0; s < nslots; s++ ) {
		if ( slots[s].mesh == mesh && slots[s].opaque == opaque && matOf[s] >= 0 ) {
			n++;
		}
	}
	return n;
}

static void PorterMeshName( char *name, int nameLen, int modelIndex, int opaque, int chunk ) {
	if ( opaque ) {
		if ( chunk == 0 ) {
			snprintf( name, nameLen, "model%d", modelIndex );
		} else {
			snprintf( name, nameLen, "model%d_%d", modelIndex, chunk + 1 );
		}
	} else if ( chunk == 0 ) {
		snprintf( name, nameLen, "model%d_blend", modelIndex );
	} else {
		snprintf( name, nameLen, "model%d_%d_blend", modelIndex, chunk + 1 );
	}
}

/* GL2 defaults: r_mapOverBrightBits 2, r_overBrightBits 1. The upload shifts
   the lightmap by one bit and keeps the hue when a channel clips. The shader
   then multiplies by 2. The atlas stores the shifted byte. M_Q3Lightmap
   multiplies by LightScale 4, which is that bit times the picture display
   scale. Page UVs stay in that page. A 2 texel gutter
   keeps bilinear samples off the next page. A page number below 0 samples
   the white page, which is fullbright. */
#define PORTER_LIGHT_SIZE 128
#define PORTER_LIGHT_PAD 2
#define PORTER_LIGHT_STRIDE ( PORTER_LIGHT_SIZE + PORTER_LIGHT_PAD * 2 )
#define PORTER_LIGHT_COLS 8

typedef struct porterAtlas_s {
	int	pages;
	int	width;
	int	height;
	float	whiteU;
	float	whiteV;
} porterAtlas_t;

static void PorterShiftLight( int r, int g, int b, unsigned char *out ) {
	int shift = 1;
	int max;
	r <<= shift;
	g <<= shift;
	b <<= shift;
	if ( ( r | g | b ) > 255 ) {
		max = r > g ? r : g;
		if ( b > max ) {
			max = b;
		}
		r = r * 255 / max;
		g = g * 255 / max;
		b = b * 255 / max;
	}
	out[0] = (unsigned char)r;
	out[1] = (unsigned char)g;
	out[2] = (unsigned char)b;
	out[3] = 255;
}

static void PorterBlitPage( unsigned char *atlas, int atlasW, int cell, const unsigned char *rgba ) {
	int col = cell % PORTER_LIGHT_COLS;
	int row = cell / PORTER_LIGHT_COLS;
	int ox = col * PORTER_LIGHT_STRIDE;
	int oy = row * PORTER_LIGHT_STRIDE;
	int x, y;
	for ( y = 0; y < PORTER_LIGHT_STRIDE; y++ ) {
		int sy = y - PORTER_LIGHT_PAD;
		if ( sy < 0 ) {
			sy = 0;
		}
		if ( sy > PORTER_LIGHT_SIZE - 1 ) {
			sy = PORTER_LIGHT_SIZE - 1;
		}
		for ( x = 0; x < PORTER_LIGHT_STRIDE; x++ ) {
			int sx = x - PORTER_LIGHT_PAD;
			if ( sx < 0 ) {
				sx = 0;
			}
			if ( sx > PORTER_LIGHT_SIZE - 1 ) {
				sx = PORTER_LIGHT_SIZE - 1;
			}
			memcpy( atlas + ( (size_t)( oy + y ) * atlasW + (size_t)( ox + x ) ) * 4, rgba + ( (size_t)sy * PORTER_LIGHT_SIZE + (size_t)sx ) * 4, 4 );
		}
	}
}

static void PorterLightUv( const porterAtlas_t *atlas, int page, float u, float v, float *out ) {
	int col, row, ox, oy;
	if ( page < 0 || page >= atlas->pages ) {
		out[0] = atlas->whiteU;
		out[1] = atlas->whiteV;
		return;
	}
	if ( u < 0.0f ) {
		u = 0.0f;
	}
	if ( u > 1.0f ) {
		u = 1.0f;
	}
	if ( v < 0.0f ) {
		v = 0.0f;
	}
	if ( v > 1.0f ) {
		v = 1.0f;
	}
	col = page % PORTER_LIGHT_COLS;
	row = page / PORTER_LIGHT_COLS;
	ox = col * PORTER_LIGHT_STRIDE + PORTER_LIGHT_PAD;
	oy = row * PORTER_LIGHT_STRIDE + PORTER_LIGHT_PAD;
	out[0] = ( (float)ox + u * (float)PORTER_LIGHT_SIZE ) / (float)atlas->width;
	out[1] = ( (float)oy + v * (float)PORTER_LIGHT_SIZE ) / (float)atlas->height;
}

static const void *PorterLump( const unsigned char *data, int size, lump_t lump, int elem, int *count );

static int PorterWriteLightmap( const unsigned char *bsp, int bspSize, const char *outDir, const char *stem, porterAtlas_t *atlas, char *uri, int uriLen ) {
	dheader_t header;
	const unsigned char *lump;
	unsigned char *page;
	unsigned char *atlasPx;
	unsigned char white[PORTER_LIGHT_SIZE * PORTER_LIGHT_SIZE * 4];
	char path[520];
	int len = 0;
	int pages;
	int cells;
	int rows;
	int i, j;
	int cols = PORTER_LIGHT_COLS;
	if ( uriLen < 8 ) {
		return 0;
	}
	uri[0] = '\0';
	memset( atlas, 0, sizeof( *atlas ) );
	if ( bspSize < (int)sizeof( header ) ) {
		return 0;
	}
	memcpy( &header, bsp, sizeof( header ) );
	lump = (const unsigned char *)PorterLump( bsp, bspSize, header.lumps[LUMP_LIGHTMAPS], 0, &len );
	if ( !lump && len != 0 ) {
		return 0;
	}
	if ( len < 0 || ( len % ( PORTER_LIGHT_SIZE * PORTER_LIGHT_SIZE * 3 ) ) != 0 ) {
		fprintf( stderr, "lightmap lump is not a set of 128 pages\n" );
		return 0;
	}
	pages = len / ( PORTER_LIGHT_SIZE * PORTER_LIGHT_SIZE * 3 );
	cells = pages + 1;
	rows = ( cells + cols - 1 ) / cols;
	atlas->pages = pages;
	atlas->width = cols * PORTER_LIGHT_STRIDE;
	atlas->height = rows * PORTER_LIGHT_STRIDE;
	{
		int wx = ( pages % cols ) * PORTER_LIGHT_STRIDE + PORTER_LIGHT_PAD + PORTER_LIGHT_SIZE / 2;
		int wy = ( pages / cols ) * PORTER_LIGHT_STRIDE + PORTER_LIGHT_PAD + PORTER_LIGHT_SIZE / 2;
		atlas->whiteU = (float)wx / (float)atlas->width;
		atlas->whiteV = (float)wy / (float)atlas->height;
	}
	page = (unsigned char *)malloc( PORTER_LIGHT_SIZE * PORTER_LIGHT_SIZE * 4 );
	atlasPx = (unsigned char *)calloc( (size_t)atlas->width * (size_t)atlas->height, 4 );
	if ( !page || !atlasPx ) {
		free( page );
		free( atlasPx );
		fprintf( stderr, "out of memory\n" );
		return 0;
	}
	for ( i = 0; i < pages; i++ ) {
		const unsigned char *src = lump + (size_t)i * PORTER_LIGHT_SIZE * PORTER_LIGHT_SIZE * 3;
		for ( j = 0; j < PORTER_LIGHT_SIZE * PORTER_LIGHT_SIZE; j++ ) {
			PorterShiftLight( src[j * 3], src[j * 3 + 1], src[j * 3 + 2], page + j * 4 );
		}
		PorterBlitPage( atlasPx, atlas->width, i, page );
	}
	memset( white, 255, sizeof( white ) );
	PorterBlitPage( atlasPx, atlas->width, pages, white );
	snprintf( uri, uriLen, "%s_lightmap.png", stem );
	PorterJoin( path, (int)sizeof( path ), outDir, uri );
	if ( !PorterWritePng( path, atlasPx, atlas->width, atlas->height ) ) {
		free( page );
		free( atlasPx );
		fprintf( stderr, "cannot write %s\n", path );
		uri[0] = '\0';
		return 0;
	}
	free( page );
	free( atlasPx );
	printf( "lightmap pages %d atlas %d %d white %.4f %.4f\n", pages, atlas->width, atlas->height, atlas->whiteU, atlas->whiteV );
	return 1;
}

static int PorterSlotStride( const expSlot_t *slot ) {
	int n = 4;
	if ( slot->lmOff >= 0 ) {
		n++;
	}
	if ( slot->sprite ) {
		n += 4;
	}
	if ( slot->colorOff >= 0 ) {
		n++;
	}
	return n;
}

static int PorterWriteAttributes( porterText_t *json, int primFirst, int acc, const expSlot_t *slot, int mat ) {
	int cursor = acc + 3;
	if ( !PorterTextAddf( json, "%s{\"attributes\": {\"POSITION\": %d, \"NORMAL\": %d, \"TEXCOORD_0\": %d", primFirst ? "" : ", ", acc, acc + 1, acc + 2 ) ) {
		return 0;
	}
	if ( slot->lmOff >= 0 ) {
		if ( !PorterTextAddf( json, ", \"TEXCOORD_1\": %d", cursor ) ) {
			return 0;
		}
		cursor++;
	} else if ( slot->sprite ) {
		/* Alias the albedo uv so TEXCOORD_2 stays channel 2 when a quad has no lightmap. */
		if ( !PorterTextAddf( json, ", \"TEXCOORD_1\": %d", acc + 2 ) ) {
			return 0;
		}
	}
	if ( slot->sprite ) {
		if ( !PorterTextAddf( json, ", \"TEXCOORD_2\": %d, \"TEXCOORD_3\": %d, \"TEXCOORD_4\": %d, \"TEXCOORD_5\": %d", cursor, cursor + 1, cursor + 2, cursor + 3 ) ) {
			return 0;
		}
		cursor += 4;
	}
	if ( slot->colorOff >= 0 ) {
		if ( !PorterTextAddf( json, ", \"COLOR_0\": %d", cursor ) ) {
			return 0;
		}
		cursor++;
	}
	return PorterTextAddf( json, "}, \"indices\": %d, \"material\": %d, \"extras\": {\"family\": ", cursor, mat );
}

static int PorterWriteMaterialTail( porterText_t *json, const char *alpha, const char *family, const porterGlow_t *glow, int sprite, int lightBlend, int vertexLit ) {
	if ( !PorterTextAddf( json, ", \"alphaMode\": \"%s\", \"extras\": {\"quakeBlend\": \"%s\"", alpha, family ) ) {
		return 0;
	}
	if ( glow && glow->present && glow->uri[0] ) {
		if ( !PorterTextAdd( json, ", \"glow\": " ) || !PorterJsonString( json, glow->uri ) ) {
			return 0;
		}
		if ( !PorterTextAddf( json, ", \"glowClamp\": %d, \"wave\": %d, \"waveBase\": %.8g, \"waveAmp\": %.8g, \"wavePhase\": %.8g, \"waveFreq\": %.8g, \"scrollS\": %.8g, \"scrollT\": %.8g, \"scaleS\": %.8g, \"scaleT\": %.8g, \"stretch\": %d, \"stretchBase\": %.8g, \"stretchAmp\": %.8g, \"stretchPhase\": %.8g, \"stretchFreq\": %.8g",
			glow->clampTex, glow->wave,
			glow->waveBase, glow->waveAmp, glow->wavePhase, glow->waveFreq,
			glow->scroll[0], glow->scroll[1],
			glow->scale[0], glow->scale[1],
			glow->stretch,
			glow->stretchBase, glow->stretchAmp, glow->stretchPhase, glow->stretchFreq ) ) {
			return 0;
		}
	}
	if ( sprite ) {
		if ( !PorterTextAddf( json, ", \"sprite\": %d", sprite ) ) {
			return 0;
		}
	}
	if ( lightBlend ) {
		if ( !PorterTextAdd( json, ", \"lightBlend\": 1" ) ) {
			return 0;
		}
	}
	if ( vertexLit ) {
		if ( !PorterTextAdd( json, ", \"vertexLit\": 1" ) ) {
			return 0;
		}
	}
	return PorterTextAdd( json, "}}" );
}

static int PorterWriteGltf( porterText_t *json, const char *binName, int binBytes, const expMesh_t *meshes, int numMeshes, const expSlot_t *slots, int nslots, const expSky_t *sky, const char *lightUri ) {
	int i;
	int s;
	int view;
	int node;
	int first;
	int outN = 0;
	int *matOf = NULL;
	int *imageOf = NULL;
	int emitted = 0;
	int nimg = 0;
	int skyOn = sky && sky->present && sky->verts > 0;
	int skyTex = -1;
	int skyAcc = 0;
	int lightImage = -1;
	int *accOf = NULL;
	matOf = (int *)malloc( (size_t)( nslots > 0 ? nslots : 1 ) * sizeof( int ) );
	imageOf = (int *)malloc( (size_t)( nslots > 0 ? nslots : 1 ) * sizeof( int ) );
	accOf = (int *)malloc( (size_t)( nslots > 0 ? nslots : 1 ) * sizeof( int ) );
	if ( !matOf || !imageOf || !accOf ) {
		goto fail;
	}
	for ( s = 0; s < nslots; s++ ) {
		matOf[s] = slots[s].verts > 0 ? emitted++ : -1;
		imageOf[s] = -1;
	}
	for ( s = 0; s < nslots; s++ ) {
		if ( matOf[s] >= 0 && slots[s].uri[0] ) {
			imageOf[s] = nimg++;
		}
	}
	if ( skyOn && sky->uri[0] ) {
		for ( s = 0; s < nslots; s++ ) {
			if ( imageOf[s] >= 0 && !strcmp( slots[s].uri, sky->uri ) ) {
				skyTex = imageOf[s];
				break;
			}
		}
		if ( skyTex < 0 ) {
			skyTex = nimg;
		}
	}
	skyAcc = 0;
	for ( s = 0; s < nslots; s++ ) {
		accOf[s] = skyAcc;
		if ( matOf[s] >= 0 ) {
			skyAcc += PorterSlotStride( &slots[s] );
		}
	}
	if ( lightUri && lightUri[0] ) {
		lightImage = nimg;
		if ( skyOn && skyTex == nimg ) {
			lightImage++;
		}
	}
	for ( i = 0; i < numMeshes; i++ ) {
		int part;
		for ( part = 0; part < 2; part++ ) {
			int n = PorterFamilySlotCount( slots, matOf, nslots, i, part == 0 );
			if ( n > 0 ) {
				outN += ( n + PORTER_SECTION_LIMIT - 1 ) / PORTER_SECTION_LIMIT;
			}
		}
	}
	if ( skyOn ) {
		outN++;
	}
	if ( !PorterTextAdd( json, "{\n" ) ||
		!PorterTextAdd( json, "  \"asset\": {\"version\": \"2.0\", \"generator\": \"ioq3 ue_porter\"},\n" ) ||
		!PorterTextAdd( json, "  \"scene\": 0,\n" ) ||
		!PorterTextAdd( json, "  \"scenes\": [{\"nodes\": [" ) ) {
		goto fail;
	}
	for ( i = 0; i < outN; i++ ) {
		if ( !PorterTextAddf( json, "%s%d", i ? ", " : "", i ) ) {
			goto fail;
		}
	}
	if ( !PorterTextAdd( json, "]}],\n  \"nodes\": [" ) ) {
		goto fail;
	}
	node = 0;
	for ( i = 0; i < numMeshes; i++ ) {
		int part;
		for ( part = 0; part < 2; part++ ) {
			int n = PorterFamilySlotCount( slots, matOf, nslots, i, part == 0 );
			int chunks = n > 0 ? ( n + PORTER_SECTION_LIMIT - 1 ) / PORTER_SECTION_LIMIT : 0;
			int chunk;
			for ( chunk = 0; chunk < chunks; chunk++ ) {
				char name[96];
				PorterMeshName( name, (int)sizeof( name ), meshes[i].modelIndex, part == 0, chunk );
				if ( !PorterTextAddf( json, "%s{\"name\": ", node ? ", " : "" ) || !PorterJsonString( json, name ) || !PorterTextAddf( json, ", \"mesh\": %d}", node ) ) {
					goto fail;
				}
				node++;
			}
		}
	}
	if ( skyOn ) {
		if ( !PorterTextAddf( json, "%s{\"name\": ", node ? ", " : "" ) || !PorterJsonString( json, "sky" ) || !PorterTextAddf( json, ", \"mesh\": %d}", node ) ) {
			goto fail;
		}
	}
	if ( !PorterTextAdd( json, "],\n  \"meshes\": [" ) ) {
		goto fail;
	}
	first = 1;
	for ( i = 0; i < numMeshes; i++ ) {
		int part;
		for ( part = 0; part < 2; part++ ) {
			int n = PorterFamilySlotCount( slots, matOf, nslots, i, part == 0 );
			int chunks = n > 0 ? ( n + PORTER_SECTION_LIMIT - 1 ) / PORTER_SECTION_LIMIT : 0;
			int chunk;
			for ( chunk = 0; chunk < chunks; chunk++ ) {
				char name[96];
				int primFirst = 1;
				int seen = 0;
				int taken = 0;
				int skip = chunk * PORTER_SECTION_LIMIT;
				PorterMeshName( name, (int)sizeof( name ), meshes[i].modelIndex, part == 0, chunk );
				if ( !PorterTextAdd( json, first ? "{" : ", {" ) || !PorterTextAdd( json, "\"name\": " ) || !PorterJsonString( json, name ) || !PorterTextAdd( json, ", \"primitives\": [" ) ) {
					goto fail;
				}
				first = 0;
				for ( s = 0; s < nslots; s++ ) {
					int acc;
					if ( slots[s].mesh != i || slots[s].opaque != ( part == 0 ) || matOf[s] < 0 ) {
						continue;
					}
					if ( seen++ < skip || taken >= PORTER_SECTION_LIMIT ) {
						continue;
					}
					acc = accOf[s];
					if ( !PorterWriteAttributes( json, primFirst, acc, &slots[s], matOf[s] ) ) {
						goto fail;
					}
					primFirst = 0;
					taken++;
					if ( !PorterJsonString( json, slots[s].family[0] ? slots[s].family : "opaque" ) || !PorterTextAdd( json, ", \"texture\": " ) || !PorterJsonString( json, slots[s].texture ) || !PorterTextAdd( json, "}}" ) ) {
						goto fail;
					}
				}
				if ( !PorterTextAdd( json, "]}" ) ) {
					goto fail;
				}
			}
		}
	}
	if ( skyOn ) {
		int acc = skyAcc;
		if ( !PorterTextAdd( json, first ? "{" : ", {" ) || !PorterTextAdd( json, "\"name\": " ) || !PorterJsonString( json, "sky" ) || !PorterTextAddf( json, ", \"primitives\": [{\"attributes\": {\"POSITION\": %d, \"NORMAL\": %d, \"TEXCOORD_0\": %d}, \"indices\": %d, \"material\": %d, \"extras\": {\"family\": \"sky\"}}]}", acc, acc + 1, acc + 2, acc + 3, emitted ) ) {
			goto fail;
		}
		first = 0;
	}
	if ( !PorterTextAdd( json, "],\n  \"materials\": [" ) ) {
		goto fail;
	}
	first = 1;
	for ( s = 0; s < nslots; s++ ) {
		if ( matOf[s] < 0 ) {
			continue;
		}
		if ( !PorterTextAdd( json, first ? "{" : ", {" ) ) {
			goto fail;
		}
		first = 0;
		{
			/* OpenGL 2 multiplies the albedo by the lightmap. The 0.45 factor is only
			   the fallback a raw glTF viewer uses. The importer replaces opaque
			   slots with M_Q3Lightmap, which samples TEXCOORD_1. Flames stay at 1. */
			const char *family = slots[s].family[0] ? slots[s].family : "opaque";
			const char *emit = !strcmp( family, "opaque" ) ? "0.45, 0.45, 0.45" : "1, 1, 1";
			const char *alpha = ( !strcmp( family, "translucent" ) || !strcmp( family, "additive" ) ) ? "BLEND" : "OPAQUE";
			if ( imageOf[s] >= 0 ) {
				if ( !PorterTextAdd( json, "\"name\": " ) || !PorterJsonString( json, slots[s].texture ) || !PorterTextAddf( json, ", \"doubleSided\": true, \"pbrMetallicRoughness\": {\"baseColorFactor\": [1, 1, 1, 1], \"baseColorTexture\": {\"index\": %d}, \"metallicFactor\": 0, \"roughnessFactor\": 1}, \"emissiveTexture\": {\"index\": %d}, \"emissiveFactor\": [%s]", imageOf[s], imageOf[s], emit ) ) {
					goto fail;
				}
			} else if ( !PorterTextAdd( json, "\"name\": " ) || !PorterJsonString( json, slots[s].texture ) || !PorterTextAddf( json, ", \"doubleSided\": true, \"pbrMetallicRoughness\": {\"baseColorFactor\": [0.55, 0.55, 0.55, 1], \"metallicFactor\": 0, \"roughnessFactor\": 1}, \"emissiveFactor\": [%s]", emit ) ) {
				goto fail;
			}
			if ( lightImage >= 0 && imageOf[s] >= 0 && !strcmp( family, "opaque" ) ) {
				if ( !PorterTextAddf( json, ", \"occlusionTexture\": {\"index\": %d, \"texCoord\": 1}", lightImage ) ) {
					goto fail;
				}
			}
			if ( !PorterWriteMaterialTail( json, alpha, family, &slots[s].glow, slots[s].sprite, slots[s].lightBlend, slots[s].vertexLit ) ) {
				goto fail;
			}
		}
	}
	if ( skyOn ) {
		if ( !PorterTextAdd( json, first ? "{" : ", {" ) || !PorterTextAdd( json, "\"name\": " ) || !PorterJsonString( json, sky->texture[0] ? sky->texture : "sky" ) ) {
			goto fail;
		}
		if ( skyTex >= 0 ) {
			if ( !PorterTextAddf( json, ", \"doubleSided\": true, \"pbrMetallicRoughness\": {\"baseColorFactor\": [1, 1, 1, 1], \"baseColorTexture\": {\"index\": %d}, \"metallicFactor\": 0, \"roughnessFactor\": 1}, \"emissiveTexture\": {\"index\": %d}, \"emissiveFactor\": [1, 1, 1], \"alphaMode\": \"OPAQUE\", \"extras\": {\"quakeBlend\": \"sky\"}}", skyTex, skyTex ) ) {
				goto fail;
			}
		} else if ( !PorterTextAdd( json, ", \"doubleSided\": true, \"pbrMetallicRoughness\": {\"baseColorFactor\": [0.55, 0.55, 0.55, 1], \"metallicFactor\": 0, \"roughnessFactor\": 1}, \"alphaMode\": \"OPAQUE\", \"extras\": {\"quakeBlend\": \"sky\"}}" ) ) {
			goto fail;
		}
	}
	if ( lightImage >= 0 ) {
		if ( !PorterTextAdd( json, "],\n  \"samplers\": [{\"wrapS\": 33071, \"wrapT\": 33071, \"minFilter\": 9729, \"magFilter\": 9729}],\n  \"textures\": [" ) ) {
			goto fail;
		}
	} else if ( !PorterTextAdd( json, "],\n  \"textures\": [" ) ) {
		goto fail;
	}
	first = 1;
	view = 0;
	for ( s = 0; s < nslots; s++ ) {
		if ( imageOf[s] < 0 ) {
			continue;
		}
		if ( !PorterTextAddf( json, "%s{\"source\": %d}", first ? "" : ", ", view ) ) {
			goto fail;
		}
		first = 0;
		view++;
	}
	if ( skyOn && skyTex == nimg ) {
		if ( !PorterTextAddf( json, "%s{\"source\": %d}", first ? "" : ", ", nimg ) ) {
			goto fail;
		}
		first = 0;
	}
	if ( lightImage >= 0 ) {
		if ( !PorterTextAddf( json, "%s{\"sampler\": 0, \"source\": %d}", first ? "" : ", ", lightImage ) ) {
			goto fail;
		}
	}
	if ( !PorterTextAdd( json, "],\n  \"images\": [" ) ) {
		goto fail;
	}
	first = 1;
	for ( s = 0; s < nslots; s++ ) {
		if ( imageOf[s] < 0 ) {
			continue;
		}
		if ( !PorterTextAdd( json, first ? "{\"uri\": " : ", {\"uri\": " ) || !PorterJsonString( json, slots[s].uri ) || !PorterTextAdd( json, "}" ) ) {
			goto fail;
		}
		first = 0;
	}
	if ( skyOn && skyTex == nimg ) {
		if ( !PorterTextAdd( json, first ? "{\"uri\": " : ", {\"uri\": " ) || !PorterJsonString( json, sky->uri ) || !PorterTextAdd( json, "}" ) ) {
			goto fail;
		}
		first = 0;
	}
	if ( lightImage >= 0 ) {
		if ( !PorterTextAdd( json, first ? "{\"uri\": " : ", {\"uri\": " ) || !PorterJsonString( json, lightUri ) || !PorterTextAdd( json, "}" ) ) {
			goto fail;
		}
	}
	if ( !PorterTextAdd( json, "],\n  \"accessors\": [" ) ) {
		goto fail;
	}
	view = 0;
	first = 1;
	for ( s = 0; s < nslots; s++ ) {
		if ( matOf[s] < 0 ) {
			continue;
		}
		if ( !PorterTextAddf( json, "%s{\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\", \"min\": [%.8g, %.8g, %.8g], \"max\": [%.8g, %.8g, %.8g]}",
			first ? "" : ", ", view, slots[s].verts, slots[s].pmin[0], slots[s].pmin[1], slots[s].pmin[2], slots[s].pmax[0], slots[s].pmax[1], slots[s].pmax[2] ) ) {
			goto fail;
		}
		first = 0;
		view++;
		if ( !PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\"}", view, slots[s].verts ) ||
			!PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC2\"}", view + 1, slots[s].verts ) ) {
			goto fail;
		}
		view += 2;
		if ( slots[s].lmOff >= 0 ) {
			if ( !PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC2\"}", view, slots[s].verts ) ) {
				goto fail;
			}
			view++;
		}
		if ( slots[s].sprite ) {
			int ch;
			for ( ch = 0; ch < 4; ch++ ) {
				if ( !PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC2\"}", view, slots[s].verts ) ) {
					goto fail;
				}
				view++;
			}
		}
		if ( slots[s].colorOff >= 0 ) {
			if ( !PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5121, \"count\": %d, \"type\": \"VEC4\", \"normalized\": true}", view, slots[s].verts ) ) {
				goto fail;
			}
			view++;
		}
		if ( !PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5125, \"count\": %d, \"type\": \"SCALAR\"}", view, slots[s].idxCount ) ) {
			goto fail;
		}
		view++;
	}
	if ( skyOn ) {
		if ( !PorterTextAddf( json, "%s{\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\", \"min\": [%.8g, %.8g, %.8g], \"max\": [%.8g, %.8g, %.8g]}",
			first ? "" : ", ", view, sky->verts, sky->pmin[0], sky->pmin[1], sky->pmin[2], sky->pmax[0], sky->pmax[1], sky->pmax[2] ) ) {
			goto fail;
		}
		if ( !PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\"}", view + 1, sky->verts ) ||
			!PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC2\"}", view + 2, sky->verts ) ||
			!PorterTextAddf( json, ", {\"bufferView\": %d, \"componentType\": 5125, \"count\": %d, \"type\": \"SCALAR\"}", view + 3, sky->idxCount ) ) {
			goto fail;
		}
		view += 4;
	}
	if ( !PorterTextAdd( json, "],\n  \"bufferViews\": [" ) ) {
		goto fail;
	}
	first = 1;
	for ( s = 0; s < nslots; s++ ) {
		if ( matOf[s] < 0 ) {
			continue;
		}
		if ( !PorterTextAddf( json, "%s{\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", first ? "" : ", ", slots[s].posOff, slots[s].verts * 12 ) ) {
			goto fail;
		}
		first = 0;
		if ( !PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", slots[s].nrmOff, slots[s].verts * 12 ) ||
			!PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", slots[s].uvOff, slots[s].verts * 8 ) ) {
			goto fail;
		}
		if ( slots[s].lmOff >= 0 ) {
			if ( !PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", slots[s].lmOff, slots[s].verts * 8 ) ) {
				goto fail;
			}
		}
		if ( slots[s].sprite ) {
			int ch;
			if ( slots[s].spriteOff < 0 ) {
				goto fail;
			}
			for ( ch = 0; ch < 4; ch++ ) {
				if ( !PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", slots[s].spriteOff + ch * slots[s].verts * 8, slots[s].verts * 8 ) ) {
					goto fail;
				}
			}
		}
		if ( slots[s].colorOff >= 0 ) {
			if ( !PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", slots[s].colorOff, slots[s].verts * 4 ) ) {
				goto fail;
			}
		}
		if ( !PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34963}", slots[s].idxOff, slots[s].idxCount * 4 ) ) {
			goto fail;
		}
	}
	if ( skyOn ) {
		if ( !PorterTextAddf( json, "%s{\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", first ? "" : ", ", sky->posOff, sky->verts * 12 ) ||
			!PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", sky->nrmOff, sky->verts * 12 ) ||
			!PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", sky->uvOff, sky->verts * 8 ) ||
			!PorterTextAddf( json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34963}", sky->idxOff, sky->idxCount * 4 ) ) {
			goto fail;
		}
	}
	free( matOf );
	free( imageOf );
	free( accOf );
	if ( !PorterTextAddf( json, "],\n  \"buffers\": [{\"uri\": \"%s\", \"byteLength\": %d}]\n}\n", binName, binBytes ) ) {
		return 0;
	}
	return 1;
fail:
	free( matOf );
	free( imageOf );
	free( accOf );
	return 0;
}

static const void *PorterLump( const unsigned char *data, int size, lump_t lump, int elem, int *count ) {
	int ofs = LittleLong( lump.fileofs );
	int len = LittleLong( lump.filelen );
	if ( ofs < 0 || len < 0 || ofs > size || len > size - ofs ) {
		return NULL;
	}
	if ( elem > 0 && ( len % elem ) != 0 ) {
		return NULL;
	}
	*count = elem > 0 ? len / elem : len;
	return data + ofs;
}

/* Axial sides 0..5 match the renderer's fog brush bounds. Quake units. */
static int PorterFogBounds( const dbrush_t *brush, const dbrushside_t *sides, int numSides, const dplane_t *planes, int numPlanes, float mins[3], float maxs[3] ) {
	int firstSide = LittleLong( brush->firstSide );
	int axis;
	if ( firstSide < 0 || firstSide > numSides - 6 ) {
		return 0;
	}
	for ( axis = 0; axis < 3; axis++ ) {
		int planeNum = LittleLong( sides[firstSide + axis * 2].planeNum );
		float dist;
		if ( planeNum < 0 || planeNum >= numPlanes ) {
			return 0;
		}
		dist = LittleFloat( planes[planeNum].dist );
		mins[axis] = -dist;
		planeNum = LittleLong( sides[firstSide + axis * 2 + 1].planeNum );
		if ( planeNum < 0 || planeNum >= numPlanes ) {
			return 0;
		}
		dist = LittleFloat( planes[planeNum].dist );
		maxs[axis] = dist;
	}
	return 1;
}

static int PorterWriteFogs( FILE *out, const unsigned char *bsp, int bspSize, const porterShader_t *tab, int shaderCount, int *nFog ) {
	dheader_t header;
	const dfog_t *fogs;
	const dbrush_t *brushes;
	const dbrushside_t *sides;
	const dplane_t *planes;
	const dsurface_t *surfs;
	int numFogs = 0;
	int numBrushes = 0;
	int numSides = 0;
	int numPlanes = 0;
	int numSurfs = 0;
	int *surfCount = NULL;
	int i;

	*nFog = 0;
	if ( bspSize < (int)sizeof( header ) ) {
		return 0;
	}
	memcpy( &header, bsp, sizeof( header ) );
	fogs = (const dfog_t *)PorterLump( bsp, bspSize, header.lumps[LUMP_FOGS], (int)sizeof( dfog_t ), &numFogs );
	brushes = (const dbrush_t *)PorterLump( bsp, bspSize, header.lumps[LUMP_BRUSHES], (int)sizeof( dbrush_t ), &numBrushes );
	sides = (const dbrushside_t *)PorterLump( bsp, bspSize, header.lumps[LUMP_BRUSHSIDES], (int)sizeof( dbrushside_t ), &numSides );
	planes = (const dplane_t *)PorterLump( bsp, bspSize, header.lumps[LUMP_PLANES], (int)sizeof( dplane_t ), &numPlanes );
	surfs = (const dsurface_t *)PorterLump( bsp, bspSize, header.lumps[LUMP_SURFACES], (int)sizeof( dsurface_t ), &numSurfs );
	if ( !fogs || !brushes || !sides || !planes || !surfs ) {
		return 0;
	}
	fprintf( out, "\nfog brushes\n" );
	fprintf( out, "bounds are quake units and are not baked into vertices\n" );
	if ( numFogs > 0 ) {
		surfCount = (int *)calloc( (size_t)numFogs, sizeof( *surfCount ) );
		if ( !surfCount ) {
			return 0;
		}
		for ( i = 0; i < numSurfs; i++ ) {
			/* The file stores -1 for none. The renderer adds 1. */
			int fogNum = LittleLong( surfs[i].fogNum );
			if ( fogNum >= 0 && fogNum < numFogs ) {
				surfCount[fogNum]++;
			}
		}
	}
	for ( i = 0; i < numFogs; i++ ) {
		char shader[MAX_QPATH];
		int brushNum = LittleLong( fogs[i].brushNum );
		int visibleSide = LittleLong( fogs[i].visibleSide );
		const porterShader_t *hit;
		float mins[3];
		float maxs[3];
		int haveBounds;
		memcpy( shader, fogs[i].shader, MAX_QPATH - 1 );
		shader[MAX_QPATH - 1] = '\0';
		hit = PorterFindShader( tab, shaderCount, shader );
		haveBounds = 0;
		if ( brushNum >= 0 && brushNum < numBrushes ) {
			haveBounds = PorterFogBounds( &brushes[brushNum], sides, numSides, planes, numPlanes, mins, maxs );
		}
		fprintf( out, "fog %d shader %s brush %d surfaces %d visibleSide %d ",
			i,
			shader[0] ? shader : "-",
			brushNum,
			surfCount ? surfCount[i] : 0,
			visibleSide );
		if ( haveBounds ) {
			fprintf( out, "mins %.4f %.4f %.4f maxs %.4f %.4f %.4f ",
				mins[0], mins[1], mins[2], maxs[0], maxs[1], maxs[2] );
		} else {
			fprintf( out, "mins - maxs - " );
		}
		if ( hit && hit->hasFog ) {
			fprintf( out, "color %.6f %.6f %.6f depth %.4f\n",
				hit->fogColor[0], hit->fogColor[1], hit->fogColor[2], hit->fogDepth );
		} else {
			fprintf( out, "color - depth -\n" );
		}
	}
	free( surfCount );
	*nFog = numFogs;
	return 1;
}

static void PorterKeep( char *dst, int dstLen, const char *val ) {
	if ( !dst[0] ) {
		Q_strncpyz( dst, val, dstLen );
	}
}

static int PorterWriteEntities( FILE *out, const char *ents, const expPrim_t *prims, int primN, int *nLight, int *nInline, int *nMisc ) {
	char *p;
	char classname[64];
	char model[96];
	char origin[64];
	char angle[64];
	char light[32];
	char color[64];
	char targetname[64];
	char message[128];
	char music[128];
	char ambient[64];
	char fogKey[64];
	char fogVal[128];
	int lights = 0;
	int inlines = 0;
	int misc = 0;
	int i;

	*nLight = 0;
	*nInline = 0;
	*nMisc = 0;
	if ( !ents ) {
		return 0;
	}
	p = (char *)ents;
	classname[0] = model[0] = origin[0] = angle[0] = light[0] = color[0] = targetname[0] = '\0';
	message[0] = music[0] = ambient[0] = fogKey[0] = fogVal[0] = '\0';
	fprintf( out, "\nentities\n" );
	fprintf( out, "origins are not baked into vertices\n" );
	for ( ;; ) {
		char *tok = COM_Parse( &p );
		if ( !p && !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' ) {
			classname[0] = model[0] = origin[0] = angle[0] = light[0] = color[0] = targetname[0] = '\0';
			message[0] = music[0] = ambient[0] = fogKey[0] = fogVal[0] = '\0';
			continue;
		}
		if ( tok[0] == '}' ) {
			if ( !Q_stricmp( classname, "worldspawn" ) ) {
				if ( message[0] ) {
					fprintf( out, "worldspawn message %s\n", message );
				}
				if ( music[0] ) {
					fprintf( out, "worldspawn music %s\n", music );
				}
				if ( ambient[0] ) {
					fprintf( out, "worldspawn _ambient %s\n", ambient );
				}
				if ( fogKey[0] ) {
					fprintf( out, "worldspawn %s %s\n", fogKey, fogVal );
				}
			} else if ( !Q_stricmp( classname, "light" ) ) {
				fprintf( out, "light origin %s light %s color %s\n",
					origin[0] ? origin : "-",
					light[0] ? light : "-",
					color[0] ? color : "-" );
				lights++;
			} else if ( !Q_stricmp( classname, "misc_model" ) ) {
				fprintf( out, "misc_model model %s origin %s angle %s\n",
					model[0] ? model : "-",
					origin[0] ? origin : "-",
					angle[0] ? angle : "-" );
				misc++;
			} else if ( model[0] == '*' || !Q_stricmpn( classname, "func_", 5 ) ) {
				fprintf( out, "inline %s classname %s origin %s angle %s targetname %s\n",
					model[0] ? model : "-",
					classname[0] ? classname : "-",
					origin[0] ? origin : "-",
					angle[0] ? angle : "-",
					targetname[0] ? targetname : "-" );
				if ( model[0] == '*' ) {
					inlines++;
				}
			}
			continue;
		}
		{
			/* COM_Parse returns one static buffer. Copy the key before the value. */
			char key[64];
			char *val;
			Q_strncpyz( key, tok, sizeof( key ) );
			val = COM_Parse( &p );
			if ( !Q_stricmp( key, "classname" ) ) {
				PorterKeep( classname, (int)sizeof( classname ), val );
			} else if ( !Q_stricmp( key, "model" ) ) {
				PorterKeep( model, (int)sizeof( model ), val );
			} else if ( !Q_stricmp( key, "origin" ) ) {
				PorterKeep( origin, (int)sizeof( origin ), val );
			} else if ( !Q_stricmp( key, "angle" ) || !Q_stricmp( key, "angles" ) ) {
				PorterKeep( angle, (int)sizeof( angle ), val );
			} else if ( !Q_stricmp( key, "light" ) ) {
				PorterKeep( light, (int)sizeof( light ), val );
			} else if ( !Q_stricmp( key, "_color" ) ) {
				PorterKeep( color, (int)sizeof( color ), val );
			} else if ( !Q_stricmp( key, "targetname" ) ) {
				PorterKeep( targetname, (int)sizeof( targetname ), val );
			} else if ( !Q_stricmp( key, "message" ) ) {
				PorterKeep( message, (int)sizeof( message ), val );
			} else if ( !Q_stricmp( key, "music" ) ) {
				PorterKeep( music, (int)sizeof( music ), val );
			} else if ( !Q_stricmp( key, "_ambient" ) ) {
				PorterKeep( ambient, (int)sizeof( ambient ), val );
			} else if ( strstr( key, "fog" ) || strstr( key, "Fog" ) ) {
				PorterKeep( fogKey, (int)sizeof( fogKey ), key );
				PorterKeep( fogVal, (int)sizeof( fogVal ), val );
			}
		}
	}
	for ( i = 0; i < primN; i++ ) {
		int earlier = 0;
		int k;
		if ( strcmp( prims[i].family, "sky" ) != 0 ) {
			continue;
		}
		for ( k = 0; k < i; k++ ) {
			if ( strcmp( prims[k].shader, prims[i].shader ) == 0 ) {
				earlier = 1;
				break;
			}
		}
		if ( !earlier ) {
			fprintf( out, "sky %s\n", prims[i].shader[0] ? prims[i].shader : "(none)" );
		}
	}
	*nLight = lights;
	*nInline = inlines;
	*nMisc = misc;
	return 1;
}

static int PorterExportMd3( const char *pakPath, const char *md3Name, const char *outDir );

/* Later pakN.pk3 wins, matching the game's pack load order. */
static int PorterFindMd3Pak( FILE *primary, const char *primaryPath, const char *md3, char *pakOut, int pakOutLen ) {
	porterMap_t file;
	porterMap_t skins[1];
	int skinCount = 0;
	char err[80];
	char dir[520];
	int slash;
	int n;
	const char *base;
	const char *s = strrchr( primaryPath, '/' );
	const char *b = strrchr( primaryPath, '\\' );

	if ( b && ( !s || b > s ) ) {
		s = b;
	}
	slash = s ? (int)( s - primaryPath ) : -1;
	if ( slash >= 0 && slash < (int)sizeof( dir ) - 1 ) {
		memcpy( dir, primaryPath, (size_t)slash + 1 );
		dir[slash + 1] = '\0';
		base = s + 1;
		for ( n = 8; n >= 0; n-- ) {
			char candidate[520];
			FILE *fp;
			snprintf( candidate, sizeof( candidate ), "%spak%d.pk3", dir, n );
			fp = fopen( candidate, "rb" );
			if ( !fp ) {
				continue;
			}
			err[0] = '\0';
			if ( ReadNamed( fp, md3, NULL, &file, skins, 0, &skinCount, err, (int)sizeof( err ) ) ) {
				fclose( fp );
				Q_strncpyz( pakOut, candidate, pakOutLen );
				return 1;
			}
			fclose( fp );
		}
		if ( Q_stricmpn( base, "pak", 3 ) == 0 ) {
			return 0;
		}
	}
	err[0] = '\0';
	if ( primary && ReadNamed( primary, md3, NULL, &file, skins, 0, &skinCount, err, (int)sizeof( err ) ) ) {
		Q_strncpyz( pakOut, primaryPath, pakOutLen );
		return 1;
	}
	return 0;
}

static void PorterKeepMd3( char paths[][96], int *n, FILE *out, int *nFail, const char *model ) {
	int i;
	if ( !model[0] || !PorterEnds( model, ".md3" ) ) {
		return;
	}
	for ( i = 0; i < *n; i++ ) {
		if ( strcmp( paths[i], model ) == 0 ) {
			return;
		}
	}
	if ( *n < 64 ) {
		Q_strncpyz( paths[*n], model, 96 );
		( *n )++;
	} else {
		fprintf( out, "FAIL list full %s\n", model );
		( *nFail )++;
	}
}

static void PorterWriteMiscModels( FILE *out, FILE *fp, const char *pakPath, const char *outDir, const char *ents, int *nOk, int *nFail ) {
	char paths[64][96];
	char *p;
	char model[96];
	char model2[96];
	int n = 0;
	int i;

	*nOk = 0;
	*nFail = 0;
	fprintf( out, "\nmisc model meshes\n" );
	fprintf( out, "origins are not baked into these meshes\n" );
	if ( !ents ) {
		return;
	}
	p = (char *)ents;
	model[0] = '\0';
	model2[0] = '\0';
	for ( ;; ) {
		char *tok = COM_Parse( &p );
		if ( !p && !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' ) {
			model[0] = '\0';
			model2[0] = '\0';
			continue;
		}
		if ( tok[0] == '}' ) {
			PorterKeepMd3( paths, &n, out, nFail, model );
			PorterKeepMd3( paths, &n, out, nFail, model2 );
			continue;
		}
		{
			char key[64];
			char *val;
			char *dst = NULL;
			Q_strncpyz( key, tok, sizeof( key ) );
			val = COM_Parse( &p );
			if ( !Q_stricmp( key, "model" ) ) {
				dst = model;
			} else if ( !Q_stricmp( key, "model2" ) ) {
				dst = model2;
			}
			if ( dst ) {
				int c;
				Q_strncpyz( dst, val, 96 );
				for ( c = 0; dst[c]; c++ ) {
					if ( dst[c] == '\\' ) {
						dst[c] = '/';
					}
				}
				PorterLower( dst );
			}
		}
	}
	for ( i = 0; i < n; i++ ) {
		char stem[64];
		const char *slash;
		char bare[96];
		size_t len = strlen( paths[i] );
		Q_strncpyz( bare, paths[i], sizeof( bare ) );
		if ( len > 4 && PorterEnds( bare, ".md3" ) ) {
			bare[len - 4] = '\0';
		}
		slash = strrchr( bare, '/' );
		Q_strncpyz( stem, slash ? slash + 1 : bare, sizeof( stem ) );
		{
			char foundPak[520];
			if ( !PorterFindMd3Pak( fp, pakPath, paths[i], foundPak, (int)sizeof( foundPak ) ) ) {
				fprintf( out, "FAIL %s not in pak\n", paths[i] );
				( *nFail )++;
			} else if ( PorterExportMd3( foundPak, paths[i], outDir ) == 0 ) {
				fprintf( out, "model %s gltf %s.gltf pak %s\n", paths[i], stem, PorterPakBase( foundPak ) );
				( *nOk )++;
			} else {
				fprintf( out, "FAIL %s\n", paths[i] );
				( *nFail )++;
			}
		}
	}
}

static int PorterExport( const char *pakPath, const char *mapName, const char *outDir ) {
	FILE *fp = NULL;
	porterMap_t *maps = NULL;
	unsigned char *data = NULL;
	char *entities = NULL;
	ueSection_t *sections = NULL;
	expModel_t *models = NULL;
	expMesh_t *drawn = NULL;
	expPrim_t *prims = NULL;
	porterMap_t *scripts = NULL;
	porterShader_t *shaderTab = NULL;
	porterBlob_t bin;
	porterText_t json;
	char err[160];
	char stem[PORTER_NAME];
	char binFile[96];
	char gltfPath[520];
	char binPath[520];
	char manPath[520];
	int count = 0;
	int found;
	int numModels = 0;
	int size = 0;
	int mi;
	int drawnN = 0;
	int primN = 0;
	int primCap = 0;
	int scriptCount = 0;
	int shaderCount = 0;
	int shaderCap = 0;
	int nslots = 0;
	int albedoOk = 0;
	int albedoMiss = 0;
	int rc = 1;
	expSky_t sky;
	expSlot_t *slots = NULL;
	const porterMap_t *map;
	porterAtlas_t atlas;
	char lightUri[96];

	memset( &bin, 0, sizeof( bin ) );
	memset( &json, 0, sizeof( json ) );
	memset( &sky, 0, sizeof( sky ) );
	fp = fopen( pakPath, "rb" );
	if ( !fp ) {
		fprintf( stderr, "cannot open %s\n", pakPath );
		return 1;
	}
	maps = (porterMap_t *)calloc( PORTER_MAX_MAPS, sizeof( *maps ) );
	if ( !maps || !ReadMaps( fp, maps, PORTER_MAX_MAPS, &count, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", maps ? err : "out of memory" );
		goto done;
	}
	found = PorterFindBsp( maps, count, mapName );
	if ( found < 0 ) {
		fprintf( stderr, "map %s was not found\n", mapName );
		goto done;
	}
	map = &maps[found];
	data = Extract( fp, map, &size, err, sizeof( err ) );
	if ( !data ) {
		fprintf( stderr, "%s\n", err );
		goto done;
	}
	if ( !UE_CopyBspEntities( data, size, &entities, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", err[0] ? err : "could not read entities" );
		goto done;
	}
	scripts = (porterMap_t *)calloc( 256, sizeof( *scripts ) );
	if ( !scripts || !ReadEntries( fp, scripts, 256, &scriptCount, 1, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", scripts ? err : "out of memory" );
		goto done;
	}
	{
		int si;
		for ( si = 0; si < scriptCount; si++ ) {
			unsigned char *raw;
			char *text;
			int textSize = 0;
			if ( scripts[si].uncomp == 0 ) {
				continue;
			}
			raw = Extract( fp, &scripts[si], &textSize, err, sizeof( err ) );
			if ( !raw ) {
				fprintf( stderr, "%s: %s\n", scripts[si].name, err );
				goto done;
			}
			text = (char *)malloc( (size_t)textSize + 1 );
			if ( !text ) {
				free( raw );
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
			memcpy( text, raw, (size_t)textSize );
			text[textSize] = '\0';
			free( raw );
			if ( !PorterParseScript( text, &shaderTab, &shaderCount, &shaderCap ) ) {
				free( text );
				fprintf( stderr, "out of memory reading %s\n", scripts[si].name );
				goto done;
			}
			free( text );
		}
		if ( shaderCount > 1 ) {
			qsort( shaderTab, (size_t)shaderCount, sizeof( *shaderTab ), PorterShaderCmp );
		}
	}
	if ( !UE_CountBspModels( data, size, &numModels, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", err[0] ? err : "model count failed" );
		goto done;
	}
	sections = (ueSection_t *)calloc( PORTER_MAX_SECTIONS, sizeof( *sections ) );
	models = (expModel_t *)calloc( (size_t)numModels, sizeof( *models ) );
	drawn = (expMesh_t *)calloc( (size_t)( numModels > 0 ? numModels : 1 ), sizeof( *drawn ) );
	if ( !sections || !models || !drawn ) {
		fprintf( stderr, "out of memory\n" );
		goto done;
	}
	PorterStem( map->name, stem, sizeof( stem ) );
	memset( &atlas, 0, sizeof( atlas ) );
	lightUri[0] = '\0';
	if ( !PorterWriteLightmap( data, size, outDir, stem, &atlas, lightUri, (int)sizeof( lightUri ) ) ) {
		fprintf( stderr, "could not write the lightmap\n" );
		goto done;
	}
	for ( mi = 0; mi < numModels; mi++ ) {
		ueMesh_t mesh;
		int nsec = 0;
		int covered = 0;
		int s;
		float *pos = NULL;
		float *nrm = NULL;
		float *uv = NULL;
		float *lm = NULL;
		unsigned char *color = NULL;
		int v;
		int lit = 0;
		int fullbright = 0;
		memset( &mesh, 0, sizeof( mesh ) );
		err[0] = '\0';
		if ( !UE_LoadBspModel( data, size, mi, &mesh, sections, PORTER_MAX_SECTIONS, &nsec, err, sizeof( err ) ) ) {
			fprintf( stderr, "*%d %s\n", mi, err[0] ? err : "load failed" );
			UE_FreeMesh( &mesh );
			goto done;
		}
		models[mi].index = mi;
		models[mi].verts = mesh.numVerts;
		models[mi].tris = mesh.numIndices / 3;
		models[mi].meshSlot = -1;
		for ( s = 0; s < nsec; s++ ) {
			if ( sections[s].firstIndex < 0 || sections[s].numIndices < 0 || sections[s].firstIndex + sections[s].numIndices > mesh.numIndices ) {
				fprintf( stderr, "*%d section is out of range\n", mi );
				UE_FreeMesh( &mesh );
				goto done;
			}
			covered += sections[s].numIndices;
		}
		if ( covered != mesh.numIndices ) {
			fprintf( stderr, "*%d sections cover %d indices, mesh has %d\n", mi, covered, mesh.numIndices );
			UE_FreeMesh( &mesh );
			goto done;
		}
		if ( mesh.numVerts == 0 || mesh.numIndices == 0 ) {
			UE_FreeMesh( &mesh );
			continue;
		}
		pos = (float *)malloc( (size_t)mesh.numVerts * 3 * sizeof( float ) );
		nrm = (float *)malloc( (size_t)mesh.numVerts * 3 * sizeof( float ) );
		uv = (float *)malloc( (size_t)mesh.numVerts * 2 * sizeof( float ) );
		lm = (float *)malloc( (size_t)mesh.numVerts * 2 * sizeof( float ) );
		color = (unsigned char *)malloc( (size_t)mesh.numVerts * 4 );
		if ( !pos || !nrm || !uv || !lm || !color ) {
			free( pos );
			free( nrm );
			free( uv );
			free( lm );
			free( color );
			UE_FreeMesh( &mesh );
			fprintf( stderr, "out of memory\n" );
			goto done;
		}
		drawn[drawnN].pmin[0] = drawn[drawnN].pmin[1] = drawn[drawnN].pmin[2] = 1e30f;
		drawn[drawnN].pmax[0] = drawn[drawnN].pmax[1] = drawn[drawnN].pmax[2] = -1e30f;
		for ( v = 0; v < mesh.numVerts; v++ ) {
			int a;
			PorterToPos( mesh.verts[v].xyz, pos + v * 3 );
			PorterToNrm( mesh.verts[v].normal, nrm + v * 3 );
			uv[v * 2] = mesh.verts[v].st[0];
			uv[v * 2 + 1] = mesh.verts[v].st[1];
			if ( mesh.lightPage && mesh.lightPage[v] >= 0 ) {
				lit++;
			} else {
				fullbright++;
			}
			PorterLightUv( &atlas, mesh.lightPage ? mesh.lightPage[v] : -1, mesh.lightSt ? mesh.lightSt[v * 2] : 0.0f, mesh.lightSt ? mesh.lightSt[v * 2 + 1] : 0.0f, lm + v * 2 );
			if ( mesh.color ) {
				color[v * 4 + 0] = mesh.color[v * 4 + 0];
				color[v * 4 + 1] = mesh.color[v * 4 + 1];
				color[v * 4 + 2] = mesh.color[v * 4 + 2];
				color[v * 4 + 3] = mesh.color[v * 4 + 3];
			} else {
				color[v * 4 + 0] = 255;
				color[v * 4 + 1] = 255;
				color[v * 4 + 2] = 255;
				color[v * 4 + 3] = 255;
			}
			for ( a = 0; a < 3; a++ ) {
				if ( pos[v * 3 + a] < drawn[drawnN].pmin[a] ) {
					drawn[drawnN].pmin[a] = pos[v * 3 + a];
				}
				if ( pos[v * 3 + a] > drawn[drawnN].pmax[a] ) {
					drawn[drawnN].pmax[a] = pos[v * 3 + a];
				}
			}
		}
		if ( mi == 0 ) {
			printf( "sample *0 vert0 quake %.4f %.4f %.4f gltf %.6f %.6f %.6f\n",
				mesh.verts[0].xyz[0], mesh.verts[0].xyz[1], mesh.verts[0].xyz[2],
				pos[0], pos[1], pos[2] );
		}
		drawn[drawnN].posOff = PorterBlobAdd( &bin, pos, mesh.numVerts * 12 );
		drawn[drawnN].nrmOff = PorterBlobAdd( &bin, nrm, mesh.numVerts * 12 );
		drawn[drawnN].uvOff = PorterBlobAdd( &bin, uv, mesh.numVerts * 8 );
		drawn[drawnN].lmOff = PorterBlobAdd( &bin, lm, mesh.numVerts * 8 );
		drawn[drawnN].colorOff = PorterBlobAdd( &bin, color, mesh.numVerts * 4 );
		free( pos );
		free( nrm );
		free( uv );
		free( lm );
		free( color );
		lm = NULL;
		color = NULL;
		printf( "*%d lightmap verts %d fullbright %d\n", mi, lit, fullbright );
		if ( drawn[drawnN].posOff < 0 || drawn[drawnN].nrmOff < 0 || drawn[drawnN].uvOff < 0 || drawn[drawnN].lmOff < 0 || drawn[drawnN].colorOff < 0 ) {
			UE_FreeMesh( &mesh );
			fprintf( stderr, "out of memory\n" );
			goto done;
		}
		Q_strncpyz( drawn[drawnN].name, mesh.name, sizeof( drawn[drawnN].name ) );
		drawn[drawnN].modelIndex = mi;
		drawn[drawnN].verts = mesh.numVerts;
		drawn[drawnN].tris = mesh.numIndices / 3;
		drawn[drawnN].prim0 = primN;
		drawn[drawnN].primCount = 0;
		s = 0;
		while ( s < nsec ) {
			int e = s + 1;
			int run = sections[s].numIndices;
			int t;
			unsigned *idx;
			expPrim_t *prim;
			int primVertexLit;
			while ( e < nsec && strcmp( sections[e].shader, sections[s].shader ) == 0 && sections[e].firstIndex == sections[s].firstIndex + run ) {
				run += sections[e].numIndices;
				e++;
			}
			run = ( run / 3 ) * 3;
			{
				int vertexLit = run > 0;
				int ti;
				for ( ti = 0; ti + 2 < run; ti += 3 ) {
					unsigned ia = mesh.indices[sections[s].firstIndex + ti];
					unsigned ib = mesh.indices[sections[s].firstIndex + ti + 1];
					unsigned ic = mesh.indices[sections[s].firstIndex + ti + 2];
					if ( !mesh.lightPage || ia >= (unsigned)mesh.numVerts || ib >= (unsigned)mesh.numVerts || ic >= (unsigned)mesh.numVerts ||
						mesh.lightPage[ia] >= 0 || mesh.lightPage[ib] >= 0 || mesh.lightPage[ic] >= 0 ) {
						vertexLit = 0;
						break;
					}
				}
				primVertexLit = vertexLit;
			}
			idx = (unsigned *)malloc( (size_t)( run > 0 ? run : 1 ) * sizeof( unsigned ) );
			if ( !idx ) {
				UE_FreeMesh( &mesh );
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
			for ( t = 0; t + 2 < run; t += 3 ) {
				unsigned a = mesh.indices[sections[s].firstIndex + t];
				unsigned b = mesh.indices[sections[s].firstIndex + t + 1];
				unsigned c = mesh.indices[sections[s].firstIndex + t + 2];
				if ( a >= (unsigned)mesh.numVerts || b >= (unsigned)mesh.numVerts || c >= (unsigned)mesh.numVerts ) {
					free( idx );
					UE_FreeMesh( &mesh );
					fprintf( stderr, "*%d index is out of range\n", mi );
					goto done;
				}
				/* Swap once. Interchange reflects the basis and restores A, B, C. */
				idx[t] = a;
				idx[t + 1] = c;
				idx[t + 2] = b;
			}
			if ( primN >= primCap ) {
				int cap = primCap > 0 ? primCap * 2 : 256;
				expPrim_t *grown = (expPrim_t *)realloc( prims, (size_t)cap * sizeof( *prims ) );
				if ( !grown ) {
					free( idx );
					UE_FreeMesh( &mesh );
					fprintf( stderr, "out of memory\n" );
					goto done;
				}
				prims = grown;
				primCap = cap;
			}
			prim = &prims[primN];
			memset( prim, 0, sizeof( *prim ) );
			prim->mesh = drawnN;
			prim->idxCount = run;
			prim->idxOff = PorterBlobAdd( &bin, idx, run * (int)sizeof( unsigned ) );
			free( idx );
			if ( prim->idxOff < 0 ) {
				UE_FreeMesh( &mesh );
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
			Q_strncpyz( prim->shader, sections[s].shader, sizeof( prim->shader ) );
			prim->vertexLit = primVertexLit;
			PorterDescribe( shaderTab, shaderCount, prim );
			primN++;
			drawn[drawnN].primCount++;
			s = e;
		}
		if ( !PorterConcatFamily( &bin, prims, drawn[drawnN].prim0, drawn[drawnN].primCount, 1, &drawn[drawnN].opaqueOff, &drawn[drawnN].opaqueCount ) ||
			!PorterConcatFamily( &bin, prims, drawn[drawnN].prim0, drawn[drawnN].primCount, 0, &drawn[drawnN].blendOff, &drawn[drawnN].blendCount ) ) {
			UE_FreeMesh( &mesh );
			fprintf( stderr, "out of memory\n" );
			goto done;
		}
		models[mi].meshSlot = drawnN;
		drawnN++;
		UE_FreeMesh( &mesh );
	}
	PorterStem( map->name, stem, sizeof( stem ) );
	snprintf( binFile, sizeof( binFile ), "%s.bin", stem );
	PorterJoin( gltfPath, (int)sizeof( gltfPath ), outDir, stem );
	{
		size_t used = strlen( gltfPath );
		if ( used + 5 >= sizeof( gltfPath ) ) {
			fprintf( stderr, "output path is too long\n" );
			goto done;
		}
		memcpy( binPath, gltfPath, used + 1 );
		memcpy( manPath, gltfPath, used + 1 );
		memcpy( gltfPath + used, ".gltf", 6 );
		memcpy( binPath + used, ".bin", 5 );
		memcpy( manPath + used, ".txt", 5 );
	}
	slots = (expSlot_t *)calloc( PORTER_MAX_SLOTS, sizeof( *slots ) );
	if ( !slots || !PorterBuildSlots( &bin, drawn, drawnN, prims, slots, PORTER_MAX_SLOTS, &nslots ) ) {
		fprintf( stderr, "could not build texture slots\n" );
		goto done;
	}
	PorterExtractAlbedo( fp, outDir, slots, nslots, &albedoOk, &albedoMiss );
	{
		int glowOk = 0;
		int glowMiss = 0;
		PorterExtractGlow( fp, outDir, slots, nslots, &glowOk, &glowMiss );
		printf( "glow images %d missing %d\n", glowOk, glowMiss );
	}
	if ( !PorterBuildSky( &bin, fp, outDir, drawn, drawnN, prims, primN, &sky, &albedoOk, &albedoMiss ) ) {
		fprintf( stderr, "could not build the sky dome\n" );
		goto done;
	}
	printf( "albedo images %d missing %d\n", albedoOk, albedoMiss );
	if ( !PorterWriteGltf( &json, binFile, bin.n, drawn, drawnN, slots, nslots, &sky, lightUri ) || !json.data ) {
		fprintf( stderr, "could not build the glTF\n" );
		goto done;
	}
	{
		FILE *out;
		int i, p;
		out = fopen( binPath, "wb" );
		if ( !out || ( bin.n > 0 && fwrite( bin.data, 1, (size_t)bin.n, out ) != (size_t)bin.n ) ) {
			if ( out ) {
				fclose( out );
			}
			fprintf( stderr, "cannot write %s\n", binPath );
			goto done;
		}
		fclose( out );
		out = fopen( gltfPath, "wb" );
		if ( !out || fwrite( json.data, 1, (size_t)json.n, out ) != (size_t)json.n ) {
			if ( out ) {
				fclose( out );
			}
			fprintf( stderr, "cannot write %s\n", gltfPath );
			goto done;
		}
		fclose( out );
		out = fopen( manPath, "wb" );
		if ( !out ) {
			fprintf( stderr, "cannot write %s\n", manPath );
			goto done;
		}
		fprintf( out, "BSP mesh export of %s\n", map->name );
		fprintf( out, "crc %08x\n", map->crc );
		{
			char base[PORTER_NAME];
			char want[PORTER_NAME];
			int hasMap = 0;
			unsigned mapCrc = 0;
			int si;
			PorterBase( map->name, base, (int)sizeof( base ) );
			snprintf( want, sizeof( want ), "%s.map", base );
			for ( si = 0; si < count; si++ ) {
				if ( maps[si].isMap && strcmp( maps[si].name, want ) == 0 ) {
					hasMap = 1;
					mapCrc = maps[si].crc;
					break;
				}
			}
			if ( hasMap ) {
				fprintf( out, "map source %s crc %08x\n", want, mapCrc );
			} else {
				fprintf( out, "map source none\n" );
			}
		}
		fprintf( out, "pak %s\n", PorterPakBase( pakPath ) );
		fprintf( out, "albedo images %d missing %d\n", albedoOk, albedoMiss );
		fprintf( out, "shader scripts %d files, %d definitions, first definition wins\n", scriptCount, shaderCount );
		fprintf( out, "family comes from surfaceparm sky, skyparms, and blendFunc\n" );
		fprintf( out, "a surface with no script is opaque and implicit\n" );
		fprintf( out, "texture is the map, clampmap, or animMap image named like the shader, else the first image\n" );
		fprintf( out, "albedo is the first map image, copied beside the glTF, and is not committed\n" );
		fprintf( out, "tga pictures are written as png\n" );
		fprintf( out, "positions are glTF meters (qx, qz, -qy) * 0.0254\n" );
		fprintf( out, "Unreal Interchange maps (gx, gz, gy) * 100 onto the picture (qx, -qy, qz) * 2.54\n" );
		fprintf( out, "normals are (nx, nz, -ny)\n" );
		fprintf( out, "indices are A, C, B so that reflection restores the picture winding\n" );
		fprintf( out, "uv is the BSP st, unchanged\n" );
		fprintf( out, "lightmap uv is TEXCOORD_1 into %s\n", lightUri[0] ? lightUri : "(none)" );
		fprintf( out, "lightmap pages %d atlas %d by %d\n", atlas.pages, atlas.width, atlas.height );
		fprintf( out, "lightmap bytes are shifted by 1, the GL2 default, and the picture multiplies by 2\n" );
		fprintf( out, "a surface with no lightmap samples the white page and keeps the BSP vertex color in COLOR_0\n" );
		fprintf( out, "vertices stay in BSP file space; entity origins are not baked\n" );
		fprintf( out, "the entity list records lights, misc_model, inline func models, and worldspawn keys\n" );
		fprintf( out, "model and model2 md3 files are separate glTF files and stay in file space\n" );
		fprintf( out, "fog brushes are axial bounds in quake units and are not baked into vertices\n" );
		fprintf( out, "a found picture is base color and emissive\n" );
		fprintf( out, "a missing picture is flat gray\n" );
		fprintf( out, "translucent materials use alpha blend and additive materials add the albedo\n" );
		fprintf( out, "sky triangles are omitted and a dome around the world uses the first sky image\n" );
		fprintf( out, "glTF nodes are the models that have triangles\n" );
		fprintf( out, "each mesh has one primitive per texture\n" );
		fprintf( out, "opaque sections are primitives named modelN\n" );
		fprintf( out, "translucent and additive sections are primitives named modelN_blend\n" );
		fprintf( out, "the sky dome is a mesh named sky and stays off Nanite\n" );
		fprintf( out, "shader names for those primitives stay in this file\n" );
		fprintf( out, "a model that is entirely non-opaque is only modelN_blend\n" );
		fprintf( out, "Nanite belongs on modelN and not on modelN_blend\n" );
		fprintf( out, "a mesh with more than 64 textures is split, as modelN_2, so Nanite can build\n" );
		fprintf( out, "do not commit this geometry\n\n" );
		for ( i = 0; i < numModels; i++ ) {
			fprintf( out, "model *%d verts %d tris %d\n", models[i].index, models[i].verts, models[i].tris );
			if ( models[i].meshSlot < 0 ) {
				continue;
			}
			{
				const expMesh_t *em = &drawn[models[i].meshSlot];
				for ( p = 0; p < em->primCount; p++ ) {
					const expPrim_t *prim = &prims[em->prim0 + p];
					fprintf( out, "  section %d shader %s family %s texture %s source %s odd %s indices %d%s%s\n",
						p,
						prim->shader[0] ? prim->shader : "(none)",
						prim->family,
						prim->texture[0] ? prim->texture : "(none)",
						prim->source[0] ? prim->source : "implicit",
						prim->odd[0] ? prim->odd : "-",
						prim->idxCount,
						prim->glow.present ? " glow " : "",
						prim->glow.present ? prim->glow.texture : "" );
				}
			}
		}
		fprintf( out, "\nneeds a hand assignment\n" );
		for ( i = 0; i < primN; i++ ) {
			int earlier = 0;
			int k;
			if ( !strcmp( prims[i].family, "opaque" ) && !prims[i].odd[0] ) {
				continue;
			}
			for ( k = 0; k < i; k++ ) {
				if ( strcmp( prims[k].shader, prims[i].shader ) == 0 ) {
					earlier = 1;
					break;
				}
			}
			if ( earlier ) {
				continue;
			}
			fprintf( out, "%s family %s texture %s source %s odd %s\n",
				prims[i].shader[0] ? prims[i].shader : "(none)",
				prims[i].family,
				prims[i].texture[0] ? prims[i].texture : "(none)",
				prims[i].source,
				prims[i].odd[0] ? prims[i].odd : "-" );
		}
		{
			int nLight = 0;
			int nInline = 0;
			int nMisc = 0;
			int nFog = 0;
			int nOk = 0;
			int nFail = 0;
			PorterWriteEntities( out, entities, prims, primN, &nLight, &nInline, &nMisc );
			if ( !PorterWriteFogs( out, data, size, shaderTab, shaderCount, &nFog ) ) {
				fprintf( stderr, "could not read fog brushes\n" );
				fclose( out );
				goto done;
			}
			PorterWriteMiscModels( out, fp, pakPath, outDir, entities, &nOk, &nFail );
			printf( "entities lights %d inline %d misc_model %d\n", nLight, nInline, nMisc );
			printf( "fog brushes %d\n", nFog );
			printf( "misc model meshes %d fail %d\n", nOk, nFail );
		}
		fclose( out );
	}
	printf( "%s crc %08x models %d\n", map->name, map->crc, numModels );
	for ( mi = 0; mi < numModels; mi++ ) {
		if ( models[mi].verts > 0 ) {
			int sectionCount = models[mi].meshSlot >= 0 ? drawn[models[mi].meshSlot].primCount : 0;
			printf( "*%d %d verts %d tris sections %d\n", models[mi].index, models[mi].verts, models[mi].tris, sectionCount );
			if ( models[mi].meshSlot >= 0 ) {
				int op = 0;
				int bl = 0;
				int sp;
				const expMesh_t *em = &drawn[models[mi].meshSlot];
				for ( sp = 0; sp < em->primCount; sp++ ) {
					if ( PorterPrimIsOpaque( &prims[em->prim0 + sp] ) ) {
						op++;
					} else {
						bl++;
					}
				}
				printf( "*%d split opaque sections %d blend sections %d\n", models[mi].index, op, bl );
			}
		}
	}
	{
		int nOpaque = 0, nTrans = 0, nAdd = 0, nSky = 0, nScript = 0, nImplicit = 0, nOdd = 0, nGlow = 0;
		int pi;
		for ( pi = 0; pi < primN; pi++ ) {
			if ( !strcmp( prims[pi].family, "sky" ) ) {
				nSky++;
			} else if ( !strcmp( prims[pi].family, "additive" ) ) {
				nAdd++;
			} else if ( !strcmp( prims[pi].family, "translucent" ) ) {
				nTrans++;
			} else {
				nOpaque++;
			}
			if ( !strcmp( prims[pi].source, "script" ) ) {
				nScript++;
			} else {
				nImplicit++;
			}
			if ( prims[pi].odd[0] ) {
				nOdd++;
			}
			if ( prims[pi].glow.present ) {
				nGlow++;
			}
		}
		printf( "shaders %d from %d scripts\n", shaderCount, scriptCount );
		printf( "sections script %d implicit %d odd %d\n", nScript, nImplicit, nOdd );
		printf( "families opaque %d translucent %d additive %d sky %d\n", nOpaque, nTrans, nAdd, nSky );
		printf( "glow sections %d\n", nGlow );
	}
	printf( "wrote %s\n", gltfPath );
	rc = 0;
done:
	PorterBlobFree( &bin );
	PorterTextFree( &json );
	free( shaderTab );
	free( scripts );
	free( prims );
	free( drawn );
	free( models );
	free( sections );
	free( data );
	free( entities );
	free( maps );
	free( slots );
	if ( fp ) {
		fclose( fp );
	}
	return rc;
}

static void PorterTagMatrix( const ueMd3Tag_t *tag, float m[16] ) {
	float col[3][3];
	float origin[3];
	int i;
	PorterToNrm( tag->axis + 0, col[0] );
	PorterToNrm( tag->axis + 3, col[1] );
	PorterToNrm( tag->axis + 6, col[2] );
	PorterToPos( tag->origin, origin );
	memset( m, 0, 16 * sizeof( float ) );
	for ( i = 0; i < 3; i++ ) {
		m[i] = col[0][i];
		m[4 + i] = col[1][i];
		m[8 + i] = col[2][i];
	}
	m[12] = origin[0];
	m[13] = origin[1];
	m[14] = origin[2];
	m[15] = 1.0f;
}

static int PorterExportMd3( const char *pakPath, const char *md3Name, const char *outDir ) {
	FILE *fp = NULL;
	porterMap_t file;
	porterMap_t skins[8];
	unsigned char *data = NULL;
	ueMesh_t mesh;
	ueMd3Pose_t pose;
	ueMd3Surf_t surfs[MD3_MAX_SURFACES];
	float *xyz = NULL;
	float *normals = NULL;
	char *frameNames = NULL;
	porterBlob_t bin;
	porterText_t json;
	char err[160];
	char want[PORTER_NAME];
	char prefix[PORTER_NAME];
	char stem[64];
	char binFile[96];
	char gltfPath[520];
	char binPath[520];
	char manPath[520];
	int skinCount = 0;
	int numSurfs = 0;
	int size = 0;
	int targets = 0;
	int drawn = 0;
	int s, f, v;
	int rc = 1;
	float maxDelta = 0.0f;
	typedef struct md3Prim_s {
		char	name[64];
		char	shader[64];
		int	verts;
		int	posOff, nrmOff, uvOff, jointOff, weightOff, idxOff, idxCount;
		float	pmin[3], pmax[3];
		int	*posDelta;
		int	*nrmDelta;
	} md3Prim_t;
	md3Prim_t *prims = NULL;

	memset( &bin, 0, sizeof( bin ) );
	memset( &json, 0, sizeof( json ) );
	memset( &mesh, 0, sizeof( mesh ) );
	memset( &pose, 0, sizeof( pose ) );
	fp = fopen( pakPath, "rb" );
	if ( !fp ) {
		fprintf( stderr, "cannot open %s\n", pakPath );
		return 1;
	}
	if ( strlen( md3Name ) >= sizeof( want ) ) {
		fprintf( stderr, "md3 path is too long\n" );
		goto done;
	}
	memcpy( want, md3Name, strlen( md3Name ) + 1 );
	PorterLower( want );
	{
		size_t n = strlen( want );
		memcpy( prefix, want, n + 1 );
		if ( n > 4 && strcmp( prefix + n - 4, ".md3" ) == 0 ) {
			prefix[n - 4] = '\0';
		}
	}
	err[0] = '\0';
	if ( !ReadNamed( fp, want, prefix, &file, skins, 8, &skinCount, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", err[0] ? err : "md3 was not found" );
		goto done;
	}
	data = Extract( fp, &file, &size, err, sizeof( err ) );
	if ( !data ) {
		fprintf( stderr, "%s\n", err );
		goto done;
	}
	if ( !UE_LoadMd3Morph( data, size, want, &mesh, &pose, &xyz, &normals, &frameNames, surfs, MD3_MAX_SURFACES, &numSurfs, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", err[0] ? err : "md3 load failed" );
		goto done;
	}
	targets = pose.numFrames > 0 ? pose.numFrames - 1 : 0;
	prims = (md3Prim_t *)calloc( (size_t)( numSurfs > 0 ? numSurfs : 1 ), sizeof( *prims ) );
	if ( !prims ) {
		fprintf( stderr, "out of memory\n" );
		goto done;
	}
	for ( s = 0; s < numSurfs; s++ ) {
		float *pos;
		float *nrm;
		float *uv;
		unsigned *idx;
		int t;
		if ( surfs[s].numVerts <= 0 || surfs[s].numIndices <= 0 ) {
			continue;
		}
		drawn++;
		pos = (float *)malloc( (size_t)surfs[s].numVerts * 3 * sizeof( float ) );
		nrm = (float *)malloc( (size_t)surfs[s].numVerts * 3 * sizeof( float ) );
		uv = (float *)malloc( (size_t)surfs[s].numVerts * 2 * sizeof( float ) );
		idx = (unsigned *)malloc( (size_t)surfs[s].numIndices * sizeof( unsigned ) );
		if ( !pos || !nrm || !uv || !idx ) {
			free( pos );
			free( nrm );
			free( uv );
			free( idx );
			fprintf( stderr, "out of memory\n" );
			goto done;
		}
		prims[drawn - 1].pmin[0] = prims[drawn - 1].pmin[1] = prims[drawn - 1].pmin[2] = 1e30f;
		prims[drawn - 1].pmax[0] = prims[drawn - 1].pmax[1] = prims[drawn - 1].pmax[2] = -1e30f;
		for ( v = 0; v < surfs[s].numVerts; v++ ) {
			int a;
			const float *src = xyz + ( ( 0 * mesh.numVerts + surfs[s].firstVert + v ) * 3 );
			PorterToPos( src, pos + v * 3 );
			PorterToNrm( normals + ( ( surfs[s].firstVert + v ) * 3 ), nrm + v * 3 );
			uv[v * 2] = mesh.verts[surfs[s].firstVert + v].st[0];
			uv[v * 2 + 1] = mesh.verts[surfs[s].firstVert + v].st[1];
			for ( a = 0; a < 3; a++ ) {
				if ( pos[v * 3 + a] < prims[drawn - 1].pmin[a] ) {
					prims[drawn - 1].pmin[a] = pos[v * 3 + a];
				}
				if ( pos[v * 3 + a] > prims[drawn - 1].pmax[a] ) {
					prims[drawn - 1].pmax[a] = pos[v * 3 + a];
				}
			}
		}
		for ( t = 0; t + 2 < surfs[s].numIndices; t += 3 ) {
			idx[t] = mesh.indices[surfs[s].firstIndex + t];
			idx[t + 1] = mesh.indices[surfs[s].firstIndex + t + 2];
			idx[t + 2] = mesh.indices[surfs[s].firstIndex + t + 1];
			idx[t] -= (unsigned)surfs[s].firstVert;
			idx[t + 1] -= (unsigned)surfs[s].firstVert;
			idx[t + 2] -= (unsigned)surfs[s].firstVert;
		}
		prims[drawn - 1].jointOff = -1;
		prims[drawn - 1].weightOff = -1;
		prims[drawn - 1].posOff = PorterBlobAdd( &bin, pos, surfs[s].numVerts * 12 );
		prims[drawn - 1].nrmOff = PorterBlobAdd( &bin, nrm, surfs[s].numVerts * 12 );
		prims[drawn - 1].uvOff = PorterBlobAdd( &bin, uv, surfs[s].numVerts * 8 );
		if ( targets > 0 ) {
			unsigned short *joints;
			float *weights;
			int align;
			/* JOINTS_0 is UNSIGNED_SHORT VEC4, which glTF aligns to 8 bytes. */
			joints = (unsigned short *)calloc( (size_t)surfs[s].numVerts * 4, sizeof( unsigned short ) );
			weights = (float *)malloc( (size_t)surfs[s].numVerts * 4 * sizeof( float ) );
			if ( !joints || !weights ) {
				free( joints );
				free( weights );
				free( pos );
				free( nrm );
				free( uv );
				free( idx );
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
			for ( v = 0; v < surfs[s].numVerts; v++ ) {
				weights[v * 4] = 1.0f;
				weights[v * 4 + 1] = 0.0f;
				weights[v * 4 + 2] = 0.0f;
				weights[v * 4 + 3] = 0.0f;
			}
			align = ( 4 - ( bin.n & 3 ) ) & 3;
			if ( ( ( bin.n + align ) & 7 ) != 0 ) {
				unsigned zero = 0;
				if ( PorterBlobAdd( &bin, &zero, 4 ) < 0 ) {
					free( joints );
					free( weights );
					free( pos );
					free( nrm );
					free( uv );
					free( idx );
					fprintf( stderr, "out of memory\n" );
					goto done;
				}
			}
			prims[drawn - 1].jointOff = PorterBlobAdd( &bin, joints, surfs[s].numVerts * 8 );
			prims[drawn - 1].weightOff = PorterBlobAdd( &bin, weights, surfs[s].numVerts * 16 );
			free( joints );
			free( weights );
		}
		prims[drawn - 1].idxOff = PorterBlobAdd( &bin, idx, surfs[s].numIndices * (int)sizeof( unsigned ) );
		free( pos );
		free( nrm );
		free( uv );
		free( idx );
		if ( prims[drawn - 1].posOff < 0 || prims[drawn - 1].nrmOff < 0 || prims[drawn - 1].uvOff < 0 || prims[drawn - 1].idxOff < 0 || ( targets > 0 && ( prims[drawn - 1].jointOff < 0 || prims[drawn - 1].weightOff < 0 ) ) ) {
			fprintf( stderr, "out of memory\n" );
			goto done;
		}
		Q_strncpyz( prims[drawn - 1].name, surfs[s].name, sizeof( prims[drawn - 1].name ) );
		Q_strncpyz( prims[drawn - 1].shader, surfs[s].shader, sizeof( prims[drawn - 1].shader ) );
		prims[drawn - 1].verts = surfs[s].numVerts;
		prims[drawn - 1].idxCount = surfs[s].numIndices;
		if ( targets > 0 ) {
			prims[drawn - 1].posDelta = (int *)malloc( (size_t)targets * sizeof( int ) );
			prims[drawn - 1].nrmDelta = (int *)malloc( (size_t)targets * sizeof( int ) );
			if ( !prims[drawn - 1].posDelta || !prims[drawn - 1].nrmDelta ) {
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
		}
		for ( f = 1; f < pose.numFrames; f++ ) {
			float *dpos = (float *)malloc( (size_t)surfs[s].numVerts * 3 * sizeof( float ) );
			float *dnrm = (float *)malloc( (size_t)surfs[s].numVerts * 3 * sizeof( float ) );
			if ( !dpos || !dnrm ) {
				free( dpos );
				free( dnrm );
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
			for ( v = 0; v < surfs[s].numVerts; v++ ) {
				float base[3], cur[3], nb[3], nc[3];
				const float *p0 = xyz + ( ( surfs[s].firstVert + v ) * 3 );
				const float *pf = xyz + ( ( f * mesh.numVerts + surfs[s].firstVert + v ) * 3 );
				const float *n0 = normals + ( ( surfs[s].firstVert + v ) * 3 );
				const float *nf = normals + ( ( f * mesh.numVerts + surfs[s].firstVert + v ) * 3 );
				int a;
				float hop = 0.0f;
				PorterToPos( p0, base );
				PorterToPos( pf, cur );
				PorterToNrm( n0, nb );
				PorterToNrm( nf, nc );
				for ( a = 0; a < 3; a++ ) {
					float d = pf[a] - p0[a];
					dpos[v * 3 + a] = cur[a] - base[a];
					dnrm[v * 3 + a] = nc[a] - nb[a];
					if ( d < 0 ) {
						d = -d;
					}
					if ( d > hop ) {
						hop = d;
					}
				}
				if ( hop > maxDelta ) {
					maxDelta = hop;
				}
			}
			prims[drawn - 1].posDelta[f - 1] = PorterBlobAdd( &bin, dpos, surfs[s].numVerts * 12 );
			prims[drawn - 1].nrmDelta[f - 1] = PorterBlobAdd( &bin, dnrm, surfs[s].numVerts * 12 );
			free( dpos );
			free( dnrm );
			if ( prims[drawn - 1].posDelta[f - 1] < 0 || prims[drawn - 1].nrmDelta[f - 1] < 0 ) {
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
		}
	}
	{
		const char *slash = strrchr( prefix, '/' );
		Q_strncpyz( stem, slash ? slash + 1 : prefix, sizeof( stem ) );
	}
	{
		/* UE 5.9 Interchange stores glTF morphs on a skeletal mesh only.
		   One joint, every weight on it, keeps the MD3 frames. */
		int ibmOff = -1;
		int ibmAcc = 0;
		int jointNode = 1 + pose.numTags;
		int skinned = targets > 0 && drawn > 0;
		if ( skinned ) {
			float ibm[16];
			int si;
			memset( ibm, 0, sizeof( ibm ) );
			ibm[0] = ibm[5] = ibm[10] = ibm[15] = 1.0f;
			ibmOff = PorterBlobAdd( &bin, ibm, (int)sizeof( ibm ) );
			if ( ibmOff < 0 ) {
				fprintf( stderr, "out of memory\n" );
				goto done;
			}
			for ( si = 0; si < drawn; si++ ) {
				ibmAcc += 6 + 2 * targets;
			}
		}
	snprintf( binFile, sizeof( binFile ), "%s.bin", stem );
	PorterJoin( gltfPath, (int)sizeof( gltfPath ), outDir, stem );
	{
		size_t used = strlen( gltfPath );
		if ( used + 5 >= sizeof( gltfPath ) ) {
			fprintf( stderr, "output path is too long\n" );
			goto done;
		}
		memcpy( binPath, gltfPath, used + 1 );
		memcpy( manPath, gltfPath, used + 1 );
		memcpy( gltfPath + used, ".gltf", 6 );
		memcpy( binPath + used, ".bin", 5 );
		memcpy( manPath + used, ".txt", 5 );
	}
	if ( !PorterTextAdd( &json, "{\n  \"asset\": {\"version\": \"2.0\", \"generator\": \"ioq3 ue_porter\"},\n  \"scene\": 0,\n  \"scenes\": [{\"nodes\": [0" ) ) {
		goto jsonfail;
	}
	if ( skinned && !PorterTextAddf( &json, ", %d", jointNode ) ) {
		goto jsonfail;
	}
	if ( !PorterTextAdd( &json, "]}],\n  \"nodes\": [" ) ) {
		goto jsonfail;
	}
	if ( !PorterTextAdd( &json, "{\"name\": " ) || !PorterJsonString( &json, stem ) ) {
		goto jsonfail;
	}
	if ( drawn > 0 && !PorterTextAdd( &json, ", \"mesh\": 0" ) ) {
		goto jsonfail;
	}
	if ( skinned && !PorterTextAdd( &json, ", \"skin\": 0" ) ) {
		goto jsonfail;
	}
	if ( pose.numTags > 0 ) {
		if ( !PorterTextAdd( &json, ", \"children\": [" ) ) {
			goto jsonfail;
		}
		for ( s = 0; s < pose.numTags; s++ ) {
			if ( !PorterTextAddf( &json, "%s%d", s ? ", " : "", s + 1 ) ) {
				goto jsonfail;
			}
		}
		if ( !PorterTextAdd( &json, "]" ) ) {
			goto jsonfail;
		}
	}
	if ( !PorterTextAdd( &json, "}" ) ) {
		goto jsonfail;
	}
	for ( s = 0; s < pose.numTags; s++ ) {
		float m[16];
		int e;
		PorterTagMatrix( &pose.tags[s], m );
		if ( !PorterTextAdd( &json, ", {\"name\": " ) || !PorterJsonString( &json, pose.tags[s].name ) || !PorterTextAdd( &json, ", \"matrix\": [" ) ) {
			goto jsonfail;
		}
		for ( e = 0; e < 16; e++ ) {
			if ( !PorterTextAddf( &json, "%s%.8g", e ? ", " : "", m[e] ) ) {
				goto jsonfail;
			}
		}
		if ( !PorterTextAdd( &json, "]}" ) ) {
			goto jsonfail;
		}
	}
	if ( skinned ) {
		if ( !PorterTextAdd( &json, ", {\"name\": \"md3\"}" ) ) {
			goto jsonfail;
		}
	}
	if ( !PorterTextAdd( &json, "]" ) ) {
		goto jsonfail;
	}
	if ( drawn > 0 ) {
		int acc = 0;
		int view = 0;
		if ( !PorterTextAdd( &json, ",\n  \"meshes\": [{\"name\": " ) || !PorterJsonString( &json, stem ) ) {
			goto jsonfail;
		}
		if ( skinned ) {
			int fi;
			if ( !PorterTextAdd( &json, ", \"extras\": {\"targetNames\": [" ) ) {
				goto jsonfail;
			}
			for ( fi = 1; fi < pose.numFrames; fi++ ) {
				const char *frameName = frameNames + fi * 16;
				if ( !PorterTextAdd( &json, fi > 1 ? ", " : "" ) || !PorterJsonString( &json, frameName[0] ? frameName : "frame" ) ) {
					goto jsonfail;
				}
			}
			if ( !PorterTextAdd( &json, "]}" ) ) {
				goto jsonfail;
			}
		}
		if ( !PorterTextAdd( &json, ", \"primitives\": [" ) ) {
			goto jsonfail;
		}
		for ( s = 0; s < drawn; s++ ) {
			int posAcc = acc++;
			int nrmAcc = acc++;
			int uvAcc = acc++;
			int jointsAcc = skinned ? acc++ : -1;
			int weightsAcc = skinned ? acc++ : -1;
			int idxAcc = acc++;
			int ti;
			if ( skinned ) {
				if ( !PorterTextAddf( &json, "%s{\"attributes\": {\"POSITION\": %d, \"NORMAL\": %d, \"TEXCOORD_0\": %d, \"JOINTS_0\": %d, \"WEIGHTS_0\": %d}, \"indices\": %d, \"extras\": {\"surface\": ", s ? ", " : "", posAcc, nrmAcc, uvAcc, jointsAcc, weightsAcc, idxAcc ) ) {
					goto jsonfail;
				}
			} else if ( !PorterTextAddf( &json, "%s{\"attributes\": {\"POSITION\": %d, \"NORMAL\": %d, \"TEXCOORD_0\": %d}, \"indices\": %d, \"extras\": {\"surface\": ", s ? ", " : "", posAcc, nrmAcc, uvAcc, idxAcc ) ) {
				goto jsonfail;
			}
			if ( !PorterJsonString( &json, prims[s].name ) || !PorterTextAdd( &json, ", \"shader\": " ) || !PorterJsonString( &json, prims[s].shader ) ) {
				goto jsonfail;
			}
			if ( !PorterTextAdd( &json, "}" ) ) {
				goto jsonfail;
			}
			if ( targets > 0 ) {
				if ( !PorterTextAdd( &json, ", \"targets\": [" ) ) {
					goto jsonfail;
				}
				for ( ti = 0; ti < targets; ti++ ) {
					int pAcc = acc++;
					int nAcc = acc++;
					if ( !PorterTextAddf( &json, "%s{\"POSITION\": %d, \"NORMAL\": %d}", ti ? ", " : "", pAcc, nAcc ) ) {
						goto jsonfail;
					}
				}
				if ( !PorterTextAdd( &json, "]" ) ) {
					goto jsonfail;
				}
			}
			if ( !PorterTextAdd( &json, "}" ) ) {
				goto jsonfail;
			}
		}
		if ( targets > 0 ) {
			if ( !PorterTextAdd( &json, "], \"weights\": [" ) ) {
				goto jsonfail;
			}
			for ( f = 0; f < targets; f++ ) {
				if ( !PorterTextAddf( &json, "%s0", f ? ", " : "" ) ) {
					goto jsonfail;
				}
			}
			if ( !PorterTextAdd( &json, "]}" ) ) {
				goto jsonfail;
			}
		} else if ( !PorterTextAdd( &json, "]}" ) ) {
			goto jsonfail;
		}
		if ( skinned ) {
			if ( !PorterTextAddf( &json, "],\n  \"skins\": [{\"name\": \"md3\", \"inverseBindMatrices\": %d, \"joints\": [%d]}],\n  \"accessors\": [", ibmAcc, jointNode ) ) {
				goto jsonfail;
			}
		} else if ( !PorterTextAdd( &json, "],\n  \"accessors\": [" ) ) {
			goto jsonfail;
		}
		view = 0;
		for ( s = 0; s < drawn; s++ ) {
			int ti;
			if ( !PorterTextAddf( &json, "%s{\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\", \"min\": [%.8g, %.8g, %.8g], \"max\": [%.8g, %.8g, %.8g]}",
				view ? ", " : "", view, prims[s].verts, prims[s].pmin[0], prims[s].pmin[1], prims[s].pmin[2], prims[s].pmax[0], prims[s].pmax[1], prims[s].pmax[2] ) ) {
				goto jsonfail;
			}
			view++;
			if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\"}", view, prims[s].verts ) ) {
				goto jsonfail;
			}
			view++;
			if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC2\"}", view, prims[s].verts ) ) {
				goto jsonfail;
			}
			view++;
			if ( skinned ) {
				if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5123, \"count\": %d, \"type\": \"VEC4\"}", view, prims[s].verts ) ) {
					goto jsonfail;
				}
				view++;
				if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC4\"}", view, prims[s].verts ) ) {
					goto jsonfail;
				}
				view++;
			}
			if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5125, \"count\": %d, \"type\": \"SCALAR\"}", view, prims[s].idxCount ) ) {
				goto jsonfail;
			}
			view++;
			for ( ti = 0; ti < targets; ti++ ) {
				if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\"}", view, prims[s].verts ) ) {
					goto jsonfail;
				}
				view++;
				if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": %d, \"type\": \"VEC3\"}", view, prims[s].verts ) ) {
					goto jsonfail;
				}
				view++;
			}
			(void)ti;
		}
		if ( skinned ) {
			if ( view != ibmAcc ) {
				fprintf( stderr, "skin accessor index drifted\n" );
				goto done;
			}
			if ( !PorterTextAddf( &json, ", {\"bufferView\": %d, \"componentType\": 5126, \"count\": 1, \"type\": \"MAT4\"}", view ) ) {
				goto jsonfail;
			}
			view++;
		}
		if ( !PorterTextAdd( &json, "],\n  \"bufferViews\": [" ) ) {
			goto jsonfail;
		}
		view = 0;
		for ( s = 0; s < drawn; s++ ) {
			int ti;
			if ( !PorterTextAddf( &json, "%s{\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", view ? ", " : "", prims[s].posOff, prims[s].verts * 12 ) ) {
				goto jsonfail;
			}
			view++;
			if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", prims[s].nrmOff, prims[s].verts * 12 ) ) {
				goto jsonfail;
			}
			view++;
			if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34962}", prims[s].uvOff, prims[s].verts * 8 ) ) {
				goto jsonfail;
			}
			view++;
			if ( skinned ) {
				if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d}", prims[s].jointOff, prims[s].verts * 8 ) ) {
					goto jsonfail;
				}
				view++;
				if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d}", prims[s].weightOff, prims[s].verts * 16 ) ) {
					goto jsonfail;
				}
				view++;
			}
			if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d, \"target\": 34963}", prims[s].idxOff, prims[s].idxCount * 4 ) ) {
				goto jsonfail;
			}
			view++;
			for ( ti = 0; ti < targets; ti++ ) {
				if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d}", prims[s].posDelta[ti], prims[s].verts * 12 ) ) {
					goto jsonfail;
				}
				view++;
				if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": %d}", prims[s].nrmDelta[ti], prims[s].verts * 12 ) ) {
					goto jsonfail;
				}
				view++;
			}
		}
		if ( skinned ) {
			if ( !PorterTextAddf( &json, ", {\"buffer\": 0, \"byteOffset\": %d, \"byteLength\": 64}", ibmOff ) ) {
				goto jsonfail;
			}
		}
		if ( !PorterTextAddf( &json, "],\n  \"buffers\": [{\"uri\": \"%s\", \"byteLength\": %d}]", binFile, bin.n ) ) {
			goto jsonfail;
		}
		(void)acc;
	}
	if ( !PorterTextAdd( &json, "\n}\n" ) ) {
		goto jsonfail;
	}
	}
	{
		FILE *out = fopen( binPath, "wb" );
		if ( !out || ( bin.n > 0 && fwrite( bin.data, 1, (size_t)bin.n, out ) != (size_t)bin.n ) ) {
			if ( out ) {
				fclose( out );
			}
			fprintf( stderr, "cannot write %s\n", binPath );
			goto done;
		}
		fclose( out );
		out = fopen( gltfPath, "wb" );
		if ( !out || !json.data || fwrite( json.data, 1, (size_t)json.n, out ) != (size_t)json.n ) {
			if ( out ) {
				fclose( out );
			}
			fprintf( stderr, "cannot write %s\n", gltfPath );
			goto done;
		}
		fclose( out );
		out = fopen( manPath, "wb" );
		if ( !out ) {
			fprintf( stderr, "cannot write %s\n", manPath );
			goto done;
		}
		fprintf( out, "MD3 mesh export of %s\n", want );
		fprintf( out, "crc %08x\n", file.crc );
		fprintf( out, "pak %s\n", PorterPakBase( pakPath ) );
		fprintf( out, "frames %d\n", pose.numFrames );
		fprintf( out, "verts %d\n", mesh.numVerts );
		fprintf( out, "tris %d\n", mesh.numIndices / 3 );
		fprintf( out, "surfaces %d\n", drawn );
		fprintf( out, "tags %d\n", pose.numTags );
		fprintf( out, "morph targets are displacements from frame 0\n" );
		fprintf( out, "weights are 0, so the imported pose is frame 0\n" );
		if ( targets > 0 && drawn > 0 ) {
			fprintf( out, "one joint named md3 skins every vertex so Interchange keeps the morph targets\n" );
		}
		fprintf( out, "Nanite does not take morph targets\n" );
		fprintf( out, "positions are glTF meters (qx, qz, -qy) * 0.0254\n" );
		fprintf( out, "tag sockets use the frame 0 origin and axis in that same space\n" );
		fprintf( out, "indices are A, C, B so that Interchange reflection restores the picture winding\n" );
		fprintf( out, "textures not copied\n" );
		fprintf( out, "material slot is the glTF primitive index\n" );
		fprintf( out, "do not commit this geometry\n\n" );
		for ( f = 0; f < pose.numFrames; f++ ) {
			fprintf( out, "frame %d %s\n", f, frameNames + f * 16 );
		}
		fprintf( out, "\n" );
		for ( s = 0; s < pose.numTags; s++ ) {
			const ueMd3Tag_t *tag = &pose.tags[s];
			float g[3];
			PorterToPos( tag->origin, g );
			fprintf( out, "tag %s frame 0 quake %.4f %.4f %.4f gltf %.6f %.6f %.6f\n", tag->name, tag->origin[0], tag->origin[1], tag->origin[2], g[0], g[1], g[2] );
		}
		fprintf( out, "\n" );
		for ( s = 0; s < drawn; s++ ) {
			fprintf( out, "surface %s shader %s verts %d tris %d\n", prims[s].name, prims[s].shader[0] ? prims[s].shader : "(none)", prims[s].verts, prims[s].idxCount / 3 );
		}
		for ( s = 0; s < skinCount; s++ ) {
			unsigned char *raw;
			char *text;
			int textSize = 0;
			char *line;
			fprintf( out, "\nskin %s\n", skins[s].name );
			if ( skins[s].uncomp == 0 ) {
				continue;
			}
			raw = Extract( fp, &skins[s], &textSize, err, sizeof( err ) );
			if ( !raw ) {
				fprintf( out, "  FAIL %s\n", err );
				continue;
			}
			text = (char *)malloc( (size_t)textSize + 1 );
			if ( !text ) {
				free( raw );
				fprintf( out, "  FAIL out of memory\n" );
				continue;
			}
			memcpy( text, raw, (size_t)textSize );
			text[textSize] = '\0';
			free( raw );
			line = text;
			while ( line && *line ) {
				char *nl = strchr( line, '\n' );
				char *comma;
				if ( nl ) {
					*nl = '\0';
				}
				{
					size_t ln = strlen( line );
					if ( ln > 0 && line[ln - 1] == '\r' ) {
						line[ln - 1] = '\0';
					}
				}
				comma = strchr( line, ',' );
				if ( comma && line[0] && line[0] != '/' ) {
					char surfName[64];
					char image[96];
					int slot = -1;
					int si;
					*comma = '\0';
					Q_strncpyz( surfName, line, sizeof( surfName ) );
					Q_strncpyz( image, comma + 1, sizeof( image ) );
					if ( surfName[0] ) {
						for ( si = 0; si < drawn; si++ ) {
							if ( !Q_stricmp( prims[si].name, surfName ) ) {
								slot = si;
								break;
							}
						}
						if ( slot >= 0 ) {
							fprintf( out, "  slot %d surface %s texture %s\n", slot, surfName, image[0] ? image : "-" );
						} else {
							fprintf( out, "  slot - surface %s texture %s\n", surfName, image[0] ? image : "-" );
						}
					}
				}
				if ( !nl ) {
					break;
				}
				line = nl + 1;
			}
			free( text );
		}
		fclose( out );
	}
	printf( "%s frames %d verts %d tris %d surfaces %d tags %d skins %d morphs %d\n", want, pose.numFrames, mesh.numVerts, mesh.numIndices / 3, drawn, pose.numTags, skinCount, targets );
	if ( mesh.numVerts > 0 ) {
		printf( "sample vert0 quake %.4f %.4f %.4f\n", xyz[0], xyz[1], xyz[2] );
	}
	printf( "max frame delta %.4f quake units\n", maxDelta );
	for ( s = 0; s < pose.numTags && s < 4; s++ ) {
		printf( "tag %s %.3f %.3f %.3f\n", pose.tags[s].name, pose.tags[s].origin[0], pose.tags[s].origin[1], pose.tags[s].origin[2] );
	}
	printf( "wrote %s\n", gltfPath );
	rc = 0;
	goto done;
jsonfail:
	fprintf( stderr, "could not build the glTF\n" );
done:
	if ( prims ) {
		for ( s = 0; s < drawn; s++ ) {
			free( prims[s].posDelta );
			free( prims[s].nrmDelta );
		}
		free( prims );
	}
	UE_FreeMesh( &mesh );
	UE_FreePose( &pose );
	free( xyz );
	free( normals );
	free( frameNames );
	free( data );
	PorterBlobFree( &bin );
	PorterTextFree( &json );
	if ( fp ) {
		fclose( fp );
	}
	return rc;
}

/* Read the manifest PorterExport just wrote. Geometry stays in that file. */
static int PorterReadExportSummary( const char *txtPath, int *verts, int *tris, int *fogs, int *miscOk, int *miscFail ) {
	FILE *in;
	char line[512];
	int sawWorld = 0;

	*verts = 0;
	*tris = 0;
	*fogs = 0;
	*miscOk = 0;
	*miscFail = 0;
	in = fopen( txtPath, "rb" );
	if ( !in ) {
		return 0;
	}
	while ( fgets( line, (int)sizeof( line ), in ) ) {
		int v = 0;
		int t = 0;
		int idx = 0;
		if ( sscanf( line, "model *0 verts %d tris %d", &v, &t ) == 2 ) {
			*verts = v;
			*tris = t;
			sawWorld = 1;
		} else if ( sscanf( line, "fog %d shader", &idx ) == 1 ) {
			( *fogs )++;
		} else if ( strncmp( line, "model models/", 13 ) == 0 ) {
			( *miscOk )++;
		} else if ( strncmp( line, "FAIL ", 5 ) == 0 ) {
			( *miscFail )++;
		}
	}
	fclose( in );
	return sawWorld;
}

static int PorterBatch( const char *pakPath, const char *outDir, const char *reportPath ) {
	FILE *fp = NULL;
	FILE *out = NULL;
	porterMap_t *maps = NULL;
	char err[160];
	int count = 0;
	int i;
	int bspOnly = 0;
	int withMap = 0;
	int ok = 0;
	int failed = 0;

	fp = fopen( pakPath, "rb" );
	if ( !fp ) {
		fprintf( stderr, "cannot open %s\n", pakPath );
		return 1;
	}
	maps = (porterMap_t *)calloc( PORTER_MAX_MAPS, sizeof( *maps ) );
	if ( !maps ) {
		fprintf( stderr, "out of memory\n" );
		fclose( fp );
		return 1;
	}
	err[0] = '\0';
	if ( !ReadMaps( fp, maps, PORTER_MAX_MAPS, &count, err, sizeof( err ) ) ) {
		fprintf( stderr, "%s\n", err );
		free( maps );
		fclose( fp );
		return 1;
	}
	fclose( fp );
	fp = NULL;
	qsort( maps, (size_t)count, sizeof( *maps ), CmpMap );
	out = fopen( reportPath, "wb" );
	if ( !out ) {
		fprintf( stderr, "cannot write %s\n", reportPath );
		free( maps );
		return 1;
	}
	fprintf( out, "BSP glTF batch of %s\n", PorterPakBase( pakPath ) );
	fprintf( out, "q3map2 was not run. A .map is recorded and not converted.\n" );
	fprintf( out, "Each BSP row is one glTF export. Geometry stays in the output directory.\n" );
	fprintf( out, "Nodraw and flares are skipped. Patches use the spike tessellation.\n\n" );
	fprintf( out, "BSP export\n" );
	for ( i = 0; i < count; i++ ) {
		char stem[64];
		char manPath[520];
		size_t used;
		int verts = 0;
		int tris = 0;
		int fogs = 0;
		int miscOk = 0;
		int miscFail = 0;
		if ( maps[i].isMap ) {
			continue;
		}
		if ( HasMapSource( maps, count, maps[i].name ) ) {
			withMap++;
			fprintf( out, "%s  has-map  crc %08x  left for the brush path\n", maps[i].name, maps[i].crc );
			fflush( out );
			continue;
		}
		bspOnly++;
		printf( "batch %s\n", maps[i].name );
		fflush( stdout );
		PorterStem( maps[i].name, stem, (int)sizeof( stem ) );
		PorterJoin( manPath, (int)sizeof( manPath ), outDir, stem );
		used = strlen( manPath );
		if ( used + 5 >= sizeof( manPath ) ) {
			failed++;
			fprintf( out, "%s  FAIL  output path is too long\n", maps[i].name );
			fflush( out );
			continue;
		}
		memcpy( manPath + used, ".txt", 5 );
		if ( PorterExport( pakPath, maps[i].name, outDir ) != 0 ) {
			failed++;
			fprintf( out, "%s  FAIL  export failed\n", maps[i].name );
			fflush( out );
			continue;
		}
		if ( !PorterReadExportSummary( manPath, &verts, &tris, &fogs, &miscOk, &miscFail ) ) {
			failed++;
			fprintf( out, "%s  FAIL  manifest missing\n", maps[i].name );
			fflush( out );
			continue;
		}
		ok++;
		fprintf( out, "%s  ok  crc %08x  world %d verts %d tris  fog %d  misc %d ok %d missing\n",
			maps[i].name, maps[i].crc, verts, tris, fogs, miscOk, miscFail );
		fflush( out );
	}
	fprintf( out, "\nmaps with a .map: %d\n", withMap );
	fprintf( out, ".map batch: q3map2 was not run, converted 0, failures 0\n" );
	fprintf( out, "bsp exports ok: %d\n", ok );
	fprintf( out, "bsp failures: %d\n", failed );
	fclose( out );
	free( maps );
	printf( "wrote %s  ok %d  failures %d  with-map %d\n", reportPath, ok, failed, withMap );
	return failed ? 1 : 0;
}

int main( int argc, char **argv ) {
	if ( argc == 5 && strcmp( argv[1], "export" ) == 0 ) {
		return PorterExport( argv[2], argv[3], argv[4] );
	}
	if ( argc == 5 && strcmp( argv[1], "batch" ) == 0 ) {
		return PorterBatch( argv[2], argv[3], argv[4] );
	}
	if ( argc == 5 && strcmp( argv[1], "md3" ) == 0 ) {
		return PorterExportMd3( argv[2], argv[3], argv[4] );
	}
	if ( argc != 3 ) {
		fprintf( stderr, "usage: ue_porter <pak0.pk3> <report.txt>\n" );
		fprintf( stderr, "       ue_porter export <pak0.pk3> <maps/name.bsp> <outdir>\n" );
		fprintf( stderr, "       ue_porter batch <pak0.pk3> <outdir> <report.txt>\n" );
		fprintf( stderr, "       ue_porter md3 <pak0.pk3> <models/name.md3> <outdir>\n" );
		return 1;
	}
	return PorterRun( argv[1], argv[2] );
}
