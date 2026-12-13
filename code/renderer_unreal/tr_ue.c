/*
===========================================================================
renderer_unreal

ioquake3 stays the simulation. This refresh backend publishes the scene
to a picture process on 127.0.0.1:27971 and reads mouse and keys back.
On Windows it launches the Unreal picture and hides the SDL window, so
the player moves in the one Unreal window.

  ioquake3 +set cl_renderer unreal
===========================================================================
*/

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

#include "../qcommon/q_shared.h"
#include "../renderercommon/tr_public.h"
#include "ue_mesh.h"

#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

refimport_t ri;

#define UE_MAX_MODELS 512

typedef struct ueStoredModel_s {
	char		name[MAX_QPATH];
	qboolean	used;
	qboolean	hasMesh;
	qboolean	sent;
	ueMesh_t	mesh;
	ueMd3Pose_t	pose;
	float		mins[3];
	float		maxs[3];
} ueStoredModel_t;

static ueStoredModel_t ue_models[UE_MAX_MODELS];
static int ue_numModels;
static char *ue_ents;
static char *ue_entParse;

static SDL_Window *ue_window;
static SDL_Renderer *ue_draw;
static int ue_winW = 1280;
static int ue_winH = 720;

#ifdef _WIN32
static SOCKET ue_sock = INVALID_SOCKET;
static int ue_wsa;
static int ue_nextConnect;
static unsigned char ue_rx[8192];
static int ue_rxLen;
static cvar_t *ue_spawnCvar;
static cvar_t *ue_editorCvar;
static cvar_t *ue_projectCvar;
static int ue_pictureLaunched;
static int ue_connectMisses;
#endif

static refEntity_t ue_scene[MAX_REFENTITIES];
static int ue_numScene;
static int ue_numLights;
static vec3_t ue_lightOrg[MAX_DLIGHTS];
static vec3_t ue_lightColor[MAX_DLIGHTS];
static float ue_lightRadius[MAX_DLIGHTS];

static void UE_FreeModels( void ) {
	int i;
	for ( i = 0; i < ue_numModels; i++ ) {
		if ( ue_models[i].hasMesh ) {
			UE_FreeMesh( &ue_models[i].mesh );
		}
		UE_FreePose( &ue_models[i].pose );
		memset( &ue_models[i], 0, sizeof( ue_models[i] ) );
	}
	ue_numModels = 0;
	free( ue_ents );
	ue_ents = NULL;
	ue_entParse = NULL;
	UE_ResetPlayerFilter();
}

static ueStoredModel_t *UE_Find( const char *name ) {
	int i;
	for ( i = 0; i < ue_numModels; i++ ) {
		if ( ue_models[i].used && !Q_stricmp( ue_models[i].name, name ) ) {
			return &ue_models[i];
		}
	}
	return NULL;
}

static ueStoredModel_t *UE_Add( const char *name ) {
	ueStoredModel_t *m;
	if ( ue_numModels >= UE_MAX_MODELS ) {
		return NULL;
	}
	m = &ue_models[ue_numModels++];
	memset( m, 0, sizeof( *m ) );
	m->used = qtrue;
	Q_strncpyz( m->name, name, sizeof( m->name ) );
	return m;
}

static qhandle_t UE_Handle( const ueStoredModel_t *m ) {
	return (qhandle_t)( ( m - ue_models ) + 1 );
}

static ueStoredModel_t *UE_ByHandle( qhandle_t h ) {
	if ( h <= 0 || h > ue_numModels ) {
		return NULL;
	}
	if ( !ue_models[h - 1].used ) {
		return NULL;
	}
	return &ue_models[h - 1];
}

#ifdef _WIN32
static void UE_CloseSock( void ) {
	if ( ue_sock != INVALID_SOCKET ) {
		closesocket( ue_sock );
		ue_sock = INVALID_SOCKET;
	}
	ue_rxLen = 0;
}

static int UE_SendRaw( const unsigned char *data, int len ) {
	int off = 0;
	if ( ue_sock == INVALID_SOCKET ) {
		return 0;
	}
	while ( off < len ) {
		int n = send( ue_sock, (const char *)data + off, len - off, 0 );
		if ( n <= 0 ) {
			UE_CloseSock();
			return 0;
		}
		off += n;
	}
	return 1;
}

static void UE_SendPacket( unsigned char *pkt, int len ) {
	if ( !pkt ) {
		return;
	}
	if ( ue_sock != INVALID_SOCKET ) {
		UE_SendRaw( pkt, len );
	}
	free( pkt );
}

static void UE_SendMesh( ueStoredModel_t *m ) {
	int len = 0;
	unsigned char *pkt;
	if ( !m->hasMesh || ue_sock == INVALID_SOCKET ) {
		return;
	}
	pkt = UE_PackMesh( &m->mesh, &len );
	UE_SendPacket( pkt, len );
	if ( ue_sock != INVALID_SOCKET ) {
		m->sent = qtrue;
	}
}

static void UE_ResendMeshes( void ) {
	int i;
	int len = 0;
	unsigned char *hello = UE_PackHello( &len );
	UE_SendPacket( hello, len );
	for ( i = 0; i < ue_numModels; i++ ) {
		ue_models[i].sent = qfalse;
		UE_SendMesh( &ue_models[i] );
	}
}

static unsigned UE_RxU32( const unsigned char *p ) {
	return (unsigned)p[0] | ( (unsigned)p[1] << 8 ) | ( (unsigned)p[2] << 16 ) | ( (unsigned)p[3] << 24 );
}

static int UE_RxU16( const unsigned char *p ) {
	return (int)p[0] | ( (int)p[1] << 8 );
}

static int UE_RxI16( const unsigned char *p ) {
	int v = UE_RxU16( p );
	if ( v & 0x8000 ) {
		v -= 0x10000;
	}
	return v;
}

static void UE_ApplyInput( const unsigned char *p, int len ) {
	unsigned type;
	int kind;
	int now;

	if ( len < 5 || !ri.Com_QueueEvent ) {
		return;
	}
	type = UE_RxU32( p );
	if ( type != UE_MSG_INPUT ) {
		return;
	}
	kind = p[4];
	now = ri.Milliseconds ? ri.Milliseconds() : 0;
	/* sysEventType_t: SE_KEY 1, SE_CHAR 2, SE_MOUSE 3. */
	if ( kind == UE_INPUT_KEY && len >= 8 ) {
		ri.Com_QueueEvent( now, 1, UE_RxU16( p + 5 ), p[7] ? 1 : 0, 0, NULL );
	} else if ( kind == UE_INPUT_MOUSE && len >= 9 ) {
		ri.Com_QueueEvent( now, 3, UE_RxI16( p + 5 ), UE_RxI16( p + 7 ), 0, NULL );
	} else if ( kind == UE_INPUT_CHAR && len >= 7 ) {
		ri.Com_QueueEvent( now, 2, UE_RxU16( p + 5 ), 0, 0, NULL );
	}
}

static void UE_ReadInput( void ) {
	u_long avail = 0;
	int n;

	if ( ue_sock == INVALID_SOCKET ) {
		return;
	}
	if ( ioctlsocket( ue_sock, FIONREAD, &avail ) != 0 ) {
		UE_CloseSock();
		return;
	}
	if ( avail > 0 ) {
		if ( ue_rxLen + (int)avail > (int)sizeof( ue_rx ) ) {
			UE_CloseSock();
			return;
		}
		n = recv( ue_sock, (char *)ue_rx + ue_rxLen, (int)avail, 0 );
		if ( n <= 0 ) {
			UE_CloseSock();
			return;
		}
		ue_rxLen += n;
	}
	while ( ue_rxLen >= 4 ) {
		unsigned need = UE_RxU32( ue_rx );
		int used;
		if ( need > 64 ) {
			UE_CloseSock();
			return;
		}
		if ( ue_rxLen < 4 + (int)need ) {
			break;
		}
		UE_ApplyInput( ue_rx + 4, (int)need );
		used = 4 + (int)need;
		memmove( ue_rx, ue_rx + used, (size_t)( ue_rxLen - used ) );
		ue_rxLen -= used;
	}
}

static int UE_ToWide( const char *src, wchar_t *dst, int dstChars ) {
	if ( !src || !src[0] ) {
		dst[0] = 0;
		return 0;
	}
	if ( MultiByteToWideChar( CP_ACP, 0, src, -1, dst, dstChars ) <= 0 ) {
		dst[0] = 0;
		return 0;
	}
	return 1;
}

static int UE_FileExists( const wchar_t *path ) {
	DWORD attr = GetFileAttributesW( path );
	return attr != INVALID_FILE_ATTRIBUTES && !( attr & FILE_ATTRIBUTE_DIRECTORY );
}

static void UE_TrimSlash( wchar_t *path ) {
	size_t n = wcslen( path );
	while ( n > 0 && ( path[n - 1] == L'\\' || path[n - 1] == L'/' ) ) {
		path[--n] = 0;
	}
}

static int UE_FindEditor( wchar_t *dst, int dstChars ) {
	HKEY key = NULL;
	wchar_t root[1024];
	DWORD nbytes = sizeof( root );
	DWORD typ = 0;

	dst[0] = 0;
	if ( ue_editorCvar && UE_ToWide( ue_editorCvar->string, dst, dstChars ) && UE_FileExists( dst ) ) {
		return 1;
	}
	dst[0] = 0;
	if ( RegOpenKeyExW( HKEY_CURRENT_USER, L"SOFTWARE\\Epic Games\\Unreal Engine\\Builds", 0, KEY_QUERY_VALUE, &key ) == ERROR_SUCCESS ) {
		if ( RegQueryValueExW( key, L"5.9", NULL, &typ, (LPBYTE)root, &nbytes ) == ERROR_SUCCESS && typ == REG_SZ ) {
			UE_TrimSlash( root );
			_snwprintf( dst, dstChars, L"%s\\Engine\\Binaries\\Win64\\UnrealEditor.exe", root );
			dst[dstChars - 1] = 0;
		}
		RegCloseKey( key );
	}
	if ( UE_FileExists( dst ) ) {
		return 1;
	}
	_snwprintf( dst, dstChars, L"D:\\Unreal Engine\\UE_5.9\\Engine\\Binaries\\Win64\\UnrealEditor.exe" );
	dst[dstChars - 1] = 0;
	return UE_FileExists( dst );
}

static int UE_FindProject( wchar_t *dst, int dstChars ) {
	wchar_t exe[1024];
	wchar_t rel[1024];
	wchar_t *slash;

	dst[0] = 0;
	if ( ue_projectCvar && UE_ToWide( ue_projectCvar->string, dst, dstChars ) && UE_FileExists( dst ) ) {
		return 1;
	}
	if ( !GetModuleFileNameW( NULL, exe, ARRAY_LEN( exe ) ) ) {
		return 0;
	}
	slash = wcsrchr( exe, L'\\' );
	if ( !slash ) {
		return 0;
	}
	*slash = 0;
	_snwprintf( rel, ARRAY_LEN( rel ), L"%s\\..\\..\\misc\\ue_spike\\Ioq3Spike\\Ioq3Spike.uproject", exe );
	rel[ARRAY_LEN( rel ) - 1] = 0;
	if ( !GetFullPathNameW( rel, dstChars, dst, NULL ) ) {
		return 0;
	}
	return UE_FileExists( dst );
}

static void UE_LaunchPicture( void ) {
	wchar_t editor[1024];
	wchar_t project[1024];
	wchar_t cmd[4096];
	char narrow[1024];
	STARTUPINFOW si;
	PROCESS_INFORMATION pi;

	if ( ue_pictureLaunched ) {
		return;
	}
	ue_pictureLaunched = 1;
	if ( !ue_spawnCvar ) {
		ue_spawnCvar = ri.Cvar_Get( "ue_spawn", "1", CVAR_ARCHIVE );
		ue_editorCvar = ri.Cvar_Get( "ue_editor", "", CVAR_ARCHIVE );
		ue_projectCvar = ri.Cvar_Get( "ue_project", "", CVAR_ARCHIVE );
	}
	if ( !ue_spawnCvar->integer ) {
		ri.Printf( PRINT_ALL, "unreal picture spawn is off (ue_spawn 0)\n" );
		return;
	}
	if ( !UE_FindEditor( editor, ARRAY_LEN( editor ) ) || !UE_FindProject( project, ARRAY_LEN( project ) ) ) {
		ri.Printf( PRINT_ALL, "unreal picture was not launched. Set ue_editor and ue_project.\n" );
		return;
	}
	_snwprintf( cmd, ARRAY_LEN( cmd ), L"\"%s\" \"%s\" -game -log -windowed -ResX=1280 -ResY=720 -nosplash", editor, project );
	cmd[ARRAY_LEN( cmd ) - 1] = 0;
	memset( &si, 0, sizeof( si ) );
	si.cb = sizeof( si );
	memset( &pi, 0, sizeof( pi ) );
	if ( !CreateProcessW( editor, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ) ) {
		ri.Printf( PRINT_ALL, "unreal picture launch failed (%lu)\n", GetLastError() );
		return;
	}
	CloseHandle( pi.hThread );
	CloseHandle( pi.hProcess );
	WideCharToMultiByte( CP_ACP, 0, project, -1, narrow, sizeof( narrow ), NULL, NULL );
	ri.Printf( PRINT_ALL, "unreal picture launched: %s\n", narrow );
}

static void UE_NoteConnectMiss( void ) {
	ue_connectMisses++;
	if ( ue_connectMisses == 1 ) {
		UE_LaunchPicture();
	}
}

static void UE_TryConnect( void ) {
	SOCKET s;
	struct sockaddr_in addr;
	u_long nb = 1;
	fd_set wset;
	struct timeval tv;
	int soerr = 0;
	int solen = (int)sizeof( soerr );
	int now;

	if ( ue_sock != INVALID_SOCKET ) {
		return;
	}
	now = ri.Milliseconds ? ri.Milliseconds() : 0;
	if ( now < ue_nextConnect ) {
		return;
	}
	ue_nextConnect = now + 1000;
	if ( !ue_wsa ) {
		WSADATA wsa;
		if ( WSAStartup( MAKEWORD( 2, 2 ), &wsa ) != 0 ) {
			return;
		}
		ue_wsa = 1;
	}
	s = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
	if ( s == INVALID_SOCKET ) {
		return;
	}
	ioctlsocket( s, FIONBIO, &nb );
	memset( &addr, 0, sizeof( addr ) );
	addr.sin_family = AF_INET;
	addr.sin_port = htons( UE_SPIKE_PORT );
	addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	connect( s, (struct sockaddr *)&addr, sizeof( addr ) );
	FD_ZERO( &wset );
	FD_SET( s, &wset );
	tv.tv_sec = 0;
	tv.tv_usec = 50000;
	if ( select( 0, NULL, &wset, NULL, &tv ) <= 0 ) {
		closesocket( s );
		UE_NoteConnectMiss();
		return;
	}
	getsockopt( s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &solen );
	if ( soerr != 0 ) {
		closesocket( s );
		UE_NoteConnectMiss();
		return;
	}
	nb = 0;
	ioctlsocket( s, FIONBIO, &nb );
	ue_sock = s;
	ri.Printf( PRINT_ALL, "unreal spike connected to 127.0.0.1:%d\n", UE_SPIKE_PORT );
	UE_ResendMeshes();
}
#else
static void UE_TryConnect( void ) {}
static void UE_CloseSock( void ) {}
static void UE_SendMesh( ueStoredModel_t *m ) { (void)m; }
#endif

static void UE_StoreMesh( ueStoredModel_t *m, ueMesh_t *mesh ) {
	m->mesh = *mesh;
	m->hasMesh = qtrue;
	VectorCopy( mesh->mins, m->mins );
	VectorCopy( mesh->maxs, m->maxs );
	memset( mesh, 0, sizeof( *mesh ) );
	UE_SendMesh( m );
}

static void UE_InitWindow( glconfig_t *config ) {
	if ( SDL_Init( SDL_INIT_VIDEO ) != 0 ) {
		ri.Error( ERR_FATAL, "SDL_Init failed: %s", SDL_GetError() );
	}
	if ( !ue_window ) {
		/* The Unreal picture is the window the player sees. This one exists
		   so IN_Init has a window, and stays hidden. */
		ue_window = SDL_CreateWindow( "ioquake3 unreal",
			SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ue_winW, ue_winH, SDL_WINDOW_HIDDEN );
		if ( !ue_window ) {
			ri.Error( ERR_FATAL, "SDL_CreateWindow failed: %s", SDL_GetError() );
		}
		SDL_HideWindow( ue_window );
		ri.IN_Init( ue_window );
	}
	memset( config, 0, sizeof( *config ) );
	config->vidWidth = ue_winW;
	config->vidHeight = ue_winH;
	config->windowAspect = (float)ue_winW / (float)ue_winH;
	config->colorBits = 24;
	config->depthBits = 24;
	config->stencilBits = 8;
	config->maxTextureSize = 2048;
	config->deviceSupportsGamma = qfalse;
	config->driverType = GLDRV_ICD;
	config->hardwareType = GLHW_GENERIC;
	config->isFullscreen = qfalse;
	Q_strncpyz( config->renderer_string, "unreal spike", sizeof( config->renderer_string ) );
	Q_strncpyz( config->vendor_string, "ioquake3", sizeof( config->vendor_string ) );
	Q_strncpyz( config->version_string, "phase1", sizeof( config->version_string ) );
}

static void UE_Shutdown( qboolean destroyWindow ) {
	UE_CloseSock();
	UE_FreeModels();
	if ( destroyWindow ) {
		if ( ue_draw ) {
			SDL_DestroyRenderer( ue_draw );
			ue_draw = NULL;
		}
		if ( ue_window ) {
			ri.IN_Shutdown();
			SDL_DestroyWindow( ue_window );
			ue_window = NULL;
		}
	}
}

static void UE_BeginRegistration( glconfig_t *config ) {
	UE_FreeModels();
	UE_InitWindow( config );
	ri.Printf( PRINT_ALL, "----- unreal spike renderer -----\n" );
}

static qhandle_t UE_RegisterIgnored( const char *name ) {
	(void)name;
	return 1;
}

static void UE_NoVis( const byte *vis ) { (void)vis; }
static void UE_NoEndRegistration( void ) {}
static void UE_ClearScene( void ) {
	ue_numScene = 0;
	ue_numLights = 0;
}
static void UE_NoPoly( qhandle_t hShader, int numVerts, const polyVert_t *verts, int num ) {
	(void)hShader; (void)numVerts; (void)verts; (void)num;
}
static void UE_NoColor( const float *rgba ) { (void)rgba; }
static void UE_NoPic( float x, float y, float w, float h, float s1, float t1, float s2, float t2, qhandle_t hShader ) {
	(void)x; (void)y; (void)w; (void)h; (void)s1; (void)t1; (void)s2; (void)t2; (void)hShader;
}
static void UE_NoRaw( int x, int y, int w, int h, int cols, int rows, const byte *data, int client, qboolean dirty ) {
	(void)x; (void)y; (void)w; (void)h; (void)cols; (void)rows; (void)data; (void)client; (void)dirty;
}
static void UE_NoCinematic( int w, int h, int cols, int rows, const byte *data, int client, qboolean dirty ) {
	(void)w; (void)h; (void)cols; (void)rows; (void)data; (void)client; (void)dirty;
}
static void UE_NoFont( const char *fontName, int pointSize, fontInfo_t *font ) {
	(void)fontName; (void)pointSize;
	if ( font ) {
		memset( font, 0, sizeof( *font ) );
	}
}
static void UE_NoRemap( const char *oldShader, const char *newShader, const char *offsetTime ) {
	(void)oldShader; (void)newShader; (void)offsetTime;
}
static qboolean UE_InPVS( const vec3_t p1, const vec3_t p2 ) {
	(void)p1; (void)p2;
	return qtrue;
}
static void UE_NoVideo( int h, int w, byte *captureBuffer, byte *encodeBuffer, qboolean motionJpeg ) {
	(void)h; (void)w; (void)captureBuffer; (void)encodeBuffer; (void)motionJpeg;
}
static int UE_NoMarks( int numPoints, const vec3_t *points, const vec3_t projection,
	int maxPoints, vec3_t pointBuffer, int maxFragments, markFragment_t *fragmentBuffer ) {
	(void)numPoints; (void)points; (void)projection; (void)maxPoints;
	(void)pointBuffer; (void)maxFragments; (void)fragmentBuffer;
	return 0;
}

static qhandle_t UE_RegisterModelReal( const char *name ) {
	ueStoredModel_t *existing;
	ueStoredModel_t *m;
	void *buf = NULL;
	int len;
	char err[128];
	char filename[MAX_QPATH];
	ueMesh_t mesh;
	ueMd3Pose_t pose;

	if ( !name || !name[0] ) {
		return 0;
	}
	existing = UE_Find( name );
	if ( existing ) {
		return UE_Handle( existing );
	}
	m = UE_Add( name );
	if ( !m ) {
		return 0;
	}
	if ( name[0] == '*' || !UE_AcceptPlayerModel( name ) ) {
		return UE_Handle( m );
	}
	Q_strncpyz( filename, name, sizeof( filename ) );
	if ( !strchr( filename, '.' ) ) {
		Q_strcat( filename, sizeof( filename ), ".md3" );
	}
	len = ri.FS_ReadFile( filename, &buf );
	if ( !buf || len <= 0 ) {
		ri.Printf( PRINT_WARNING, "unreal spike: could not read %s\n", filename );
		return UE_Handle( m );
	}
	err[0] = '\0';
	memset( &mesh, 0, sizeof( mesh ) );
	memset( &pose, 0, sizeof( pose ) );
	if ( !UE_LoadMd3( (const unsigned char *)buf, len, name, &mesh, &pose, err, sizeof( err ) ) ) {
		ri.Printf( PRINT_WARNING, "unreal spike: %s (%s)\n", filename, err[0] ? err : "parse failed" );
		UE_FreeMesh( &mesh );
		UE_FreePose( &pose );
		ri.FS_FreeFile( buf );
		return UE_Handle( m );
	}
	ri.FS_FreeFile( buf );
	m->pose = pose;
	UE_StoreMesh( m, &mesh );
	ri.Printf( PRINT_ALL, "unreal spike: player mesh %s (%d verts)\n", name, m->mesh.numVerts );
	return UE_Handle( m );
}

static void UE_LoadWorld( const char *name ) {
	void *buf = NULL;
	int len;
	char err[128];
	ueMesh_t world;
	ueMesh_t door;
	char doorName[UE_NAME_MAX];
	ueStoredModel_t *worldModel;
	ueStoredModel_t *doorModel;

	len = ri.FS_ReadFile( name, &buf );
	if ( !buf || len <= 0 ) {
		ri.Error( ERR_DROP, "unreal spike: could not read %s", name );
	}
	err[0] = '\0';
	memset( &world, 0, sizeof( world ) );
	memset( &door, 0, sizeof( door ) );
	doorName[0] = '\0';
	if ( !UE_LoadBspMeshes( (const unsigned char *)buf, len, &world, &door, doorName, sizeof( doorName ), &ue_ents, err, sizeof( err ) ) ) {
		ri.FS_FreeFile( buf );
		ri.Error( ERR_DROP, "unreal spike: %s", err[0] ? err : "BSP parse failed" );
	}
	ri.FS_FreeFile( buf );
	ue_entParse = ue_ents;
	worldModel = UE_Add( "*0" );
	if ( !worldModel ) {
		ri.Error( ERR_DROP, "unreal spike: model table full" );
	}
	UE_StoreMesh( worldModel, &world );
	if ( door.numVerts > 0 ) {
		doorModel = UE_Add( door.name );
		if ( !doorModel ) {
			ri.Error( ERR_DROP, "unreal spike: model table full" );
		}
		UE_StoreMesh( doorModel, &door );
		ri.Printf( PRINT_ALL, "unreal spike: %s world %d verts, door %s %d verts\n",
			name, worldModel->mesh.numVerts, doorModel->name, doorModel->mesh.numVerts );
	} else {
		UE_FreeMesh( &door );
		ri.Printf( PRINT_ALL, "unreal spike: %s world %d verts, no inline door\n",
			name, worldModel->mesh.numVerts );
	}
}

static void UE_RenderScene( const refdef_t *fd ) {
	ueFrame_t frame;
	int i;
	int len = 0;
	unsigned char *pkt;
	char title[160];

	UE_TryConnect();
	memset( &frame, 0, sizeof( frame ) );
	VectorCopy( fd->vieworg, frame.origin );
	for ( i = 0; i < 3; i++ ) {
		frame.axis[i * 3 + 0] = fd->viewaxis[i][0];
		frame.axis[i * 3 + 1] = fd->viewaxis[i][1];
		frame.axis[i * 3 + 2] = fd->viewaxis[i][2];
	}
	frame.fov_x = fd->fov_x;
	frame.fov_y = fd->fov_y;
	frame.time = fd->time;
	frame.rdflags = fd->rdflags;
	for ( i = 0; i < ue_numScene && frame.numEnts < UE_SPIKE_MAX_ENTS; i++ ) {
		const refEntity_t *ent = &ue_scene[i];
		ueStoredModel_t *model;
		ueDrawEnt_t *dst;
		int a;
		if ( ent->reType != RT_MODEL ) {
			continue;
		}
		/* View weapons and mirror-only bodies have no first-person depth yet. */
		if ( ent->renderfx & ( RF_FIRST_PERSON | RF_THIRD_PERSON ) ) {
			continue;
		}
		model = UE_ByHandle( ent->hModel );
		if ( !model || !model->hasMesh ) {
			continue;
		}
		if ( !Q_stricmp( model->name, "*0" ) ) {
			continue;
		}
		dst = &frame.ents[frame.numEnts++];
		Q_strncpyz( dst->name, model->name, sizeof( dst->name ) );
		VectorCopy( ent->origin, dst->origin );
		for ( a = 0; a < 3; a++ ) {
			dst->axis[a * 3 + 0] = ent->axis[a][0];
			dst->axis[a * 3 + 1] = ent->axis[a][1];
			dst->axis[a * 3 + 2] = ent->axis[a][2];
		}
		dst->frame = ent->frame;
		dst->oldframe = ent->oldframe;
		dst->backlerp = ent->backlerp;
		dst->renderfx = ent->renderfx;
		dst->reType = (int)ent->reType;
	}
	frame.numLights = ue_numLights;
	if ( frame.numLights > UE_SPIKE_MAX_LIGHTS ) {
		frame.numLights = UE_SPIKE_MAX_LIGHTS;
	}
	for ( i = 0; i < frame.numLights; i++ ) {
		VectorCopy( ue_lightOrg[i], frame.lights[i].origin );
		frame.lights[i].radius = ue_lightRadius[i];
		VectorCopy( ue_lightColor[i], frame.lights[i].color );
	}
#ifdef _WIN32
	pkt = UE_PackFrame( &frame, &len );
	UE_SendPacket( pkt, len );
#else
	(void)len;
	(void)pkt;
#endif
	Com_sprintf( title, sizeof( title ),
		"ioquake3 unreal spike  cam %.0f %.0f %.0f  ents %d  port %d",
		fd->vieworg[0], fd->vieworg[1], fd->vieworg[2], frame.numEnts, UE_SPIKE_PORT );
	if ( ue_window ) {
		SDL_SetWindowTitle( ue_window, title );
	}
}

static void UE_BeginFrame( stereoFrame_t stereoFrame ) {
	(void)stereoFrame;
#ifdef _WIN32
	UE_ReadInput();
	UE_TryConnect();
#endif
	if ( ue_draw ) {
		SDL_SetRenderDrawColor( ue_draw, 18, 22, 28, 255 );
		SDL_RenderClear( ue_draw );
	}
}

static void UE_EndFrame( int *frontEndMsec, int *backEndMsec ) {
	if ( frontEndMsec ) {
		*frontEndMsec = 0;
	}
	if ( backEndMsec ) {
		*backEndMsec = 0;
	}
	if ( ue_draw ) {
		SDL_RenderPresent( ue_draw );
	}
}

static void UE_AddEntity( const refEntity_t *ent ) {
	if ( !ent || ue_numScene >= MAX_REFENTITIES ) {
		return;
	}
	ue_scene[ue_numScene++] = *ent;
}

static void UE_AddLight( const vec3_t org, float intensity, float r, float g, float b ) {
	if ( ue_numLights >= MAX_DLIGHTS ) {
		return;
	}
	VectorCopy( org, ue_lightOrg[ue_numLights] );
	ue_lightRadius[ue_numLights] = intensity;
	ue_lightColor[ue_numLights][0] = r;
	ue_lightColor[ue_numLights][1] = g;
	ue_lightColor[ue_numLights][2] = b;
	ue_numLights++;
}

static int UE_LerpTag( orientation_t *tag, qhandle_t handle, int startFrame, int endFrame, float frac, const char *tagName ) {
	ueStoredModel_t *model = UE_ByHandle( handle );
	const ueMd3Tag_t *start = NULL;
	const ueMd3Tag_t *end = NULL;
	int i;
	float front, back;

	AxisClear( tag->axis );
	VectorClear( tag->origin );
	if ( !model || model->pose.numTags < 1 || !tagName ) {
		return qfalse;
	}
	if ( startFrame < 0 || startFrame >= model->pose.numFrames ) {
		startFrame = 0;
	}
	if ( endFrame < 0 || endFrame >= model->pose.numFrames ) {
		endFrame = 0;
	}
	for ( i = 0; i < model->pose.numTags; i++ ) {
		const ueMd3Tag_t *t = &model->pose.tags[startFrame * model->pose.numTags + i];
		if ( !Q_stricmp( t->name, tagName ) ) {
			start = t;
			break;
		}
	}
	for ( i = 0; i < model->pose.numTags; i++ ) {
		const ueMd3Tag_t *t = &model->pose.tags[endFrame * model->pose.numTags + i];
		if ( !Q_stricmp( t->name, tagName ) ) {
			end = t;
			break;
		}
	}
	if ( !start || !end ) {
		return qfalse;
	}
	front = frac;
	back = 1.0f - frac;
	for ( i = 0; i < 3; i++ ) {
		tag->origin[i] = start->origin[i] * back + end->origin[i] * front;
		tag->axis[0][i] = start->axis[i] * back + end->axis[i] * front;
		tag->axis[1][i] = start->axis[3 + i] * back + end->axis[3 + i] * front;
		tag->axis[2][i] = start->axis[6 + i] * back + end->axis[6 + i] * front;
	}
	VectorNormalize( tag->axis[0] );
	VectorNormalize( tag->axis[1] );
	VectorNormalize( tag->axis[2] );
	return qtrue;
}

static void UE_ModelBounds( qhandle_t handle, vec3_t mins, vec3_t maxs ) {
	ueStoredModel_t *model = UE_ByHandle( handle );
	if ( !model ) {
		VectorClear( mins );
		VectorClear( maxs );
		return;
	}
	VectorCopy( model->mins, mins );
	VectorCopy( model->maxs, maxs );
}

static qboolean UE_GetEntityToken( char *buffer, int size ) {
	const char *s;
	if ( !ue_ents ) {
		if ( size > 0 ) {
			buffer[0] = '\0';
		}
		return qfalse;
	}
	s = COM_Parse( &ue_entParse );
	Q_strncpyz( buffer, s, size );
	if ( !ue_entParse && !s[0] ) {
		ue_entParse = ue_ents;
		return qfalse;
	}
	return qtrue;
}

static int UE_LightForPoint( vec3_t point, vec3_t ambientLight, vec3_t directedLight, vec3_t lightDir ) {
	(void)point;
	ambientLight[0] = ambientLight[1] = ambientLight[2] = 96.0f;
	directedLight[0] = directedLight[1] = directedLight[2] = 160.0f;
	lightDir[0] = 0.3f;
	lightDir[1] = 0.2f;
	lightDir[2] = 0.9f;
	return qtrue;
}

#ifdef USE_RENDERER_DLOPEN
Q_EXPORT refexport_t *QDECL GetRefAPI( int apiVersion, refimport_t *rimp ) {
#else
refexport_t *GetRefAPI( int apiVersion, refimport_t *rimp ) {
#endif
	static refexport_t re;

	ri = *rimp;
	memset( &re, 0, sizeof( re ) );
	if ( apiVersion != REF_API_VERSION ) {
		ri.Printf( PRINT_ALL, "Mismatched REF_API_VERSION: expected %i, got %i\n", REF_API_VERSION, apiVersion );
		return NULL;
	}
	re.Shutdown = UE_Shutdown;
	re.BeginRegistration = UE_BeginRegistration;
	re.RegisterModel = UE_RegisterModelReal;
	re.RegisterSkin = UE_RegisterIgnored;
	re.RegisterShader = UE_RegisterIgnored;
	re.RegisterShaderNoMip = UE_RegisterIgnored;
	re.LoadWorld = UE_LoadWorld;
	re.SetWorldVisData = UE_NoVis;
	re.EndRegistration = UE_NoEndRegistration;
	re.BeginFrame = UE_BeginFrame;
	re.EndFrame = UE_EndFrame;
	re.MarkFragments = UE_NoMarks;
	re.LerpTag = UE_LerpTag;
	re.ModelBounds = UE_ModelBounds;
	re.ClearScene = UE_ClearScene;
	re.AddRefEntityToScene = UE_AddEntity;
	re.AddPolyToScene = UE_NoPoly;
	re.LightForPoint = UE_LightForPoint;
	re.AddLightToScene = UE_AddLight;
	re.AddAdditiveLightToScene = UE_AddLight;
	re.RenderScene = UE_RenderScene;
	re.SetColor = UE_NoColor;
	re.DrawStretchPic = UE_NoPic;
	re.DrawStretchRaw = UE_NoRaw;
	re.UploadCinematic = UE_NoCinematic;
	re.RegisterFont = UE_NoFont;
	re.RemapShader = UE_NoRemap;
	re.GetEntityToken = UE_GetEntityToken;
	re.inPVS = UE_InPVS;
	re.TakeVideoFrame = UE_NoVideo;
	return &re;
}
