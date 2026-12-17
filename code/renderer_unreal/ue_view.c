/*
===========================================================================
Picture process for the phase 0 spike.

  ue_spike_view                 listen on 127.0.0.1:27971 and draw
  ue_spike_view --selftest bsp check q3dm1 geometry and a moving door

The world mesh is drawn at the identity. Every other mesh is drawn with
the entity origin and axis, which is the same transform Quake applies.
===========================================================================
*/

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "../qcommon/q_shared.h"
#include "ue_mesh.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* q_shared.c calls these. The viewer is not linked to the client. */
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

#define VIEW_W 960
#define VIEW_H 540
#define VIEW_MAX_MESH 8

static ueMesh_t g_meshes[VIEW_MAX_MESH];
static int g_numMeshes;
static unsigned char *g_color;
static float *g_z;

static unsigned RU16( const unsigned char *p ) {
	return (unsigned)p[0] | ( (unsigned)p[1] << 8 );
}

static unsigned RU32( const unsigned char *p ) {
	return (unsigned)p[0] | ( (unsigned)p[1] << 8 ) | ( (unsigned)p[2] << 16 ) | ( (unsigned)p[3] << 24 );
}

static float RF32( const unsigned char *p ) {
	unsigned u = RU32( p );
	float f;
	memcpy( &f, &u, 4 );
	return f;
}

static int UE_FindMesh( const char *name ) {
	int i;
	for ( i = 0; i < g_numMeshes; i++ ) {
		if ( !strcmp( g_meshes[i].name, name ) ) {
			return i;
		}
	}
	return -1;
}

static int UE_StoreParsed( ueMesh_t *mesh ) {
	int slot = UE_FindMesh( mesh->name );
	if ( slot < 0 ) {
		if ( g_numMeshes >= VIEW_MAX_MESH ) {
			UE_FreeMesh( mesh );
			return 0;
		}
		slot = g_numMeshes++;
	} else {
		UE_FreeMesh( &g_meshes[slot] );
	}
	g_meshes[slot] = *mesh;
	return 1;
}

/* Returns 1 on a full message, 0 on a short buffer, -1 on a bad message. */
static int UE_Parse( const unsigned char *buf, int len ) {
	unsigned type;
	const unsigned char *p;
	int left;

	if ( len < 4 ) {
		return 0;
	}
	type = RU32( buf );
	p = buf + 4;
	left = len - 4;
	if ( type == UE_MSG_HELLO ) {
		return left >= 8 ? 1 : -1;
	}
	if ( type == UE_MSG_MESH ) {
		unsigned nameLen, numVerts, numIndices, numFrames;
		ueMesh_t mesh;
		unsigned i;
		if ( left < 2 ) {
			return -1;
		}
		nameLen = RU16( p );
		p += 2;
		left -= 2;
		if ( nameLen > UE_NAME_MAX || left < (int)nameLen + 12 ) {
			return -1;
		}
		memset( &mesh, 0, sizeof( mesh ) );
		memcpy( mesh.name, p, nameLen );
		mesh.name[nameLen] = '\0';
		p += nameLen;
		left -= (int)nameLen;
		numVerts = RU32( p );
		numIndices = RU32( p + 4 );
		numFrames = RU32( p + 8 );
		p += 12;
		left -= 12;
		if ( numFrames != 1 || left < (int)( numVerts * 32u + numIndices * 4u ) ) {
			return -1;
		}
		mesh.numVerts = (int)numVerts;
		mesh.numIndices = (int)numIndices;
		mesh.verts = (ueVertex_t *)calloc( numVerts ? numVerts : 1, sizeof( ueVertex_t ) );
		mesh.indices = (unsigned *)calloc( numIndices ? numIndices : 1, sizeof( unsigned ) );
		if ( !mesh.verts || !mesh.indices ) {
			UE_FreeMesh( &mesh );
			return -1;
		}
		for ( i = 0; i < numVerts; i++ ) {
			mesh.verts[i].xyz[0] = RF32( p + 0 );
			mesh.verts[i].xyz[1] = RF32( p + 4 );
			mesh.verts[i].xyz[2] = RF32( p + 8 );
			mesh.verts[i].st[0] = RF32( p + 12 );
			mesh.verts[i].st[1] = RF32( p + 16 );
			mesh.verts[i].normal[0] = RF32( p + 20 );
			mesh.verts[i].normal[1] = RF32( p + 24 );
			mesh.verts[i].normal[2] = RF32( p + 28 );
			p += 32;
		}
		for ( i = 0; i < numIndices; i++ ) {
			mesh.indices[i] = RU32( p );
			p += 4;
		}
		UE_StoreParsed( &mesh );
		return 1;
	}
	if ( type == UE_MSG_FRAME ) {
		return 1;
	}
	/* Image and quad packets are for the Unreal picture. Ignore them. */
	return 1;
}

static void UE_ParseFrame( const unsigned char *buf, int len, ueFrame_t *frame ) {
	const unsigned char *p = buf + 4;
	int i, k, n;

	memset( frame, 0, sizeof( *frame ) );
	/* type + origin + axis + fov + time + flags + entity count */
	if ( len < 70 ) {
		return;
	}
	for ( i = 0; i < 3; i++ ) {
		frame->origin[i] = RF32( p );
		p += 4;
	}
	for ( i = 0; i < 9; i++ ) {
		frame->axis[i] = RF32( p );
		p += 4;
	}
	frame->fov_x = RF32( p );
	p += 4;
	frame->fov_y = RF32( p );
	p += 4;
	frame->time = (int)RU32( p );
	p += 4;
	frame->rdflags = (int)RU32( p );
	p += 4;
	n = (int)RU16( p );
	p += 2;
	if ( n > UE_SPIKE_MAX_ENTS ) {
		n = UE_SPIKE_MAX_ENTS;
	}
	for ( i = 0; i < n; i++ ) {
		unsigned nameLen;
		ueDrawEnt_t *e = &frame->ents[frame->numEnts];
		if ( p + 2 > buf + len ) {
			break;
		}
		nameLen = RU16( p );
		p += 2;
		if ( nameLen > UE_NAME_MAX || p + nameLen + 80 > buf + len ) {
			break;
		}
		memcpy( e->name, p, nameLen );
		e->name[nameLen] = '\0';
		p += nameLen;
		for ( k = 0; k < 3; k++ ) {
			e->origin[k] = RF32( p );
			p += 4;
		}
		for ( k = 0; k < 9; k++ ) {
			e->axis[k] = RF32( p );
			p += 4;
		}
		e->frame = (int)RU32( p );
		p += 4;
		e->oldframe = (int)RU32( p );
		p += 4;
		e->backlerp = RF32( p );
		p += 4;
		e->renderfx = (int)RU32( p );
		p += 4;
		e->reType = (int)RU32( p );
		p += 4;
		p += 4;
		e->skin = (int)RU32( p );
		p += 4;
		e->shell = (int)RU32( p );
		p += 4;
		frame->numEnts++;
	}
}

static void UE_Xform( const float *xyz, const float *origin, const float *axis, float *out ) {
	out[0] = origin[0] + axis[0] * xyz[0] + axis[3] * xyz[1] + axis[6] * xyz[2];
	out[1] = origin[1] + axis[1] * xyz[0] + axis[4] * xyz[1] + axis[7] * xyz[2];
	out[2] = origin[2] + axis[2] * xyz[0] + axis[5] * xyz[1] + axis[8] * xyz[2];
}

static int UE_Project( const float *world, const ueFrame_t *cam, float *sx, float *sy, float *invz ) {
	float rel[3], x, y, z, px, py;
	float fx, fy;
	rel[0] = world[0] - cam->origin[0];
	rel[1] = world[1] - cam->origin[1];
	rel[2] = world[2] - cam->origin[2];
	z = rel[0] * cam->axis[0] + rel[1] * cam->axis[1] + rel[2] * cam->axis[2];
	x = -( rel[0] * cam->axis[3] + rel[1] * cam->axis[4] + rel[2] * cam->axis[5] );
	y = rel[0] * cam->axis[6] + rel[1] * cam->axis[7] + rel[2] * cam->axis[8];
	if ( z < 1.0f ) {
		return 0;
	}
	fx = tanf( cam->fov_x * 0.00872665f );
	fy = tanf( cam->fov_y * 0.00872665f );
	if ( fx < 0.01f ) {
		fx = 0.01f;
	}
	if ( fy < 0.01f ) {
		fy = 0.01f;
	}
	px = ( x / z ) / fx;
	py = ( y / z ) / fy;
	*sx = ( px * 0.5f + 0.5f ) * (float)VIEW_W;
	*sy = ( 0.5f - py * 0.5f ) * (float)VIEW_H;
	*invz = 1.0f / z;
	return 1;
}

static void UE_ClearTarget( void ) {
	memset( g_color, 12, (size_t)VIEW_W * VIEW_H * 3 );
	memset( g_z, 0, (size_t)VIEW_W * VIEW_H * sizeof( float ) );
}

static void UE_Tri( float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2, float z2, unsigned rgb ) {
	float minx = x0, maxx = x0, miny = y0, maxy = y0;
	int x, y;
	float area;
	if ( x1 < minx ) minx = x1;
	if ( x2 < minx ) minx = x2;
	if ( y1 < miny ) miny = y1;
	if ( y2 < miny ) miny = y2;
	if ( x1 > maxx ) maxx = x1;
	if ( x2 > maxx ) maxx = x2;
	if ( y1 > maxy ) maxy = y1;
	if ( y2 > maxy ) maxy = y2;
	if ( maxx < 0 || maxy < 0 || minx >= VIEW_W || miny >= VIEW_H ) {
		return;
	}
	area = ( x1 - x0 ) * ( y2 - y0 ) - ( x2 - x0 ) * ( y1 - y0 );
	if ( area < 0 ) {
		float tx = x1, ty = y1, tz = z1;
		x1 = x2; y1 = y2; z1 = z2;
		x2 = tx; y2 = ty; z2 = tz;
		area = -area;
	}
	if ( area < 0.5f ) {
		return;
	}
	if ( minx < 0 ) minx = 0;
	if ( miny < 0 ) miny = 0;
	if ( maxx > VIEW_W - 1 ) maxx = VIEW_W - 1;
	if ( maxy > VIEW_H - 1 ) maxy = VIEW_H - 1;
	for ( y = (int)miny; y <= (int)maxy; y++ ) {
		for ( x = (int)minx; x <= (int)maxx; x++ ) {
			float px = (float)x + 0.5f;
			float py = (float)y + 0.5f;
			float w0 = ( x1 - px ) * ( y2 - py ) - ( x2 - px ) * ( y1 - py );
			float w1 = ( x2 - px ) * ( y0 - py ) - ( x0 - px ) * ( y2 - py );
			float w2 = ( x0 - px ) * ( y1 - py ) - ( x1 - px ) * ( y0 - py );
			float invz;
			int ofs;
			if ( w0 < 0 || w1 < 0 || w2 < 0 ) {
				continue;
			}
			w0 /= area;
			w1 /= area;
			w2 /= area;
			invz = w0 * z0 + w1 * z1 + w2 * z2;
			ofs = y * VIEW_W + x;
			if ( invz > g_z[ofs] ) {
				g_z[ofs] = invz;
				g_color[ofs * 3 + 0] = (unsigned char)( ( rgb >> 16 ) & 255 );
				g_color[ofs * 3 + 1] = (unsigned char)( ( rgb >> 8 ) & 255 );
				g_color[ofs * 3 + 2] = (unsigned char)( rgb & 255 );
			}
		}
	}
}

static void UE_DrawMesh( const ueMesh_t *mesh, const float *origin, const float *axis, const ueFrame_t *cam, unsigned rgb ) {
	int i;
	for ( i = 0; i + 2 < mesh->numIndices; i += 3 ) {
		unsigned ia = mesh->indices[i];
		unsigned ib = mesh->indices[i + 1];
		unsigned ic = mesh->indices[i + 2];
		float a[3], b[3], c[3];
		float x0, y0, z0, x1, y1, z1, x2, y2, z2;
		if ( ia >= (unsigned)mesh->numVerts || ib >= (unsigned)mesh->numVerts || ic >= (unsigned)mesh->numVerts ) {
			continue;
		}
		UE_Xform( mesh->verts[ia].xyz, origin, axis, a );
		UE_Xform( mesh->verts[ib].xyz, origin, axis, b );
		UE_Xform( mesh->verts[ic].xyz, origin, axis, c );
		if ( !UE_Project( a, cam, &x0, &y0, &z0 ) || !UE_Project( b, cam, &x1, &y1, &z1 ) || !UE_Project( c, cam, &x2, &y2, &z2 ) ) {
			continue;
		}
		UE_Tri( x0, y0, z0, x1, y1, z1, x2, y2, z2, rgb );
	}
}

static void UE_Identity( float *origin, float *axis ) {
	memset( origin, 0, sizeof( float ) * 3 );
	memset( axis, 0, sizeof( float ) * 9 );
	axis[0] = axis[4] = axis[8] = 1.0f;
}

static unsigned UE_ColorFor( const char *name ) {
	if ( name[0] == '*' && strcmp( name, "*0" ) != 0 ) {
		return 0xE04040;
	}
	if ( strstr( name, "players" ) ) {
		return 0x30C060;
	}
	return 0xC8C8D0;
}

static void UE_DrawFrame( const ueFrame_t *cam ) {
	int i, e;
	float origin[3];
	float axis[9];
	UE_ClearTarget();
	UE_Identity( origin, axis );
	for ( i = 0; i < g_numMeshes; i++ ) {
		if ( !strcmp( g_meshes[i].name, "*0" ) ) {
			UE_DrawMesh( &g_meshes[i], origin, axis, cam, UE_ColorFor( "*0" ) );
		}
	}
	for ( e = 0; e < cam->numEnts; e++ ) {
		int slot = UE_FindMesh( cam->ents[e].name );
		if ( slot < 0 || !strcmp( cam->ents[e].name, "*0" ) ) {
			continue;
		}
		UE_DrawMesh( &g_meshes[slot], cam->ents[e].origin, cam->ents[e].axis, cam, UE_ColorFor( cam->ents[e].name ) );
	}
}

static int UE_CountLit( const unsigned char *color ) {
	int i, n = 0;
	for ( i = 0; i < VIEW_W * VIEW_H; i++ ) {
		if ( color[i * 3] != 12 || color[i * 3 + 1] != 12 || color[i * 3 + 2] != 12 ) {
			n++;
		}
	}
	return n;
}

static void UE_LookAt( ueFrame_t *cam, const float *eye, const float *target ) {
	float f[3], l[3], u[3];
	float len, up[3];
	int i;
	for ( i = 0; i < 3; i++ ) {
		f[i] = target[i] - eye[i];
	}
	len = sqrtf( f[0] * f[0] + f[1] * f[1] + f[2] * f[2] );
	if ( len < 0.001f ) {
		len = 1.0f;
	}
	f[0] /= len; f[1] /= len; f[2] /= len;
	up[0] = 0; up[1] = 0; up[2] = 1;
	if ( fabsf( f[2] ) > 0.95f ) {
		up[1] = 1;
		up[2] = 0;
	}
	l[0] = up[1] * f[2] - up[2] * f[1];
	l[1] = up[2] * f[0] - up[0] * f[2];
	l[2] = up[0] * f[1] - up[1] * f[0];
	len = sqrtf( l[0] * l[0] + l[1] * l[1] + l[2] * l[2] );
	if ( len < 0.001f ) {
		len = 1.0f;
	}
	l[0] /= len; l[1] /= len; l[2] /= len;
	u[0] = f[1] * l[2] - f[2] * l[1];
	u[1] = f[2] * l[0] - f[0] * l[2];
	u[2] = f[0] * l[1] - f[1] * l[0];
	VectorCopy( eye, cam->origin );
	for ( i = 0; i < 3; i++ ) {
		cam->axis[i] = f[i];
		cam->axis[3 + i] = l[i];
		cam->axis[6 + i] = u[i];
	}
	cam->fov_x = 90;
	cam->fov_y = 60;
}

static int UE_SelfTest( const char *bspPath ) {
	FILE *fp;
	unsigned char *data;
	long size;
	ueMesh_t world, door;
	char doorName[UE_NAME_MAX];
	char err[128];
	char *ents = NULL;
	ueFrame_t cam;
	float eye[3], target[3];
	float identO[3], identA[9];
	unsigned char *first;
	int worldPixels, doorPixels, diff, i, hadDoor;
	int len = 0;
	unsigned char *pkt;

	fp = fopen( bspPath, "rb" );
	if ( !fp ) {
		fprintf( stderr, "cannot open %s\n", bspPath );
		return 1;
	}
	fseek( fp, 0, SEEK_END );
	size = ftell( fp );
	fseek( fp, 0, SEEK_SET );
	data = (unsigned char *)malloc( (size_t)size );
	if ( !data || fread( data, 1, (size_t)size, fp ) != (size_t)size ) {
		fprintf( stderr, "cannot read %s\n", bspPath );
		fclose( fp );
		free( data );
		return 1;
	}
	fclose( fp );
	err[0] = '\0';
	if ( !UE_LoadBspMeshes( data, (int)size, &world, &door, doorName, sizeof( doorName ), &ents, err, sizeof( err ) ) ) {
		fprintf( stderr, "BSP load failed: %s\n", err );
		free( data );
		free( ents );
		return 1;
	}
	free( data );
	free( ents );
	printf( "world verts %d tris %d  door %s verts %d tris %d\n",
		world.numVerts, world.numIndices / 3, door.name, door.numVerts, door.numIndices / 3 );
	printf( "world bounds %.0f %.0f %.0f .. %.0f %.0f %.0f\n",
		world.mins[0], world.mins[1], world.mins[2], world.maxs[0], world.maxs[1], world.maxs[2] );
	if ( world.numIndices < 300 ) {
		fprintf( stderr, "world geometry is too small\n" );
		UE_FreeMesh( &world );
		UE_FreeMesh( &door );
		return 1;
	}
	pkt = UE_PackMesh( &world, &len );
	if ( !pkt || UE_Parse( pkt + 4, len - 4 ) != 1 || UE_FindMesh( "*0" ) < 0 || g_meshes[UE_FindMesh( "*0" )].numVerts != world.numVerts ) {
		fprintf( stderr, "mesh packet round-trip failed\n" );
		free( pkt );
		UE_FreeMesh( &world );
		UE_FreeMesh( &door );
		return 1;
	}
	free( pkt );
	g_color = (unsigned char *)malloc( (size_t)VIEW_W * VIEW_H * 3 );
	g_z = (float *)malloc( (size_t)VIEW_W * VIEW_H * sizeof( float ) );
	first = (unsigned char *)malloc( (size_t)VIEW_W * VIEW_H * 3 );
	UE_Identity( identO, identA );
	target[0] = ( world.mins[0] + world.maxs[0] ) * 0.5f;
	target[1] = ( world.mins[1] + world.maxs[1] ) * 0.5f;
	target[2] = ( world.mins[2] + world.maxs[2] ) * 0.5f;
	eye[0] = target[0];
	eye[1] = target[1];
	eye[2] = target[2] + 40.0f;
	memset( &cam, 0, sizeof( cam ) );
	UE_LookAt( &cam, eye, target );
	UE_ClearTarget();
	UE_DrawMesh( &world, identO, identA, &cam, 0xC8C8D0 );
	worldPixels = UE_CountLit( g_color );
	doorPixels = 0;
	diff = 0;
	hadDoor = door.numIndices >= 12;
	if ( hadDoor ) {
		target[0] = ( door.mins[0] + door.maxs[0] ) * 0.5f;
		target[1] = ( door.mins[1] + door.maxs[1] ) * 0.5f;
		target[2] = ( door.mins[2] + door.maxs[2] ) * 0.5f;
		eye[0] = target[0] + 180.0f;
		eye[1] = target[1] + 140.0f;
		eye[2] = target[2] + 60.0f;
		UE_LookAt( &cam, eye, target );
		UE_ClearTarget();
		UE_DrawMesh( &door, identO, identA, &cam, 0xE04040 );
		doorPixels = UE_CountLit( g_color );
		memcpy( first, g_color, (size_t)VIEW_W * VIEW_H * 3 );
		identO[2] = 64.0f;
		UE_ClearTarget();
		UE_DrawMesh( &door, identO, identA, &cam, 0xE04040 );
		for ( i = 0; i < VIEW_W * VIEW_H * 3; i++ ) {
			if ( first[i] != g_color[i] ) {
				diff++;
			}
		}
	} else {
		printf( "no inline door in this map\n" );
	}
	printf( "world pixels %d  door pixels %d  door-shift changed bytes %d\n", worldPixels, doorPixels, diff );
	UE_FreeMesh( &world );
	UE_FreeMesh( &door );
	free( g_color );
	free( g_z );
	free( first );
	if ( worldPixels < 500 || ( hadDoor && ( doorPixels < 30 || diff < 100 ) ) ) {
		fprintf( stderr, "silhouette check failed\n" );
		return 1;
	}
	printf( "selftest ok\n" );
	return 0;
}

#ifdef _WIN32
static int UE_RecvAll( SOCKET s, unsigned char *dst, int n ) {
	int off = 0;
	while ( off < n ) {
		int r = recv( s, (char *)dst + off, n - off, 0 );
		if ( r <= 0 ) {
			return 0;
		}
		off += r;
	}
	return 1;
}

static int UE_Listen( void ) {
	WSADATA wsa;
	SOCKET srv, client = INVALID_SOCKET;
	struct sockaddr_in addr;
	SDL_Window *window;
	SDL_Renderer *renderer;
	SDL_Texture *texture;
	unsigned char *payload = NULL;
	int payloadCap = 0;
	ueFrame_t frame;
	int running = 1;

	if ( WSAStartup( MAKEWORD( 2, 2 ), &wsa ) != 0 ) {
		return 1;
	}
	srv = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
	memset( &addr, 0, sizeof( addr ) );
	addr.sin_family = AF_INET;
	addr.sin_port = htons( UE_SPIKE_PORT );
	addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	if ( bind( srv, (struct sockaddr *)&addr, sizeof( addr ) ) != 0 || listen( srv, 1 ) != 0 ) {
		fprintf( stderr, "cannot listen on 127.0.0.1:%d\n", UE_SPIKE_PORT );
		return 1;
	}
	SDL_Init( SDL_INIT_VIDEO );
	window = SDL_CreateWindow( "ioquake3 unreal spike picture", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, VIEW_W, VIEW_H, SDL_WINDOW_SHOWN );
	renderer = SDL_CreateRenderer( window, -1, SDL_RENDERER_SOFTWARE );
	texture = SDL_CreateTexture( renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, VIEW_W, VIEW_H );
	g_color = (unsigned char *)malloc( (size_t)VIEW_W * VIEW_H * 3 );
	g_z = (float *)malloc( (size_t)VIEW_W * VIEW_H * sizeof( float ) );
	printf( "listening on 127.0.0.1:%d\n", UE_SPIKE_PORT );
	fflush( stdout );
	{
		u_long nb = 1;
		ioctlsocket( srv, FIONBIO, &nb );
	}
	memset( &frame, 0, sizeof( frame ) );
	frame.fov_x = 90;
	frame.fov_y = 60;
	frame.axis[0] = frame.axis[4] = frame.axis[8] = 1;
	while ( running ) {
		SDL_Event ev;
		while ( SDL_PollEvent( &ev ) ) {
			if ( ev.type == SDL_QUIT ) {
				running = 0;
			}
		}
		if ( client == INVALID_SOCKET ) {
			client = accept( srv, NULL, NULL );
			if ( client == INVALID_SOCKET ) {
				SDL_Delay( 10 );
				continue;
			}
			printf( "renderer connected\n" );
			fflush( stdout );
			{
				u_long block = 0;
				ioctlsocket( client, FIONBIO, &block );
			}
		}
		{
			unsigned char hdr[4];
			unsigned need;
			u_long pend = 0;
			ioctlsocket( client, FIONREAD, &pend );
			if ( pend < 4 ) {
				SDL_Delay( 1 );
			} else if ( !UE_RecvAll( client, hdr, 4 ) ) {
				printf( "renderer disconnected\n" );
				closesocket( client );
				client = INVALID_SOCKET;
				continue;
			} else {
				need = RU32( hdr );
				if ( need > 64u * 1024u * 1024u ) {
					closesocket( client );
					client = INVALID_SOCKET;
					continue;
				}
				if ( (int)need > payloadCap ) {
					payloadCap = (int)need;
					payload = (unsigned char *)realloc( payload, need );
				}
				if ( !UE_RecvAll( client, payload, (int)need ) ) {
					closesocket( client );
					client = INVALID_SOCKET;
					continue;
				}
				if ( RU32( payload ) == UE_MSG_FRAME ) {
					UE_ParseFrame( payload, (int)need, &frame );
					UE_DrawFrame( &frame );
					SDL_UpdateTexture( texture, NULL, g_color, VIEW_W * 3 );
					SDL_RenderCopy( renderer, texture, NULL, NULL );
					SDL_RenderPresent( renderer );
				} else if ( UE_Parse( payload, (int)need ) < 0 ) {
					fprintf( stderr, "bad packet\n" );
				}
			}
		}
	}
	SDL_DestroyTexture( texture );
	SDL_DestroyRenderer( renderer );
	SDL_DestroyWindow( window );
	return 0;
}
#endif

int main( int argc, char **argv ) {
	if ( argc >= 3 && !strcmp( argv[1], "--selftest" ) ) {
		return UE_SelfTest( argv[2] );
	}
#ifdef _WIN32
	return UE_Listen();
#else
	fprintf( stderr, "listen mode is implemented for Windows in this spike\n" );
	return 1;
#endif
}
