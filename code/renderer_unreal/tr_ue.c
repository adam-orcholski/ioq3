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
#include "../qcommon/qfiles.h"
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
static char ue_mapName[MAX_QPATH];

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
static cvar_t *ue_pictureCvar;
static int ue_pictureLaunched;
static int ue_connectMisses;
static HANDLE ue_pictureProcess;
static int ue_pictureQuit;
#endif

static refEntity_t ue_scene[MAX_REFENTITIES];
static int ue_numScene;
static int ue_numLights;
static vec3_t ue_lightOrg[MAX_DLIGHTS];
static vec3_t ue_lightColor[MAX_DLIGHTS];
static float ue_lightRadius[MAX_DLIGHTS];

#define UE_MAX_SHADERS 512
#define UE_MAX_QUADS 2048
#define UE_MAX_IMAGE 2048
#define UE_CIN_HANDLE 3000

typedef struct ueShader_s {
	char		name[MAX_QPATH];
	qboolean	loaded;
	qboolean	sent;
	qboolean	missing;
	int		w;
	int		h;
	byte		*rgba;
	/* Blend animMap, stacked as square rows in rgba. 0 means one image. */
	int		animFrames;
	float		animSpeed;
} ueShader_t;

typedef struct ueQuad_s {
	float		x, y, w, h;
	float		s1, t1, s2, t2;
	byte		rgba[4];
	unsigned	handle;
} ueQuad_t;

static ueShader_t ue_shaders[UE_MAX_SHADERS];
static int ue_numShaders;
static ueQuad_t ue_quads[UE_MAX_QUADS];
static int ue_numQuads;

typedef struct ueMark_s {
	int		shader;
	float		origin[3];
	float		end[3];
	float		radius;
	byte		rgba[4];
} ueMark_t;

static ueMark_t ue_marks[UE_SPIKE_MAX_FX];
static int ue_numMarks;
static float ue_rgba[4] = { 1, 1, 1, 1 };
static char *ue_shaderText;
static int ue_shaderTextLen;

void R_LoadJPG( const char *filename, byte **pic, int *width, int *height );
void R_LoadPNG( const char *filename, byte **pic, int *width, int *height );
void R_LoadTGA( const char *filename, byte **pic, int *width, int *height );

static void UE_FreeShaders( void );
static void UE_SendQuads( void );
static void UE_AddQuad( float x, float y, float w, float h, float s1, float t1, float s2, float t2, unsigned handle );
#ifdef _WIN32
static int UE_SendRaw( const unsigned char *data, int len );
static void UE_SendPacket( unsigned char *pkt, int len );
static void UE_ResendImages( void );
#endif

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

static void UE_SendMap( void ) {
	int len = 0;
	unsigned char *pkt;
	if ( !ue_mapName[0] || ue_sock == INVALID_SOCKET ) {
		return;
	}
	pkt = UE_PackMap( ue_mapName, &len );
	UE_SendPacket( pkt, len );
}

static void UE_ResendMeshes( void ) {
	int i;
	int len = 0;
	unsigned char *hello = UE_PackHello( &len );
	UE_SendPacket( hello, len );
	UE_SendMap();
	for ( i = 0; i < ue_numModels; i++ ) {
		ue_models[i].sent = qfalse;
		UE_SendMesh( &ue_models[i] );
	}
	UE_ResendImages();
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

static int UE_IsEditorExe( const wchar_t *path ) {
	const wchar_t *base = wcsrchr( path, L'\\' );
	base = base ? base + 1 : path;
	return wcsstr( base, L"UnrealEditor" ) != NULL;
}

static int UE_FindBesideGame( wchar_t *dst, int dstChars, const wchar_t *rel ) {
	wchar_t exe[1024];
	wchar_t joined[1024];
	wchar_t *slash;

	if ( !GetModuleFileNameW( NULL, exe, ARRAY_LEN( exe ) ) ) {
		return 0;
	}
	slash = wcsrchr( exe, L'\\' );
	if ( !slash ) {
		return 0;
	}
	*slash = 0;
	_snwprintf( joined, ARRAY_LEN( joined ), L"%s\\%s", exe, rel );
	joined[ARRAY_LEN( joined ) - 1] = 0;
	if ( !GetFullPathNameW( joined, dstChars, dst, NULL ) ) {
		return 0;
	}
	return UE_FileExists( dst );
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

/* ue_picture selects the content root. import is the porter shell.
   remake is /Game/Remake. The token is read when the picture starts. */
static const wchar_t *UE_PictureToken( void ) {
	const char *mode;

	if ( !ue_pictureCvar ) {
		ue_pictureCvar = ri.Cvar_Get( "ue_picture", "import", CVAR_ARCHIVE );
	}
	mode = ue_pictureCvar->string;
	if ( mode && !Q_stricmp( mode, "remake" ) ) {
		ri.Printf( PRINT_ALL, "unreal picture mode remake\n" );
		return L"remake";
	}
	if ( !mode || Q_stricmp( mode, "import" ) ) {
		ri.Printf( PRINT_ALL, "unreal picture mode \"%s\" is unknown, using import\n", mode ? mode : "" );
	} else {
		ri.Printf( PRINT_ALL, "unreal picture mode import\n" );
	}
	return L"import";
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
	/* ue_editor wins. An Ioq3Spike.exe next to ioquake3.exe is the alpha
	   zip. Otherwise the installed editor. The cooked tree under
	   build-spike\picture is only used when neither of those exists. */
	{
		int found = 0;
		editor[0] = 0;
		if ( ue_editorCvar && ue_editorCvar->string[0] && UE_ToWide( ue_editorCvar->string, editor, ARRAY_LEN( editor ) ) && UE_FileExists( editor ) ) {
			found = 1;
		}
		if ( !found ) {
			found = UE_FindBesideGame( editor, ARRAY_LEN( editor ), L"Ioq3Spike.exe" );
		}
		if ( !found ) {
			found = UE_FindEditor( editor, ARRAY_LEN( editor ) );
		}
		if ( !found ) {
			found = UE_FindBesideGame( editor, ARRAY_LEN( editor ), L"..\\picture\\Windows\\Ioq3Spike.exe" );
		}
		if ( !found ) {
			ri.Printf( PRINT_ALL, "unreal picture was not launched. Set ue_editor.\n" );
			return;
		}
	}
	{
		const wchar_t *picture = UE_PictureToken();
		if ( UE_IsEditorExe( editor ) ) {
			if ( !UE_FindProject( project, ARRAY_LEN( project ) ) ) {
				ri.Printf( PRINT_ALL, "unreal picture was not launched. Set ue_project.\n" );
				return;
			}
			/* Python is for the importer commandlet, not this window. */
			_snwprintf( cmd, ARRAY_LEN( cmd ), L"\"%s\" \"%s\" -game -log -windowed -ResX=1280 -ResY=720 -nosplash -NoVerifyGC -DisablePlugins=PythonScriptPlugin -ioq3picture=%s", editor, project, picture );
		} else {
			project[0] = 0;
			_snwprintf( cmd, ARRAY_LEN( cmd ), L"\"%s\" -log -windowed -ResX=1280 -ResY=720 -ioq3picture=%s", editor, picture );
		}
	}
	cmd[ARRAY_LEN( cmd ) - 1] = 0;
	memset( &si, 0, sizeof( si ) );
	si.cb = sizeof( si );
	memset( &pi, 0, sizeof( pi ) );
	/* A packaged game looks for its content next to the exe. The editor
	   does not, and ioquake3's own directory must stay the working directory. */
	{
		wchar_t work[1024];
		const wchar_t *dir = NULL;
		if ( !UE_IsEditorExe( editor ) ) {
			const wchar_t *slash;
			_snwprintf( work, ARRAY_LEN( work ), L"%s", editor );
			work[ARRAY_LEN( work ) - 1] = 0;
			slash = wcsrchr( work, L'\\' );
			if ( slash ) {
				work[slash - work] = 0;
				dir = work;
			}
		}
		if ( !CreateProcessW( editor, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi ) ) {
			ri.Printf( PRINT_ALL, "unreal picture launch failed (%lu)\n", GetLastError() );
			return;
		}
	}
	CloseHandle( pi.hThread );
	ue_pictureProcess = pi.hProcess;
	WideCharToMultiByte( CP_ACP, 0, editor, -1, narrow, sizeof( narrow ), NULL, NULL );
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
	/* A full send buffer must not stall the game. Menu quit used to sit
	   forever inside send() while the picture stopped reading. */
	{
		/* A few-megabyte sarge frame block has to finish. A stuck picture
		   still unblocks, so quit cannot sit inside send forever. */
		DWORD sndMs = 4000;
		setsockopt( s, SOL_SOCKET, SO_SNDTIMEO, (char *)&sndMs, sizeof( sndMs ) );
	}
	ue_sock = s;
	ri.Printf( PRINT_ALL, "unreal spike connected to 127.0.0.1:%d\n", UE_SPIKE_PORT );
	UE_ResendMeshes();
}
#else
static void UE_TryConnect( void ) {}
static void UE_CloseSock( void ) {}
static void UE_SendMesh( ueStoredModel_t *m ) { (void)m; }
static void UE_SendMap( void ) {}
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

static void UE_StopPicture( void ) {
#ifdef _WIN32
	if ( !ue_pictureProcess ) {
		return;
	}
	/* The picture is a separate process. Closing this game used to leave
	   that window up, still holding the mouse, which reads as a freeze. */
	TerminateProcess( ue_pictureProcess, 0 );
	WaitForSingleObject( ue_pictureProcess, 2000 );
	CloseHandle( ue_pictureProcess );
	ue_pictureProcess = NULL;
#endif
}

static void UE_Shutdown( qboolean destroyWindow ) {
	UE_CloseSock();
	if ( destroyWindow ) {
		UE_StopPicture();
	}
	UE_FreeModels();
	UE_FreeShaders();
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
	UE_FreeShaders();
	UE_InitWindow( config );
	ri.Printf( PRINT_ALL, "----- unreal spike renderer -----\n" );
}

#define UE_MAX_SKINS 128

typedef struct ueSkinRec_s {
	char	name[MAX_QPATH];
	int	kind;		/* 0 default, 1 red, 2 blue */
} ueSkinRec_t;

static ueSkinRec_t ue_skins[UE_MAX_SKINS];
static int ue_numSkins;

static int UE_SkinKindFromName( const char *name ) {
	if ( !name ) {
		return 0;
	}
	if ( Q_stristr( name, "_blue" ) || Q_stristr( name, "/blue.skin" ) ) {
		return 2;
	}
	if ( Q_stristr( name, "_red" ) || Q_stristr( name, "/red.skin" ) ) {
		return 1;
	}
	return 0;
}

static int UE_SkinKindOf( int handle ) {
	if ( handle < 1 || handle > ue_numSkins ) {
		return 0;
	}
	return ue_skins[handle - 1].kind;
}

/* A missing file is 0 so cgame can fall back. The same path keeps its handle. */
static qhandle_t UE_RegisterSkin( const char *name ) {
	void *buf = NULL;
	int len;
	int i;
	if ( !name || !name[0] ) {
		return 0;
	}
	for ( i = 0; i < ue_numSkins; i++ ) {
		if ( !Q_stricmp( ue_skins[i].name, name ) ) {
			return i + 1;
		}
	}
	len = ri.FS_ReadFile( name, &buf );
	if ( !buf || len <= 0 ) {
		if ( buf ) {
			ri.FS_FreeFile( buf );
		}
		return 0;
	}
	ri.FS_FreeFile( buf );
	if ( ue_numSkins >= UE_MAX_SKINS ) {
		ri.Printf( PRINT_WARNING, "unreal spike: skin table full, %s\n", name );
		return 0;
	}
	Q_strncpyz( ue_skins[ue_numSkins].name, name, sizeof( ue_skins[0].name ) );
	ue_skins[ue_numSkins].kind = UE_SkinKindFromName( name );
	ue_numSkins++;
	return ue_numSkins;
}

static void UE_NoVis( const byte *vis ) { (void)vis; }
static void UE_NoEndRegistration( void ) {}
static void UE_ClearScene( void ) {
	ue_numScene = 0;
	ue_numLights = 0;
	ue_numMarks = 0;
}
static void UE_CaptureMark( qhandle_t hShader, int numVerts, const polyVert_t *verts, int num );
static void UE_NoPoly( qhandle_t hShader, int numVerts, const polyVert_t *verts, int num ) {
	UE_CaptureMark( hShader, numVerts, verts, num );
}
static void UE_PutU16( unsigned char *p, unsigned v ) {
	p[0] = (unsigned char)( v & 255 );
	p[1] = (unsigned char)( ( v >> 8 ) & 255 );
}

static void UE_PutU32( unsigned char *p, unsigned v ) {
	p[0] = (unsigned char)( v & 255 );
	p[1] = (unsigned char)( ( v >> 8 ) & 255 );
	p[2] = (unsigned char)( ( v >> 16 ) & 255 );
	p[3] = (unsigned char)( ( v >> 24 ) & 255 );
}

static void UE_PutF32( unsigned char *p, float v ) {
	unsigned u;
	memcpy( &u, &v, 4 );
	UE_PutU32( p, u );
}

static byte UE_ColorByte( float c ) {
	if ( c < 0.0f ) {
		c = 0.0f;
	}
	if ( c > 1.0f ) {
		c = 1.0f;
	}
	return (byte)( c * 255.0f + 0.5f );
}

static void UE_FreeShaders( void ) {
	int i;
	for ( i = 0; i < ue_numShaders; i++ ) {
		if ( ue_shaders[i].rgba ) {
			ri.Free( ue_shaders[i].rgba );
		}
	}
	memset( ue_shaders, 0, sizeof( ue_shaders ) );
	ue_numShaders = 0;
	ue_numQuads = 0;
	ue_rgba[0] = ue_rgba[1] = ue_rgba[2] = ue_rgba[3] = 1.0f;
	if ( ue_shaderText ) {
		free( ue_shaderText );
		ue_shaderText = NULL;
		ue_shaderTextLen = 0;
	}
}

static const char *UE_Lex( const char *p, const char *end, char *out, int outSize ) {
	int n = 0;
	out[0] = '\0';
	while ( p < end ) {
		if ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ) {
			p++;
			continue;
		}
		if ( p + 1 < end && p[0] == '/' && p[1] == '/' ) {
			while ( p < end && *p != '\n' ) {
				p++;
			}
			continue;
		}
		if ( p + 1 < end && p[0] == '/' && p[1] == '*' ) {
			p += 2;
			while ( p + 1 < end && !( p[0] == '*' && p[1] == '/' ) ) {
				p++;
			}
			if ( p + 1 < end ) {
				p += 2;
			}
			continue;
		}
		break;
	}
	if ( p >= end ) {
		return p;
	}
	if ( *p == '"' ) {
		p++;
		while ( p < end && *p != '"' ) {
			if ( n < outSize - 1 ) {
				out[n++] = *p;
			}
			p++;
		}
		if ( p < end && *p == '"' ) {
			p++;
		}
		out[n] = '\0';
		return p;
	}
	if ( *p == '{' || *p == '}' ) {
		out[0] = *p;
		out[1] = '\0';
		return p + 1;
	}
	while ( p < end && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '{' && *p != '}' && *p != '"' ) {
		if ( n < outSize - 1 ) {
			out[n++] = *p;
		}
		p++;
	}
	out[n] = '\0';
	return p;
}

static void UE_LoadShaderScripts( void ) {
	int nfiles = 0;
	int i;
	int total = 1;
	char **list;
	char path[MAX_QPATH];
	if ( ue_shaderText ) {
		return;
	}
	list = ri.FS_ListFiles( "scripts", ".shader", &nfiles );
	if ( list ) {
		for ( i = 0; i < nfiles; i++ ) {
			void *buf = NULL;
			long len;
			if ( !list[i] || !list[i][0] ) {
				continue;
			}
			if ( strchr( list[i], '/' ) || strchr( list[i], '\\' ) ) {
				Q_strncpyz( path, list[i], sizeof( path ) );
			} else {
				Com_sprintf( path, sizeof( path ), "scripts/%s", list[i] );
			}
			len = ri.FS_ReadFile( path, &buf );
			if ( buf && len > 0 && total < 8 * 1024 * 1024 ) {
				total += (int)len + 1;
			}
			if ( buf ) {
				ri.FS_FreeFile( buf );
			}
		}
	}
	ue_shaderText = (char *)malloc( (size_t)total );
	if ( !ue_shaderText ) {
		if ( list ) {
			ri.FS_FreeFileList( list );
		}
		return;
	}
	ue_shaderText[0] = '\0';
	ue_shaderTextLen = 0;
	if ( list ) {
		for ( i = 0; i < nfiles; i++ ) {
			void *buf = NULL;
			long len;
			if ( !list[i] || !list[i][0] ) {
				continue;
			}
			if ( strchr( list[i], '/' ) || strchr( list[i], '\\' ) ) {
				Q_strncpyz( path, list[i], sizeof( path ) );
			} else {
				Com_sprintf( path, sizeof( path ), "scripts/%s", list[i] );
			}
			len = ri.FS_ReadFile( path, &buf );
			if ( buf && len > 0 && ue_shaderTextLen + (int)len + 1 < total ) {
				memcpy( ue_shaderText + ue_shaderTextLen, buf, (size_t)len );
				ue_shaderTextLen += (int)len;
				ue_shaderText[ue_shaderTextLen++] = '\n';
				ue_shaderText[ue_shaderTextLen] = '\0';
			}
			if ( buf ) {
				ri.FS_FreeFile( buf );
			}
		}
		ri.FS_FreeFileList( list );
	}
}

/* MD3 pickup surfaces store models/powerups/armor/shard2.tga. The script
   name is that path without the image extension. */
static void UE_ShaderStem( const char *in, char *out, int outLen ) {
	const char *slash;
	const char *dot;
	const char *ext;
	if ( !out || outLen < 1 ) {
		return;
	}
	Q_strncpyz( out, in ? in : "", outLen );
	slash = strrchr( out, '/' );
	dot = strrchr( out, '.' );
	if ( !dot || ( slash && dot < slash ) ) {
		return;
	}
	ext = dot + 1;
	if ( !Q_stricmp( ext, "tga" ) || !Q_stricmp( ext, "jpg" ) || !Q_stricmp( ext, "jpeg" ) || !Q_stricmp( ext, "png" ) ) {
		out[(int)( dot - out )] = '\0';
	}
}

/* Pickup MD3s name the image. Other shaders stay an exact match so a mark
   or a weapon does not bind a different script. */
static int UE_SameShader( const char *scriptName, const char *query, const char *stem ) {
	if ( !scriptName || !query ) {
		return 0;
	}
	if ( !Q_stricmp( scriptName, query ) ) {
		return 1;
	}
	if ( Q_stristr( query, "models/powerups/" ) && stem && stem[0] && !Q_stricmp( scriptName, stem ) ) {
		return 1;
	}
	return 0;
}

/* First real map in the shader, or the white image when that is all it has.
   A pickup whose color is blended over an environment map uses that model
   texture. A sphere or a ring that only has an effect map keeps the first map. */
static qboolean UE_FindShaderImage( const char *shaderName, char *image, int imageSize, qboolean *whiteOnly ) {
	const char *p;
	const char *end;
	char tok[128];
	char name[128];
	char stem[128];
	image[0] = '\0';
	*whiteOnly = qfalse;
	UE_ShaderStem( shaderName, stem, sizeof( stem ) );
	UE_LoadShaderScripts();
	if ( !ue_shaderText ) {
		return qfalse;
	}
	p = ue_shaderText;
	end = ue_shaderText + ue_shaderTextLen;
	while ( p < end ) {
		int depth;
		qboolean match;
		qboolean sawWhite = qfalse;
		char found[128];
		char modelMap[128];
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' || tok[0] == '}' ) {
			continue;
		}
		Q_strncpyz( name, tok, sizeof( name ) );
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( tok[0] != '{' ) {
			continue;
		}
		depth = 1;
		match = UE_SameShader( name, shaderName, stem );
		found[0] = '\0';
		modelMap[0] = '\0';
		while ( p < end && depth > 0 ) {
			p = UE_Lex( p, end, tok, sizeof( tok ) );
			if ( !tok[0] ) {
				break;
			}
			if ( tok[0] == '{' ) {
				depth++;
				continue;
			}
			if ( tok[0] == '}' ) {
				depth--;
				continue;
			}
			if ( !match ) {
				continue;
			}
			if ( !Q_stricmp( tok, "map" ) || !Q_stricmp( tok, "clampmap" ) ) {
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				if ( tok[0] == '$' ) {
					if ( !Q_stricmp( tok, "$whiteimage" ) ) {
						sawWhite = qtrue;
					}
				} else if ( tok[0] && tok[0] != '{' ) {
					if ( !found[0] ) {
						Q_strncpyz( found, tok, sizeof( found ) );
					}
					if ( !Q_stricmpn( name, "models/powerups/", 16 ) && !Q_stricmpn( tok, "models/", 7 ) ) {
						Q_strncpyz( modelMap, tok, sizeof( modelMap ) );
					}
				}
			} else if ( !Q_stricmp( tok, "animMap" ) ) {
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				if ( !found[0] && tok[0] && tok[0] != '$' && tok[0] != '{' ) {
					Q_strncpyz( found, tok, sizeof( found ) );
				}
			}
		}
		if ( match ) {
			if ( modelMap[0] ) {
				Q_strncpyz( image, modelMap, imageSize );
				return qtrue;
			}
			if ( found[0] ) {
				Q_strncpyz( image, found, imageSize );
				return qtrue;
			}
			*whiteOnly = sawWhite;
			return sawWhite;
		}
	}
	return qfalse;
}

static byte *UE_LoadImageFile( const char *name, int *w, int *h );
static float UE_Atof( const char *s );

static int UE_ImageToken( const char *tok ) {
	return tok && tok[0] && tok[0] != '{' && tok[0] != '}'
		&& ( strchr( tok, '/' ) || strchr( tok, '.' ) );
}

/* railExplosion is a blend animMap. The ring shape is the texture alpha,
   so the first frame alone is a solid card. rocketExplosion is an additive
   animMap. Its fade is the rgbGen wave, so the first frame alone is a
   frozen flash. Stack those frames. Other additive hits stay on frame 0. */
static int UE_LoadBlendAnim( ueShader_t *shader ) {
	const char *p;
	const char *end;
	char tok[128];
	char name[128];
	char paths[8][MAX_QPATH];
	byte *pics[8];
	byte *atlas;
	int count = 0;
	int blend = -1;
	int matched = 0;
	int w0 = 0;
	int h0 = 0;
	int i;
	int bytes;
	float speed = 0.0f;
	if ( !shader || !shader->name[0] ) {
		return 0;
	}
	UE_LoadShaderScripts();
	if ( !ue_shaderText ) {
		return 0;
	}
	p = ue_shaderText;
	end = ue_shaderText + ue_shaderTextLen;
	while ( p < end && !matched ) {
		int depth;
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' || tok[0] == '}' ) {
			continue;
		}
		Q_strncpyz( name, tok, sizeof( name ) );
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( tok[0] != '{' ) {
			continue;
		}
		depth = 1;
		if ( Q_stricmp( name, shader->name ) ) {
			while ( p < end && depth > 0 ) {
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				if ( !tok[0] ) {
					break;
				}
				if ( tok[0] == '{' ) {
					depth++;
				} else if ( tok[0] == '}' ) {
					depth--;
				}
			}
			continue;
		}
		matched = 1;
		while ( p < end && depth > 0 ) {
			p = UE_Lex( p, end, tok, sizeof( tok ) );
			if ( !tok[0] ) {
				break;
			}
			if ( tok[0] == '{' ) {
				depth++;
				continue;
			}
			if ( tok[0] == '}' ) {
				depth--;
				continue;
			}
			if ( !Q_stricmp( tok, "animMap" ) && count == 0 ) {
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				speed = UE_Atof( tok );
				while ( count < 8 ) {
					const char *save = p;
					p = UE_Lex( p, end, tok, sizeof( tok ) );
					if ( !UE_ImageToken( tok ) ) {
						p = save;
						break;
					}
					Q_strncpyz( paths[count], tok, sizeof( paths[0] ) );
					count++;
				}
			} else if ( blend < 0 && ( !Q_stricmp( tok, "blendfunc" ) || !Q_stricmp( tok, "blendFunc" ) ) ) {
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				if ( !Q_stricmp( tok, "blend" ) || !Q_stricmp( tok, "GL_SRC_ALPHA" ) ) {
					blend = 1;
				} else {
					blend = 0;
				}
			}
		}
	}
	if ( !matched || count < 2 || speed <= 0.0f ) {
		return 0;
	}
	if ( blend != 1 && Q_stricmp( shader->name, "rocketExplosion" ) ) {
		return 0;
	}
	memset( pics, 0, sizeof( pics ) );
	for ( i = 0; i < count; i++ ) {
		int w = 0;
		int h = 0;
		byte *pic = UE_LoadImageFile( paths[i], &w, &h );
		if ( i == 0 ) {
			if ( !pic || w < 1 || h < 1 ) {
				if ( pic ) {
					ri.Free( pic );
				}
				return 0;
			}
			w0 = w;
			h0 = h;
			pics[i] = pic;
			continue;
		}
		if ( !pic || w != w0 || h != h0 ) {
			int n;
			if ( pic ) {
				ri.Free( pic );
			}
			/* gfx/colors/black is a jpeg, not the ring size. A clear frame
			   fades the ring out instead of covering it with a black card. */
			pic = (byte *)ri.Malloc( (size_t)w0 * (size_t)h0 * 4 );
			if ( !pic ) {
				for ( n = 0; n < i; n++ ) {
					ri.Free( pics[n] );
				}
				return 0;
			}
			memset( pic, 0, (size_t)w0 * (size_t)h0 * 4 );
		}
		pics[i] = pic;
	}
	bytes = w0 * h0 * 4;
	atlas = (byte *)ri.Malloc( (size_t)bytes * (size_t)count );
	if ( !atlas ) {
		for ( i = 0; i < count; i++ ) {
			ri.Free( pics[i] );
		}
		return 0;
	}
	for ( i = 0; i < count; i++ ) {
		memcpy( atlas + (size_t)bytes * (size_t)i, pics[i], (size_t)bytes );
		ri.Free( pics[i] );
	}
	shader->rgba = atlas;
	shader->w = w0;
	shader->h = h0 * count;
	shader->animFrames = count;
	shader->animSpeed = speed;
	shader->missing = qfalse;
	return 1;
}

static byte *UE_LoadOne( const char *path, int *w, int *h ) {
	byte *pic = NULL;
	const char *ext = COM_GetExtension( path );
	*w = 0;
	*h = 0;
	if ( !ext || !ext[0] ) {
		return NULL;
	}
	if ( !Q_stricmp( ext, "jpg" ) || !Q_stricmp( ext, "jpeg" ) ) {
		R_LoadJPG( path, &pic, w, h );
	} else if ( !Q_stricmp( ext, "png" ) ) {
		R_LoadPNG( path, &pic, w, h );
	} else {
		R_LoadTGA( path, &pic, w, h );
	}
	if ( !pic ) {
		return NULL;
	}
	if ( *w < 1 || *h < 1 || *w > UE_MAX_IMAGE || *h > UE_MAX_IMAGE ) {
		ri.Free( pic );
		return NULL;
	}
	return pic;
}

static byte *UE_LoadImageFile( const char *name, int *w, int *h ) {
	char base[MAX_QPATH];
	char alt[MAX_QPATH];
	byte *pic;
	const char *ext;
	if ( !name || !name[0] ) {
		return NULL;
	}
	ext = COM_GetExtension( name );
	if ( ext && ext[0] ) {
		pic = UE_LoadOne( name, w, h );
		if ( pic ) {
			return pic;
		}
	}
	COM_StripExtension( name, base, sizeof( base ) );
	Com_sprintf( alt, sizeof( alt ), "%s.png", base );
	pic = UE_LoadOne( alt, w, h );
	if ( pic ) {
		return pic;
	}
	Com_sprintf( alt, sizeof( alt ), "%s.tga", base );
	pic = UE_LoadOne( alt, w, h );
	if ( pic ) {
		return pic;
	}
	Com_sprintf( alt, sizeof( alt ), "%s.jpg", base );
	return UE_LoadOne( alt, w, h );
}

static void UE_MakeWhite( ueShader_t *shader ) {
	shader->rgba = (byte *)ri.Malloc( 4 );
	shader->rgba[0] = shader->rgba[1] = shader->rgba[2] = shader->rgba[3] = 255;
	shader->w = 1;
	shader->h = 1;
	shader->loaded = qtrue;
	shader->missing = qfalse;
}

static void UE_LoadShader( ueShader_t *shader ) {
	char image[128];
	qboolean whiteOnly = qfalse;
	byte *pic;
	int w = 0;
	int h = 0;
	if ( shader->loaded ) {
		return;
	}
	shader->loaded = qtrue;
	if ( !Q_stricmp( shader->name, "white" ) || !Q_stricmp( shader->name, "$whiteimage" ) ) {
		UE_MakeWhite( shader );
		return;
	}
	if ( UE_LoadBlendAnim( shader ) ) {
		ri.Printf( PRINT_ALL, "unreal picture: anim %s %d frames %dx%d\n",
			shader->name, shader->animFrames, shader->w, shader->h / shader->animFrames );
		return;
	}
	if ( UE_FindShaderImage( shader->name, image, sizeof( image ), &whiteOnly ) ) {
		if ( whiteOnly && !image[0] ) {
			UE_MakeWhite( shader );
			return;
		}
		pic = UE_LoadImageFile( image, &w, &h );
	} else {
		pic = UE_LoadImageFile( shader->name, &w, &h );
	}
	if ( !pic ) {
		shader->missing = qtrue;
		ri.Printf( PRINT_ALL, "unreal picture: no image for %s\n", shader->name );
		return;
	}
	shader->rgba = pic;
	shader->w = w;
	shader->h = h;
	shader->missing = qfalse;
	ri.Printf( PRINT_ALL, "unreal picture: image %s %dx%d\n", shader->name, w, h );
}

#ifdef _WIN32
static void UE_SendImage( ueShader_t *shader, unsigned handle ) {
	int pixels;
	int payload;
	unsigned char *pkt;
	if ( !shader->rgba || ue_sock == INVALID_SOCKET ) {
		return;
	}
	pixels = shader->w * shader->h * 4;
	payload = 12 + pixels;
	pkt = (unsigned char *)malloc( (size_t)payload + 4 );
	if ( !pkt ) {
		return;
	}
	UE_PutU32( pkt, (unsigned)payload );
	UE_PutU32( pkt + 4, UE_MSG_IMAGE );
	UE_PutU32( pkt + 8, handle );
	UE_PutU16( pkt + 12, (unsigned)shader->w );
	UE_PutU16( pkt + 14, (unsigned)shader->h );
	memcpy( pkt + 16, shader->rgba, (size_t)pixels );
	if ( UE_SendRaw( pkt, payload + 4 ) ) {
		shader->sent = qtrue;
	}
	free( pkt );
}

static void UE_SendCinematic( unsigned handle, int w, int h, const byte *rgba ) {
	int pixels;
	int payload;
	unsigned char *pkt;
	if ( !rgba || ue_sock == INVALID_SOCKET || w < 1 || h < 1 ) {
		return;
	}
	pixels = w * h * 4;
	payload = 12 + pixels;
	pkt = (unsigned char *)malloc( (size_t)payload + 4 );
	if ( !pkt ) {
		return;
	}
	UE_PutU32( pkt, (unsigned)payload );
	UE_PutU32( pkt + 4, UE_MSG_IMAGE );
	UE_PutU32( pkt + 8, handle );
	UE_PutU16( pkt + 12, (unsigned)w );
	UE_PutU16( pkt + 14, (unsigned)h );
	memcpy( pkt + 16, rgba, (size_t)pixels );
	UE_SendRaw( pkt, payload + 4 );
	free( pkt );
}

static void UE_ResendImages( void ) {
	int i;
	for ( i = 0; i < ue_numShaders; i++ ) {
		ue_shaders[i].sent = qfalse;
		if ( ue_shaders[i].loaded && ue_shaders[i].rgba ) {
			UE_SendImage( &ue_shaders[i], (unsigned)( i + 1 ) );
		}
	}
}
#endif

static void UE_EnsureImage( int handle ) {
	ueShader_t *shader;
	if ( handle < 1 || handle > ue_numShaders ) {
		return;
	}
	shader = &ue_shaders[handle - 1];
	UE_LoadShader( shader );
#ifdef _WIN32
	if ( shader->rgba && !shader->sent ) {
		UE_SendImage( shader, (unsigned)handle );
	}
#endif
}

static void UE_SendQuads( void ) {
#ifdef _WIN32
	int i;
	int payload;
	unsigned char *pkt;
	unsigned char *p;
	for ( i = 0; i < ue_numQuads; i++ ) {
		UE_EnsureImage( (int)ue_quads[i].handle );
	}
	payload = 10 + ue_numQuads * 40;
	pkt = (unsigned char *)malloc( (size_t)payload + 4 );
	if ( pkt && ue_sock != INVALID_SOCKET ) {
		UE_PutU32( pkt, (unsigned)payload );
		UE_PutU32( pkt + 4, UE_MSG_QUADS );
		UE_PutU16( pkt + 8, (unsigned)ue_numQuads );
		UE_PutU16( pkt + 10, (unsigned)ue_winW );
		UE_PutU16( pkt + 12, (unsigned)ue_winH );
		p = pkt + 14;
		for ( i = 0; i < ue_numQuads; i++ ) {
			const ueQuad_t *q = &ue_quads[i];
			UE_PutF32( p + 0, q->x );
			UE_PutF32( p + 4, q->y );
			UE_PutF32( p + 8, q->w );
			UE_PutF32( p + 12, q->h );
			UE_PutF32( p + 16, q->s1 );
			UE_PutF32( p + 20, q->t1 );
			UE_PutF32( p + 24, q->s2 );
			UE_PutF32( p + 28, q->t2 );
			p[32] = q->rgba[0];
			p[33] = q->rgba[1];
			p[34] = q->rgba[2];
			p[35] = q->rgba[3];
			UE_PutU32( p + 36, q->handle );
			p += 40;
		}
		UE_SendRaw( pkt, payload + 4 );
	}
	free( pkt );
#endif
	ue_numQuads = 0;
}

static qhandle_t UE_RegisterShader( const char *name ) {
	int i;
	if ( !name || !name[0] ) {
		return 0;
	}
	for ( i = 0; i < ue_numShaders; i++ ) {
		if ( !Q_stricmp( ue_shaders[i].name, name ) ) {
			return i + 1;
		}
	}
	if ( ue_numShaders >= UE_MAX_SHADERS ) {
		return 0;
	}
	memset( &ue_shaders[ue_numShaders], 0, sizeof( ue_shaders[0] ) );
	Q_strncpyz( ue_shaders[ue_numShaders].name, name, sizeof( ue_shaders[0].name ) );
	ue_numShaders++;
	return ue_numShaders;
}

static void UE_SetColor( const float *rgba ) {
	if ( !rgba ) {
		ue_rgba[0] = ue_rgba[1] = ue_rgba[2] = ue_rgba[3] = 1.0f;
		return;
	}
	ue_rgba[0] = rgba[0];
	ue_rgba[1] = rgba[1];
	ue_rgba[2] = rgba[2];
	ue_rgba[3] = rgba[3];
}

static void UE_AddQuad( float x, float y, float w, float h, float s1, float t1, float s2, float t2, unsigned handle ) {
	ueQuad_t *q;
	if ( w == 0.0f || h == 0.0f || ue_numQuads >= UE_MAX_QUADS || handle == 0 ) {
		return;
	}
	/* levelShotDetail is a multiply grain over the map photo. A translucent
	   draw of that texture replaces the photo with noise. */
	if ( handle <= (unsigned)ue_numShaders && !Q_stricmp( ue_shaders[handle - 1].name, "levelShotDetail" ) ) {
		return;
	}
	q = &ue_quads[ue_numQuads++];
	q->x = x;
	q->y = y;
	q->w = w;
	q->h = h;
	q->s1 = s1;
	q->t1 = t1;
	q->s2 = s2;
	q->t2 = t2;
	q->rgba[0] = UE_ColorByte( ue_rgba[0] );
	q->rgba[1] = UE_ColorByte( ue_rgba[1] );
	q->rgba[2] = UE_ColorByte( ue_rgba[2] );
	q->rgba[3] = UE_ColorByte( ue_rgba[3] );
	q->handle = handle;
}

static void UE_Pic( float x, float y, float w, float h, float s1, float t1, float s2, float t2, qhandle_t hShader ) {
	if ( hShader < 1 || hShader > ue_numShaders ) {
		return;
	}
	UE_AddQuad( x, y, w, h, s1, t1, s2, t2, (unsigned)hShader );
}

static int ue_cinLogged;

static void UE_Cinematic( int w, int h, int cols, int rows, const byte *data, int client, qboolean dirty ) {
	unsigned handle;
	(void)w;
	(void)h;
	if ( !dirty || !data || cols < 1 || rows < 1 || cols > UE_MAX_IMAGE || rows > UE_MAX_IMAGE ) {
		return;
	}
	if ( client < 0 || client > 15 ) {
		client = 0;
	}
	handle = (unsigned)UE_CIN_HANDLE + (unsigned)client;
#ifdef _WIN32
	UE_SendCinematic( handle, cols, rows, data );
#endif
	if ( !ue_cinLogged ) {
		ue_cinLogged = 1;
		ri.Printf( PRINT_ALL, "unreal picture: cinematic %dx%d\n", cols, rows );
	}
}

static void UE_Raw( int x, int y, int w, int h, int cols, int rows, const byte *data, int client, qboolean dirty ) {
	unsigned handle;
	UE_Cinematic( w, h, cols, rows, data, client, dirty );
	if ( client < 0 || client > 15 ) {
		client = 0;
	}
	handle = (unsigned)UE_CIN_HANDLE + (unsigned)client;
	UE_AddQuad( (float)x, (float)y, (float)w, (float)h, 0.0f, 0.0f, 1.0f, 1.0f, handle );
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
/* cgame clips a bullet hole through the renderer, not the clip map.
   The old stub returned no fragments, so the wall never received a poly. */
#define UE_MARK_VERTS 64
#define UE_MARK_FRONT 0
#define UE_MARK_BACK 1
#define UE_MARK_ON 2

static void UE_ChopPolyBehindPlane( int numInPoints, vec3_t inPoints[UE_MARK_VERTS],
	int *numOutPoints, vec3_t outPoints[UE_MARK_VERTS],
	const vec3_t normal, float dist, float epsilon ) {
	float dists[UE_MARK_VERTS + 4];
	int sides[UE_MARK_VERTS + 4];
	int counts[3];
	int i, j;
	float *p1, *p2, *clip;
	float dot, d;

	if ( numInPoints >= UE_MARK_VERTS - 2 ) {
		*numOutPoints = 0;
		return;
	}
	counts[0] = counts[1] = counts[2] = 0;
	for ( i = 0; i < numInPoints; i++ ) {
		dot = DotProduct( inPoints[i], normal ) - dist;
		dists[i] = dot;
		if ( dot > epsilon ) {
			sides[i] = UE_MARK_FRONT;
		} else if ( dot < -epsilon ) {
			sides[i] = UE_MARK_BACK;
		} else {
			sides[i] = UE_MARK_ON;
		}
		counts[sides[i]]++;
	}
	sides[i] = sides[0];
	dists[i] = dists[0];
	*numOutPoints = 0;
	if ( !counts[UE_MARK_FRONT] ) {
		return;
	}
	if ( !counts[UE_MARK_BACK] ) {
		*numOutPoints = numInPoints;
		Com_Memcpy( outPoints, inPoints, (size_t)numInPoints * sizeof( vec3_t ) );
		return;
	}
	for ( i = 0; i < numInPoints; i++ ) {
		p1 = inPoints[i];
		clip = outPoints[*numOutPoints];
		if ( sides[i] == UE_MARK_ON ) {
			VectorCopy( p1, clip );
			(*numOutPoints)++;
			continue;
		}
		if ( sides[i] == UE_MARK_FRONT ) {
			VectorCopy( p1, clip );
			(*numOutPoints)++;
			clip = outPoints[*numOutPoints];
		}
		if ( sides[i + 1] == UE_MARK_ON || sides[i + 1] == sides[i] ) {
			continue;
		}
		p2 = inPoints[( i + 1 ) % numInPoints];
		d = dists[i] - dists[i + 1];
		dot = ( d == 0.0f ) ? 0.0f : dists[i] / d;
		for ( j = 0; j < 3; j++ ) {
			clip[j] = p1[j] + dot * ( p2[j] - p1[j] );
		}
		(*numOutPoints)++;
	}
}

static void UE_AddMarkFragment( int numClipPoints, vec3_t clipPoints[2][UE_MARK_VERTS],
	int numPlanes, vec3_t *normals, const float *dists,
	int maxPoints, float *pointBuffer, int maxFragments, markFragment_t *fragmentBuffer,
	int *returnedPoints, int *returnedFragments ) {
	int pingPong = 0;
	int i;
	markFragment_t *mf;

	for ( i = 0; i < numPlanes; i++ ) {
		UE_ChopPolyBehindPlane( numClipPoints, clipPoints[pingPong],
			&numClipPoints, clipPoints[!pingPong], normals[i], dists[i], 0.5f );
		pingPong ^= 1;
		if ( numClipPoints == 0 ) {
			return;
		}
	}
	if ( numClipPoints + *returnedPoints > maxPoints ) {
		return;
	}
	if ( *returnedFragments >= maxFragments ) {
		return;
	}
	mf = fragmentBuffer + *returnedFragments;
	mf->firstPoint = *returnedPoints;
	mf->numPoints = numClipPoints;
	Com_Memcpy( pointBuffer + ( *returnedPoints ) * 3, clipPoints[pingPong],
		(size_t)numClipPoints * sizeof( vec3_t ) );
	*returnedPoints += numClipPoints;
	(*returnedFragments)++;
}

static int UE_TriOutside( const float *a, const float *b, const float *c,
	const vec3_t mins, const vec3_t maxs ) {
	int axis;
	for ( axis = 0; axis < 3; axis++ ) {
		float lo = a[axis];
		float hi = a[axis];
		if ( b[axis] < lo ) {
			lo = b[axis];
		}
		if ( c[axis] < lo ) {
			lo = c[axis];
		}
		if ( b[axis] > hi ) {
			hi = b[axis];
		}
		if ( c[axis] > hi ) {
			hi = c[axis];
		}
		if ( hi < mins[axis] || lo > maxs[axis] ) {
			return 1;
		}
	}
	return 0;
}

static int UE_MarkFragments( int numPoints, const vec3_t *points, const vec3_t projection,
	int maxPoints, vec3_t pointBuffer, int maxFragments, markFragment_t *fragmentBuffer ) {
	ueStoredModel_t *world;
	const ueMesh_t *mesh;
	vec3_t mins, maxs, projectionDir, v1, v2, temp;
	vec3_t normals[UE_MARK_VERTS + 2];
	float dists[UE_MARK_VERTS + 2];
	vec3_t clipPoints[2][UE_MARK_VERTS];
	int numPlanes;
	int returnedPoints = 0;
	int returnedFragments = 0;
	int i;
	float *out;
	static int logged;
	static int loggedHit;

	if ( numPoints <= 0 || !points || !projection || maxPoints <= 0 || maxFragments <= 0 || !pointBuffer || !fragmentBuffer ) {
		return 0;
	}
	world = UE_Find( "*0" );
	if ( !world || !world->hasMesh || !world->mesh.verts || !world->mesh.indices ) {
		return 0;
	}
	mesh = &world->mesh;
	VectorNormalize2( projection, projectionDir );
	ClearBounds( mins, maxs );
	if ( numPoints > UE_MARK_VERTS ) {
		numPoints = UE_MARK_VERTS;
	}
	for ( i = 0; i < numPoints; i++ ) {
		AddPointToBounds( points[i], mins, maxs );
		VectorAdd( points[i], projection, temp );
		AddPointToBounds( temp, mins, maxs );
		VectorMA( points[i], -20.0f, projectionDir, temp );
		AddPointToBounds( temp, mins, maxs );
	}
	for ( i = 0; i < 3; i++ ) {
		mins[i] -= 2.0f;
		maxs[i] += 2.0f;
	}
	for ( i = 0; i < numPoints; i++ ) {
		VectorSubtract( points[( i + 1 ) % numPoints], points[i], v1 );
		VectorScale( projection, -1.0f, v2 );
		CrossProduct( v1, v2, normals[i] );
		VectorNormalizeFast( normals[i] );
		dists[i] = DotProduct( normals[i], points[i] );
	}
	VectorCopy( projectionDir, normals[numPoints] );
	dists[numPoints] = DotProduct( normals[numPoints], points[0] ) - 32.0f;
	VectorCopy( projectionDir, normals[numPoints + 1] );
	VectorInverse( normals[numPoints + 1] );
	dists[numPoints + 1] = DotProduct( normals[numPoints + 1], points[0] ) - 20.0f;
	numPlanes = numPoints + 2;
	out = (float *)pointBuffer;
	for ( i = 0; i + 2 < mesh->numIndices && returnedFragments < maxFragments; i += 3 ) {
		unsigned ia = mesh->indices[i];
		unsigned ib = mesh->indices[i + 1];
		unsigned ic = mesh->indices[i + 2];
		const ueVertex_t *va;
		const ueVertex_t *vb;
		const ueVertex_t *vc;
		vec3_t geo, nsum, e1, e2;
		int numClip = 3;
		if ( ia >= (unsigned)mesh->numVerts || ib >= (unsigned)mesh->numVerts || ic >= (unsigned)mesh->numVerts ) {
			continue;
		}
		va = &mesh->verts[ia];
		vb = &mesh->verts[ib];
		vc = &mesh->verts[ic];
		if ( UE_TriOutside( va->xyz, vb->xyz, vc->xyz, mins, maxs ) ) {
			continue;
		}
		VectorSubtract( vb->xyz, va->xyz, e1 );
		VectorSubtract( vc->xyz, va->xyz, e2 );
		CrossProduct( e1, e2, geo );
		if ( VectorNormalize( geo ) < 0.001f ) {
			continue;
		}
		VectorAdd( va->normal, vb->normal, nsum );
		VectorAdd( nsum, vc->normal, nsum );
		if ( DotProduct( geo, nsum ) < 0.0f ) {
			VectorInverse( geo );
		}
		if ( DotProduct( geo, projectionDir ) > -0.5f ) {
			continue;
		}
		VectorCopy( va->xyz, clipPoints[0][0] );
		VectorCopy( vb->xyz, clipPoints[0][1] );
		VectorCopy( vc->xyz, clipPoints[0][2] );
		UE_AddMarkFragment( numClip, clipPoints, numPlanes, normals, dists,
			maxPoints, out, maxFragments, fragmentBuffer, &returnedPoints, &returnedFragments );
	}
	if ( !logged || ( !loggedHit && returnedFragments > 0 ) ) {
		if ( returnedFragments > 0 ) {
			loggedHit = 1;
		}
		logged = 1;
		ri.Printf( PRINT_ALL, "unreal spike: mark fragments %d\n", returnedFragments );
	}
	return returnedFragments;
}

static void UE_TakeAlbedo( ueMesh_t *mesh, byte *pic, int w, int h ) {
	int bytes;
	if ( !pic || w < 1 || h < 1 || w > UE_MAX_IMAGE || h > UE_MAX_IMAGE ) {
		if ( pic ) {
			ri.Free( pic );
		}
		return;
	}
	bytes = w * h * 4;
	mesh->albedo = (unsigned char *)malloc( (size_t)bytes );
	if ( !mesh->albedo ) {
		ri.Free( pic );
		return;
	}
	memcpy( mesh->albedo, pic, (size_t)bytes );
	mesh->albedoW = w;
	mesh->albedoH = h;
	ri.Free( pic );
}

static byte *UE_ImageForName( const char *shader, int *w, int *h ) {
	char image[128];
	qboolean whiteOnly = qfalse;
	if ( !shader || !shader[0] ) {
		return NULL;
	}
	if ( UE_FindShaderImage( shader, image, sizeof( image ), &whiteOnly ) ) {
		if ( image[0] ) {
			return UE_LoadImageFile( image, w, h );
		}
		return NULL;
	}
	return UE_LoadImageFile( shader, w, h );
}

static int UE_ReadSkinLines( const char *text, int len, char surfs[][64], char images[][MAX_QPATH], int maxLines ) {
	int count = 0;
	int i = 0;
	while ( i < len && count < maxLines ) {
		int start = i;
		int comma = -1;
		int end;
		int nameLen;
		int pathLen;
		int path;
		while ( i < len && text[i] != '\n' && text[i] != '\r' ) {
			if ( text[i] == ',' && comma < 0 ) {
				comma = i;
			}
			i++;
		}
		end = i;
		if ( comma > start ) {
			nameLen = comma - start;
			path = comma + 1;
			while ( nameLen > 0 && ( text[start + nameLen - 1] == ' ' || text[start + nameLen - 1] == '\t' ) ) {
				nameLen--;
			}
			while ( path < end && ( text[path] == ' ' || text[path] == '\t' ) ) {
				path++;
			}
			while ( end > path && ( text[end - 1] == ' ' || text[end - 1] == '\t' ) ) {
				end--;
			}
			pathLen = end - path;
			if ( nameLen > 0 && pathLen > 0 && memchr( text + path, '/', (size_t)pathLen ) ) {
				if ( nameLen > 63 ) {
					nameLen = 63;
				}
				if ( pathLen >= MAX_QPATH ) {
					pathLen = MAX_QPATH - 1;
				}
				memcpy( surfs[count], text + start, (size_t)nameLen );
				surfs[count][nameLen] = '\0';
				memcpy( images[count], text + path, (size_t)pathLen );
				images[count][pathLen] = '\0';
				count++;
			}
		}
		while ( i < len && ( text[i] == '\n' || text[i] == '\r' ) ) {
			i++;
		}
	}
	return count;
}

static void UE_CopyPartImage( ueMeshPart_t *part, byte *pic, int w, int h );

static int UE_LoadSkinTable( const char *path, char surfs[][64], char images[][MAX_QPATH], int maxLines ) {
	void *buf = NULL;
	int len;
	int lines;
	if ( !path || !path[0] ) {
		return 0;
	}
	len = ri.FS_ReadFile( path, &buf );
	if ( !buf || len <= 0 ) {
		if ( buf ) {
			ri.FS_FreeFile( buf );
		}
		return 0;
	}
	lines = UE_ReadSkinLines( (const char *)buf, len, surfs, images, maxLines );
	ri.FS_FreeFile( buf );
	return lines;
}

static const char *UE_FindSkinImage( char surfs[][64], char images[][MAX_QPATH], int lines, const char *surf ) {
	int i;
	if ( !surf || !surf[0] ) {
		return NULL;
	}
	for ( i = 0; i < lines; i++ ) {
		if ( !Q_stricmp( surfs[i], surf ) ) {
			return images[i];
		}
	}
	return NULL;
}

static void UE_PlayerSkinPath( const char *model, const char *which, char *out, int outLen ) {
	char *dot;
	Q_strncpyz( out, model, outLen );
	dot = strrchr( out, '.' );
	if ( dot ) {
		*dot = '\0';
	}
	Q_strcat( out, outLen, "_" );
	Q_strcat( out, outLen, which );
	Q_strcat( out, outLen, ".skin" );
}

static void UE_StoreTeamImage( ueMeshPart_t *part, int which, const char *image ) {
	byte *pic;
	int w = 0;
	int h = 0;
	int bytes;
	unsigned char **dst;
	int *dw;
	int *dh;
	if ( !part || !image || !image[0] ) {
		return;
	}
	pic = UE_ImageForName( image, &w, &h );
	if ( !pic || w < 1 || h < 1 || w > 2048 || h > 2048 ) {
		if ( pic ) {
			ri.Free( pic );
		}
		return;
	}
	if ( which == 1 ) {
		dst = &part->rgbaRed;
		dw = &part->texWRed;
		dh = &part->texHRed;
	} else {
		dst = &part->rgbaBlue;
		dw = &part->texWBlue;
		dh = &part->texHBlue;
	}
	bytes = w * h * 4;
	*dst = (unsigned char *)malloc( (size_t)bytes );
	if ( !*dst ) {
		ri.Free( pic );
		return;
	}
	memcpy( *dst, pic, (size_t)bytes );
	*dw = w;
	*dh = h;
	ri.Free( pic );
}

/* One part per MD3 surface, from lower_default.skin (and the red and blue
   files when they exist). The largest surface no longer paints the whole body. */
static void UE_AttachPlayerSkin( ueMesh_t *mesh, const ueMd3Surf_t *surfs, int numSurfs ) {
	char defPath[MAX_QPATH];
	char redPath[MAX_QPATH];
	char bluePath[MAX_QPATH];
	char defSurfs[32][64];
	char defImages[32][MAX_QPATH];
	char redSurfs[32][64];
	char redImages[32][MAX_QPATH];
	char blueSurfs[32][64];
	char blueImages[32][MAX_QPATH];
	int defN;
	int redN;
	int blueN;
	int i;
	int redCount = 0;
	int blueCount = 0;

	if ( !mesh || !mesh->name[0] ) {
		return;
	}
	UE_PlayerSkinPath( mesh->name, "default", defPath, sizeof( defPath ) );
	UE_PlayerSkinPath( mesh->name, "red", redPath, sizeof( redPath ) );
	UE_PlayerSkinPath( mesh->name, "blue", bluePath, sizeof( bluePath ) );
	defN = UE_LoadSkinTable( defPath, defSurfs, defImages, 32 );
	redN = UE_LoadSkinTable( redPath, redSurfs, redImages, 32 );
	blueN = UE_LoadSkinTable( bluePath, blueSurfs, blueImages, 32 );
	for ( i = 0; i < numSurfs; i++ ) {
		const char *image;
		const char *teamImage;
		ueMeshPart_t *part;
		byte *pic;
		int w = 0;
		int h = 0;
		if ( surfs[i].numIndices < 3 ) {
			continue;
		}
		if ( mesh->numParts >= UE_MAX_PARTS ) {
			ri.Printf( PRINT_WARNING, "unreal spike: %s ran out of parts\n", mesh->name );
			break;
		}
		image = UE_FindSkinImage( defSurfs, defImages, defN, surfs[i].name );
		part = &mesh->parts[mesh->numParts];
		memset( part, 0, sizeof( *part ) );
		part->firstIndex = surfs[i].firstIndex;
		part->numIndices = surfs[i].numIndices;
		pic = NULL;
		if ( image && image[0] ) {
			pic = UE_ImageForName( image, &w, &h );
		}
		if ( !pic && surfs[i].shader[0] ) {
			pic = UE_ImageForName( surfs[i].shader, &w, &h );
		}
		UE_CopyPartImage( part, pic, w, h );
		if ( !part->rgba ) {
			continue;
		}
		mesh->numParts++;
		teamImage = UE_FindSkinImage( redSurfs, redImages, redN, surfs[i].name );
		if ( teamImage ) {
			UE_StoreTeamImage( part, 1, teamImage );
			if ( part->rgbaRed ) {
				redCount++;
			}
		}
		teamImage = UE_FindSkinImage( blueSurfs, blueImages, blueN, surfs[i].name );
		if ( teamImage ) {
			UE_StoreTeamImage( part, 2, teamImage );
			if ( part->rgbaBlue ) {
				blueCount++;
			}
		}
	}
	if ( redCount > 0 || blueCount > 0 ) {
		ri.Printf( PRINT_ALL, "unreal spike: %s team skins red %d blue %d\n", mesh->name, redCount, blueCount );
	}
}

static int UE_IsOne( const char *s ) {
	return !Q_stricmp( s, "GL_ONE" ) || !Q_stricmp( s, "one" );
}

static int UE_IsSrcAlpha( const char *s ) {
	return !Q_stricmp( s, "GL_SRC_ALPHA" ) || !Q_stricmp( s, "src_alpha" );
}

/* Flame cards on the rocket are blendfunc add. The body is not. */
static int UE_ShaderIsAdditive( const char *shaderName ) {
	const char *p;
	const char *end;
	char tok[128];
	char name[128];
	char stem[128];
	int additive = 0;
	if ( !shaderName || !shaderName[0] ) {
		return 0;
	}
	UE_ShaderStem( shaderName, stem, sizeof( stem ) );
	UE_LoadShaderScripts();
	if ( !ue_shaderText ) {
		return 0;
	}
	p = ue_shaderText;
	end = ue_shaderText + ue_shaderTextLen;
	while ( p < end && !additive ) {
		int depth;
		int match;
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' || tok[0] == '}' ) {
			continue;
		}
		Q_strncpyz( name, tok, sizeof( name ) );
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( tok[0] != '{' ) {
			continue;
		}
		depth = 1;
		/* The flash stores models/ammo/rocket/rockfls1.tga. The script name
		   drops the extension. Stem match stays here so a weapon image does
		   not pick up a different shader. */
		match = UE_SameShader( name, shaderName, stem )
			|| ( stem[0] && !Q_stricmp( name, stem ) );
		while ( p < end && depth > 0 ) {
			p = UE_Lex( p, end, tok, sizeof( tok ) );
			if ( !tok[0] ) {
				break;
			}
			if ( tok[0] == '{' ) {
				depth++;
				continue;
			}
			if ( tok[0] == '}' ) {
				depth--;
				continue;
			}
			if ( !match || Q_stricmp( tok, "blendfunc" ) ) {
				continue;
			}
			p = UE_Lex( p, end, tok, sizeof( tok ) );
			if ( !Q_stricmp( tok, "add" ) || !Q_stricmp( tok, "GL_add" ) ) {
				additive = 1;
			} else {
				char src[64];
				Q_strncpyz( src, tok, sizeof( src ) );
				p = UE_Lex( p, end, tok, sizeof( tok ) );
				if ( ( UE_IsOne( src ) && UE_IsOne( tok ) ) || ( UE_IsSrcAlpha( src ) && UE_IsOne( tok ) ) ) {
					additive = 1;
				}
			}
		}
	}
	return additive;
}

static void UE_CopyPartImage( ueMeshPart_t *part, byte *pic, int w, int h ) {
	int bytes;
	if ( !pic || w < 1 || h < 1 || w > 2048 || h > 2048 ) {
		if ( pic ) {
			ri.Free( pic );
		}
		return;
	}
	bytes = w * h * 4;
	part->rgba = (unsigned char *)malloc( (size_t)bytes );
	if ( !part->rgba ) {
		ri.Free( pic );
		return;
	}
	memcpy( part->rgba, pic, (size_t)bytes );
	part->texW = w;
	part->texH = h;
	ri.Free( pic );
}

/* Pickup part flags. Bit 0 stays the additive blend so a weapon flame is
   unchanged. The picture reads that bit on its own. Scroll bytes must not
   turn a solid shard into a flame card. */
#define UE_PART_ADD	1
#define UE_PART_UNLIT	2
#define UE_PART_ENV	4
#define UE_PART_ALPHA	8

static float UE_Atof( const char *s ) {
	float sign = 1.0f;
	float value = 0.0f;
	float place = 0.1f;
	int frac = 0;
	if ( !s || !s[0] ) {
		return 0.0f;
	}
	if ( *s == '-' ) {
		sign = -1.0f;
		s++;
	} else if ( *s == '+' ) {
		s++;
	}
	while ( *s ) {
		if ( *s == '.' ) {
			frac = 1;
			s++;
			continue;
		}
		if ( *s < '0' || *s > '9' ) {
			break;
		}
		if ( !frac ) {
			value = value * 10.0f + (float)( *s - '0' );
		} else {
			value += place * (float)( *s - '0' );
			place *= 0.1f;
		}
		s++;
	}
	return sign * value;
}

static int UE_ScrollByte( float speed ) {
	int v = (int)( speed >= 0.0f ? speed * 10.0f + 0.5f : speed * 10.0f - 0.5f );
	if ( v < -128 ) {
		v = -128;
	}
	if ( v > 127 ) {
		v = 127;
	}
	return v & 255;
}

static int UE_PackPartFlags( int blend, int env, float scrollS, float scrollT, float rotate, float scale ) {
	int flags = UE_PART_UNLIT;
	int scaleN;
	int rotateN;
	if ( blend == 1 ) {
		flags |= UE_PART_ADD;
	} else if ( blend == 2 ) {
		flags |= UE_PART_ALPHA;
	}
	if ( env ) {
		flags |= UE_PART_ENV;
	}
	if ( scale < 1.5f ) {
		scaleN = 0;
	} else {
		scaleN = (int)( scale + 0.5f );
		if ( scaleN > 15 ) {
			scaleN = 15;
		}
	}
	if ( rotate < 0.0f ) {
		rotate = -rotate;
	}
	rotateN = (int)( rotate * 0.5f + 0.5f );
	if ( rotateN > 255 ) {
		rotateN = 255;
	}
	flags |= scaleN << 4;
	flags |= UE_ScrollByte( scrollS ) << 8;
	flags |= UE_ScrollByte( scrollT ) << 16;
	flags |= rotateN << 24;
	return flags;
}

typedef struct uePowerStage_s {
	char	image[128];
	int	flags;
} uePowerStage_t;

/* One part per shader stage. A shard is chrome plus a tint, and a large
   health cross is a gold sphere map plus a scrolling electric overlay.
   Collapsing those into the last map is why the pickup color was flat. */
static int UE_ParsePowerStages( const char *shaderName, uePowerStage_t *out, int maxOut ) {
	const char *p;
	const char *end;
	char tok[128];
	char name[128];
	char stem[128];
	int count = 0;
	if ( !shaderName || !shaderName[0] || !out || maxOut < 1 ) {
		return 0;
	}
	UE_ShaderStem( shaderName, stem, sizeof( stem ) );
	UE_LoadShaderScripts();
	if ( !ue_shaderText ) {
		return 0;
	}
	p = ue_shaderText;
	end = ue_shaderText + ue_shaderTextLen;
	while ( p < end ) {
		int depth;
		int match;
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( !tok[0] ) {
			break;
		}
		if ( tok[0] == '{' || tok[0] == '}' ) {
			continue;
		}
		Q_strncpyz( name, tok, sizeof( name ) );
		p = UE_Lex( p, end, tok, sizeof( tok ) );
		if ( tok[0] != '{' ) {
			continue;
		}
		depth = 1;
		match = UE_SameShader( name, shaderName, stem );
		while ( p < end && depth > 0 ) {
			p = UE_Lex( p, end, tok, sizeof( tok ) );
			if ( !tok[0] ) {
				break;
			}
			if ( tok[0] == '{' ) {
				depth++;
				if ( !( match && depth == 2 ) ) {
					continue;
				}
				{
					char image[128];
					int blend = 0;
					int env = 0;
					float scrollS = 0.0f;
					float scrollT = 0.0f;
					float rotate = 0.0f;
					float scale = 1.0f;
					image[0] = '\0';
					while ( p < end && depth > 1 ) {
						p = UE_Lex( p, end, tok, sizeof( tok ) );
						if ( !tok[0] ) {
							break;
						}
						if ( tok[0] == '{' ) {
							depth++;
							continue;
						}
						if ( tok[0] == '}' ) {
							depth--;
							continue;
						}
						if ( depth != 2 ) {
							continue;
						}
						if ( !Q_stricmp( tok, "map" ) || !Q_stricmp( tok, "clampmap" ) ) {
							p = UE_Lex( p, end, tok, sizeof( tok ) );
							if ( tok[0] && tok[0] != '$' && tok[0] != '{' && tok[0] != '}' && !image[0] ) {
								Q_strncpyz( image, tok, sizeof( image ) );
							}
						} else if ( !Q_stricmp( tok, "blendfunc" ) ) {
							char src[64];
							p = UE_Lex( p, end, tok, sizeof( tok ) );
							if ( !Q_stricmp( tok, "add" ) || !Q_stricmp( tok, "GL_add" ) ) {
								blend = 1;
							} else if ( !Q_stricmp( tok, "blend" ) ) {
								blend = 2;
							} else {
								Q_strncpyz( src, tok, sizeof( src ) );
								p = UE_Lex( p, end, tok, sizeof( tok ) );
								if ( ( UE_IsOne( src ) && UE_IsOne( tok ) ) || ( UE_IsSrcAlpha( src ) && UE_IsOne( tok ) ) ) {
									blend = 1;
								} else if ( UE_IsSrcAlpha( src ) && ( !Q_stricmp( tok, "GL_ONE_MINUS_SRC_ALPHA" ) || !Q_stricmp( tok, "one_minus_src_alpha" ) ) ) {
									blend = 2;
								}
							}
						} else if ( !Q_stricmp( tok, "tcGen" ) ) {
							p = UE_Lex( p, end, tok, sizeof( tok ) );
							if ( !Q_stricmp( tok, "environment" ) ) {
								env = 1;
							}
						} else if ( !Q_stricmp( tok, "tcMod" ) ) {
							p = UE_Lex( p, end, tok, sizeof( tok ) );
							if ( !Q_stricmp( tok, "scroll" ) ) {
								p = UE_Lex( p, end, tok, sizeof( tok ) );
								scrollS = UE_Atof( tok );
								p = UE_Lex( p, end, tok, sizeof( tok ) );
								scrollT = UE_Atof( tok );
							} else if ( !Q_stricmp( tok, "rotate" ) ) {
								p = UE_Lex( p, end, tok, sizeof( tok ) );
								rotate = UE_Atof( tok );
							} else if ( !Q_stricmp( tok, "scale" ) ) {
								p = UE_Lex( p, end, tok, sizeof( tok ) );
								scale = UE_Atof( tok );
								p = UE_Lex( p, end, tok, sizeof( tok ) );
							} else if ( !Q_stricmp( tok, "turb" ) || !Q_stricmp( tok, "stretch" ) ) {
								int skip;
								for ( skip = 0; skip < 4; skip++ ) {
									p = UE_Lex( p, end, tok, sizeof( tok ) );
								}
							}
						}
					}
					if ( image[0] && count < maxOut ) {
						Q_strncpyz( out[count].image, image, sizeof( out[count].image ) );
						out[count].flags = UE_PackPartFlags( blend, env, scrollS, scrollT, rotate, scale );
						count++;
					}
				}
				continue;
			}
			if ( tok[0] == '}' ) {
				depth--;
				continue;
			}
		}
		if ( match ) {
			return count;
		}
	}
	return 0;
}

static void UE_AddPowerPart( ueMesh_t *mesh, const ueMd3Surf_t *surf, int flags, const char *image ) {
	ueMeshPart_t *part;
	byte *pic;
	int w = 0;
	int h = 0;
	if ( !mesh || !surf || surf->numIndices < 3 || !image || !image[0] ) {
		return;
	}
	if ( mesh->numParts >= UE_MAX_PARTS ) {
		ri.Printf( PRINT_WARNING, "unreal spike: %s ran out of parts\n", mesh->name );
		return;
	}
	pic = UE_LoadImageFile( image, &w, &h );
	if ( !pic ) {
		ri.Printf( PRINT_WARNING, "unreal spike: pickup image %s missing\n", image );
		return;
	}
	part = &mesh->parts[mesh->numParts];
	memset( part, 0, sizeof( *part ) );
	part->firstIndex = surf->firstIndex;
	part->numIndices = surf->numIndices;
	part->additive = flags;
	UE_CopyPartImage( part, pic, w, h );
	if ( !part->rgba ) {
		return;
	}
	mesh->numParts++;
	ri.Printf( PRINT_ALL, "unreal spike: %s stage flags 0x%x %s\n", mesh->name, flags, image );
}

static void UE_AttachPowerupParts( ueMesh_t *mesh, const ueMd3Surf_t *surfs, int numSurfs ) {
	int i;
	for ( i = 0; i < numSurfs; i++ ) {
		uePowerStage_t stages[4];
		int n;
		int s;
		if ( surfs[i].numIndices < 3 ) {
			continue;
		}
		n = UE_ParsePowerStages( surfs[i].shader, stages, 4 );
		if ( n < 1 ) {
			char image[128];
			qboolean whiteOnly = qfalse;
			int flags = UE_PART_UNLIT;
			if ( UE_ShaderIsAdditive( surfs[i].shader ) ) {
				flags |= UE_PART_ADD;
			}
			image[0] = '\0';
			if ( UE_FindShaderImage( surfs[i].shader, image, sizeof( image ), &whiteOnly ) && image[0] ) {
				UE_AddPowerPart( mesh, &surfs[i], flags, image );
			}
			continue;
		}
		for ( s = 0; s < n; s++ ) {
			UE_AddPowerPart( mesh, &surfs[i], stages[s].flags, stages[s].image );
		}
	}
}

/* One material for the whole MD3 paints the rocket flame with the body.
   Keep each surface, and mark the add blends so the picture does not draw
   those cards as solid metal. */
static void UE_AttachSurfaceParts( ueMesh_t *mesh, const ueMd3Surf_t *surfs, int numSurfs ) {
	int i;
	int additive = 0;
	int differ = 0;
	if ( numSurfs < 1 ) {
		return;
	}
	/* Shards, armor, health, and powerups. Weapon flames stay on the path below. */
	if ( !Q_stricmpn( mesh->name, "models/powerups/", 16 ) ) {
		UE_AttachPowerupParts( mesh, surfs, numSurfs );
		return;
	}
	for ( i = 0; i < numSurfs; i++ ) {
		if ( UE_ShaderIsAdditive( surfs[i].shader ) ) {
			additive = 1;
		}
		if ( i > 0 && Q_stricmp( surfs[i].shader, surfs[0].shader ) ) {
			differ = 1;
		}
	}
	/* One opaque surface keeps the single albedo. A health sphere or an
	   additive powerup shell is one surface, and it still has to be a part
	   or the picture draws that glow as solid skin. */
	if ( !additive && !differ ) {
		return;
	}
	for ( i = 0; i < numSurfs && mesh->numParts < UE_MAX_PARTS; i++ ) {
		ueMeshPart_t *part;
		int w = 0;
		int h = 0;
		byte *pic;
		if ( surfs[i].numIndices < 3 ) {
			continue;
		}
		part = &mesh->parts[mesh->numParts];
		memset( part, 0, sizeof( *part ) );
		part->firstIndex = surfs[i].firstIndex;
		part->numIndices = surfs[i].numIndices;
		part->additive = UE_ShaderIsAdditive( surfs[i].shader );
		pic = UE_ImageForName( surfs[i].shader, &w, &h );
		UE_CopyPartImage( part, pic, w, h );
		mesh->numParts++;
	}
}

static void UE_AttachWeaponImage( ueMesh_t *mesh, const ueMd3Surf_t *surfs, int numSurfs ) {
	int i;
	int best = -1;
	int bestVerts = -1;
	int w = 0;
	int h = 0;
	byte *pic = NULL;
	char fallback[MAX_QPATH];
	char *dot;

	for ( i = 0; i < numSurfs; i++ ) {
		if ( !surfs[i].shader[0] ) {
			continue;
		}
		if ( surfs[i].numVerts > bestVerts ) {
			best = i;
			bestVerts = surfs[i].numVerts;
		}
	}
	if ( best >= 0 ) {
		pic = UE_ImageForName( surfs[best].shader, &w, &h );
	}
	if ( !pic ) {
		Q_strncpyz( fallback, mesh->name, sizeof( fallback ) );
		dot = strrchr( fallback, '.' );
		if ( dot ) {
			*dot = '\0';
		}
		pic = UE_ImageForName( fallback, &w, &h );
	}
	UE_TakeAlbedo( mesh, pic, w, h );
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
		if ( ( UE_AcceptWeaponModel( name ) || UE_AcceptPlayerModel( name ) ) && !existing->hasMesh ) {
			return 0;
		}
		return UE_Handle( existing );
	}
	m = UE_Add( name );
	if ( !m ) {
		return 0;
	}
	if ( name[0] == '*' || ( !UE_AcceptPlayerModel( name ) && !UE_AcceptWeaponModel( name ) ) ) {
		return UE_Handle( m );
	}
	Q_strncpyz( filename, name, sizeof( filename ) );
	if ( !strchr( filename, '.' ) ) {
		Q_strcat( filename, sizeof( filename ), ".md3" );
	}
	len = ri.FS_ReadFile( filename, &buf );
	if ( !buf || len <= 0 ) {
		ri.Printf( PRINT_WARNING, "unreal spike: could not read %s\n", filename );
		/* cgame treats 0 as missing and falls back, for example shotgun_hand. */
		if ( UE_AcceptWeaponModel( name ) || UE_AcceptPlayerModel( name ) ) {
			return 0;
		}
		return UE_Handle( m );
	}
	err[0] = '\0';
	memset( &mesh, 0, sizeof( mesh ) );
	memset( &pose, 0, sizeof( pose ) );
	{
		float *xyz = NULL;
		float *normals = NULL;
		char *frameNames = NULL;
		ueMd3Surf_t surfs[MD3_MAX_SURFACES];
		int numSurfs = 0;
		int frames;
		if ( !UE_LoadMd3Morph( (const unsigned char *)buf, len, name, &mesh, &pose, &xyz, &normals, &frameNames, surfs, MD3_MAX_SURFACES, &numSurfs, err, sizeof( err ) ) ) {
			ri.Printf( PRINT_WARNING, "unreal spike: %s (%s)\n", filename, err[0] ? err : "parse failed" );
			UE_FreeMesh( &mesh );
			UE_FreePose( &pose );
			free( xyz );
			free( normals );
			free( frameNames );
			ri.FS_FreeFile( buf );
			if ( UE_AcceptWeaponModel( name ) || UE_AcceptPlayerModel( name ) ) {
				return 0;
			}
			return UE_Handle( m );
		}
		ri.FS_FreeFile( buf );
		free( frameNames );
		frames = pose.numFrames;
		if ( mesh.numVerts > 0 && frames > 1 && xyz && normals ) {
			mesh.animFrames = frames;
			mesh.animXyz = xyz;
			mesh.animNrm = normals;
		} else {
			free( xyz );
			free( normals );
			mesh.animFrames = 1;
		}
		if ( UE_AcceptPlayerModel( name ) ) {
			UE_AttachPlayerSkin( &mesh, surfs, numSurfs );
			if ( mesh.numParts < 1 ) {
				UE_AttachWeaponImage( &mesh, surfs, numSurfs );
			}
		} else {
			UE_AttachWeaponImage( &mesh, surfs, numSurfs );
			UE_AttachSurfaceParts( &mesh, surfs, numSurfs );
			/* telep.md3 has no surface shader. The spawn column is teleportEffect:
			   additive, scrolled, and faded by the entity color. */
			if ( Q_stristr( name, "models/misc/telep" ) && mesh.numParts < 1 && numSurfs > 0 ) {
				uePowerStage_t stage;
				int stages = UE_ParsePowerStages( "teleportEffect", &stage, 1 );
				if ( stages > 0 ) {
					UE_AddPowerPart( &mesh, &surfs[0], stage.flags, stage.image );
				}
			}
		}
		if ( mesh.numParts > 0 ) {
			int add = 0;
			int p;
			for ( p = 0; p < mesh.numParts; p++ ) {
				add += ( mesh.parts[p].additive & 1 ) ? 1 : 0;
			}
			ri.Printf( PRINT_ALL, "unreal spike: %s parts %d additive %d\n", name, mesh.numParts, add );
		}
		m->pose = pose;
		UE_StoreMesh( m, &mesh );
		ri.Printf( PRINT_ALL, "unreal spike: model %s (%d verts, %d frames, image %dx%d)\n",
			name, m->mesh.numVerts, frames, m->mesh.albedoW, m->mesh.albedoH );
	}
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
	int numModels;
	int i;
	int nInline;

	Q_strncpyz( ue_mapName, name ? name : "", sizeof( ue_mapName ) );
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
	ue_entParse = ue_ents;
	worldModel = UE_Add( "*0" );
	if ( !worldModel ) {
		UE_FreeMesh( &world );
		UE_FreeMesh( &door );
		ri.FS_FreeFile( buf );
		ri.Error( ERR_DROP, "unreal spike: model table full" );
	}
	UE_StoreMesh( worldModel, &world );
	/* LoadBspMeshes keeps a single leaf for the text report. A double door
	   is two models, and the picture drops a leaf it never stored. */
	UE_FreeMesh( &door );
	numModels = 0;
	err[0] = '\0';
	if ( !UE_CountBspModels( (const unsigned char *)buf, len, &numModels, err, sizeof( err ) ) ) {
		ri.FS_FreeFile( buf );
		ri.Error( ERR_DROP, "unreal spike: %s", err[0] ? err : "BSP model count failed" );
	}
	nInline = 0;
	for ( i = 1; i < numModels; i++ ) {
		ueMesh_t inlineMesh;
		memset( &inlineMesh, 0, sizeof( inlineMesh ) );
		err[0] = '\0';
		if ( !UE_LoadBspModel( (const unsigned char *)buf, len, i, &inlineMesh, NULL, 0, NULL, err, sizeof( err ) ) ) {
			ri.FS_FreeFile( buf );
			ri.Error( ERR_DROP, "unreal spike: %s", err[0] ? err : "inline model failed" );
		}
		if ( inlineMesh.numVerts <= 0 ) {
			UE_FreeMesh( &inlineMesh );
			continue;
		}
		doorModel = UE_Add( inlineMesh.name );
		if ( !doorModel ) {
			UE_FreeMesh( &inlineMesh );
			ri.FS_FreeFile( buf );
			ri.Error( ERR_DROP, "unreal spike: model table full" );
		}
		ri.Printf( PRINT_ALL, "unreal spike: %s door %s %d verts\n",
			name, inlineMesh.name, inlineMesh.numVerts );
		UE_StoreMesh( doorModel, &inlineMesh );
		nInline++;
	}
	ri.FS_FreeFile( buf );
	if ( nInline == 0 ) {
		ri.Printf( PRINT_ALL, "unreal spike: %s world %d verts, no inline door\n",
			name, worldModel->mesh.numVerts );
	} else {
		ri.Printf( PRINT_ALL, "unreal spike: %s world %d verts, %d inline doors\n",
			name, worldModel->mesh.numVerts, nInline );
	}
	UE_SendMap();
}

static const char *UE_ShaderName( qhandle_t h ) {
	if ( h <= 0 || h > ue_numShaders ) {
		return "";
	}
	return ue_shaders[h - 1].name;
}

static int UE_Has( const char *s, const char *part ) {
	return s && part && Q_stristr( s, part ) != NULL;
}

/* The weapon and the player are submitted again with this shader on top. */
static int UE_ShellKind( const char *shader ) {
	if ( UE_Has( shader, "invis" ) ) {
		return 3;
	}
	if ( UE_Has( shader, "battle" ) ) {
		return 2;
	}
	if ( UE_Has( shader, "regen" ) || UE_Has( shader, "quad" ) ) {
		return 1;
	}
	return 0;
}

static int UE_IsMarkShader( const char *name ) {
	const char *base;
	if ( !name || !name[0] ) {
		return 0;
	}
	if ( Q_stristr( name, "_mrk" ) ) {
		return 1;
	}
	base = strrchr( name, '/' );
	base = base ? base + 1 : name;
	/* markShadow is the soft blob under a player. Same darken blend as a bullet mark. */
	return !Q_stricmp( base, "bloodMark" ) || !Q_stricmp( base, "markShadow" );
}

static void UE_StoreMark( int shader, const polyVert_t *verts, int numVerts ) {
	vec3_t center;
	vec3_t normal;
	vec3_t edge;
	float radius;
	int i;
	int got;
	ueMark_t *mark;
	if ( !verts || numVerts < 3 || numVerts > 64 || ue_numMarks >= UE_SPIKE_MAX_FX ) {
		return;
	}
	VectorClear( center );
	for ( i = 0; i < numVerts; i++ ) {
		VectorAdd( center, verts[i].xyz, center );
	}
	VectorScale( center, 1.0f / (float)numVerts, center );
	got = 0;
	VectorClear( normal );
	for ( i = 0; i + 2 < numVerts; i++ ) {
		vec3_t a, b, c;
		float len;
		VectorSubtract( verts[i + 1].xyz, verts[i].xyz, a );
		VectorSubtract( verts[i + 2].xyz, verts[i].xyz, b );
		CrossProduct( a, b, c );
		len = VectorNormalize( c );
		if ( len > 0.001f ) {
			VectorScale( c, -1.0f, normal );
			got = 1;
			break;
		}
	}
	if ( !got ) {
		return;
	}
	radius = 0.0f;
	for ( i = 0; i < numVerts; i++ ) {
		float dist;
		VectorSubtract( verts[i].xyz, center, edge );
		dist = VectorLength( edge );
		if ( dist > radius ) {
			radius = dist;
		}
	}
	if ( radius < 0.5f ) {
		return;
	}
	mark = &ue_marks[ue_numMarks++];
	mark->shader = shader;
	VectorCopy( center, mark->origin );
	VectorAdd( center, normal, mark->end );
	mark->radius = radius;
	mark->rgba[0] = verts[0].modulate[0];
	mark->rgba[1] = verts[0].modulate[1];
	mark->rgba[2] = verts[0].modulate[2];
	mark->rgba[3] = verts[0].modulate[3];
}

static void UE_CaptureMark( qhandle_t hShader, int numVerts, const polyVert_t *verts, int num ) {
	int i;
	if ( !verts || numVerts < 3 || num < 1 ) {
		return;
	}
	if ( !UE_IsMarkShader( UE_ShaderName( hShader ) ) ) {
		return;
	}
	if ( num > UE_SPIKE_MAX_FX ) {
		num = UE_SPIKE_MAX_FX;
	}
	for ( i = 0; i < num; i++ ) {
		UE_StoreMark( (int)hShader, verts + i * numVerts, numVerts );
	}
}

static int UE_SpriteKind( const char *shader ) {
	if ( UE_Has( shader, "plasma" ) ) {
		return UE_FX_PLASMA;
	}
	if ( UE_Has( shader, "blood" ) ) {
		return UE_FX_BLOOD;
	}
	if ( UE_Has( shader, "smoke" ) ) {
		return UE_FX_SMOKE;
	}
	return UE_FX_SPRITE;
}

static void UE_PushFx( ueFrame_t *frame, int kind, const refEntity_t *ent ) {
	ueFx_t *fx;
	if ( !frame || !ent || kind <= 0 || frame->numFx >= UE_SPIKE_MAX_FX ) {
		return;
	}
	fx = &frame->fx[frame->numFx++];
	fx->kind = kind;
	fx->shader = (int)ent->customShader;
	fx->rgba[0] = ent->shaderRGBA[0];
	fx->rgba[1] = ent->shaderRGBA[1];
	fx->rgba[2] = ent->shaderRGBA[2];
	fx->rgba[3] = ent->shaderRGBA[3];
	fx->radius = ent->radius;
	fx->rotation = ent->rotation;
	VectorCopy( ent->origin, fx->origin );
	VectorCopy( ent->oldorigin, fx->end );
	if ( kind == UE_FX_RAIL && fx->radius <= 0.0f ) {
		/* r_railCoreWidth. The picture draws a camera-facing ribbon of this half-width. */
		fx->radius = 6.0f;
	}
	if ( kind == UE_FX_LIGHTNING && ent->frame > 0 ) {
		fx->radius = (float)ent->frame * 0.5f;
	}
}

static void UE_RenderScene( const refdef_t *fd ) {
	ueFrame_t frame;
	int i;
	int len = 0;
	unsigned char *pkt;
	char title[160];

	/* Status-bar heads and other 3D icons submit a second scene with
	   RDF_NOWORLDMODEL and a 30 degree fov. That camera is not the player. */
	if ( fd->rdflags & RDF_NOWORLDMODEL ) {
		return;
	}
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
	/* Beams first, so a long rail's rings cannot crowd them out. */

	for ( i = 0; i < ue_numScene; i++ ) {
		const refEntity_t *ent = &ue_scene[i];
		int kind = 0;
		if ( ent->reType == RT_RAIL_CORE ) {
			kind = UE_FX_RAIL;
		} else if ( ent->reType == RT_LIGHTNING || ent->reType == RT_BEAM ) {
			kind = UE_FX_LIGHTNING;
		}
		if ( kind ) {
			UE_PushFx( &frame, kind, ent );
		}
	}
	/* Marks before the spiral, so a long rail keeps its burn. */
	for ( i = 0; i < ue_numMarks && frame.numFx < UE_SPIKE_MAX_FX; i++ ) {
		ueFx_t *fx = &frame.fx[frame.numFx++];
		const ueMark_t *mark = &ue_marks[i];
		memset( fx, 0, sizeof( *fx ) );
		fx->kind = UE_FX_MARK;
		fx->shader = mark->shader;
		fx->rgba[0] = mark->rgba[0];
		fx->rgba[1] = mark->rgba[1];
		fx->rgba[2] = mark->rgba[2];
		fx->rgba[3] = mark->rgba[3];
		fx->radius = mark->radius;
		/* plasma_mrk blends vertex color. Rotation is otherwise unused on a mark. */
		if ( Q_stristr( UE_ShaderName( mark->shader ), "plasma_mrk" ) ) {
			fx->rotation = 1.0f;
		}
		VectorCopy( mark->origin, fx->origin );
		VectorCopy( mark->end, fx->end );
	}
	for ( i = 0; i < ue_numScene; i++ ) {
		const refEntity_t *ent = &ue_scene[i];
		if ( ent->reType != RT_SPRITE && ent->reType != RT_RAIL_RINGS ) {
			continue;
		}
		{
			int before = frame.numFx;
			const char *spriteShader = UE_ShaderName( ent->customShader );
			UE_PushFx( &frame, UE_SpriteKind( spriteShader ), ent );
			/* railDisc spins the ring. The sprite's own rotation is 0. */
			if ( frame.numFx > before && UE_Has( spriteShader, "railDisc" ) ) {
				frame.fx[frame.numFx - 1].rotation = -30.0f * ( fd->time / 1000.0f );
			}
			/* rocketExplosion crossfades eight additive frames. GL_ONE
			   ignores the sprite alpha, and the wave is the fade. */
			if ( frame.numFx > before && UE_Has( spriteShader, "rocketExplosion" )
				&& ent->customShader >= 1 && ent->customShader <= ue_numShaders ) {
				ueFx_t *fx = &frame.fx[frame.numFx - 1];
				ueShader_t *sh = &ue_shaders[ent->customShader - 1];
				double age;
				double pos;
				int index;
				UE_EnsureImage( (int)ent->customShader );
				if ( sh->animFrames >= 2 && sh->animSpeed > 0.0f ) {
					age = fd->time / 1000.0 - ent->shaderTime;
					if ( age < 0.0 ) {
						age = 0.0;
					}
					pos = age * sh->animSpeed;
					index = (int)pos;
					if ( index >= sh->animFrames ) {
						index = sh->animFrames - 1;
						pos = index + 0.999;
					}
					if ( index < 0 ) {
						index = 0;
					}
					fx->anim = (float)( index + 1 ) + (float)( pos - index );
					fx->rgba[0] = 255;
					fx->rgba[1] = 255;
					fx->rgba[2] = 255;
					fx->rgba[3] = 255;
				}
			}
		}
	}
	for ( i = 0; i < ue_numScene && frame.numEnts < UE_SPIKE_MAX_ENTS; i++ ) {
		const refEntity_t *ent = &ue_scene[i];
		ueStoredModel_t *model;
		ueDrawEnt_t *dst;
		int a;
		if ( ent->reType != RT_MODEL ) {
			continue;
		}
		/* First-person bodies used to be dropped. The picture hides them
		   and keeps the shadow, so the player still darkens the floor. */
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
		dst->shader = (int)ent->customShader;
		dst->skin = UE_SkinKindOf( (int)ent->customSkin );
		dst->shell = UE_ShellKind( UE_ShaderName( ent->customShader ) );
		/* A one-frame hit model plays its blend animMap in frame and backlerp.
		   1000 + index is the row. oldframe is the row count. A posed model keeps its frames. */
		if ( dst->shell == 0 && ent->customShader >= 1 && model->mesh.animFrames <= 1 ) {
			ueShader_t *sh = &ue_shaders[ent->customShader - 1];
			double age;
			double pos;
			int index;
			UE_EnsureImage( (int)ent->customShader );
			if ( sh->animFrames >= 2 && sh->animSpeed > 0.0f ) {
				age = fd->time / 1000.0 - ent->shaderTime;
				if ( age < 0.0 ) {
					age = 0.0;
				}
				pos = age * sh->animSpeed;
				index = (int)pos;
				while ( index >= sh->animFrames ) {
					index -= sh->animFrames;
				}
				dst->frame = 1000 + index;
				dst->oldframe = sh->animFrames;
				dst->backlerp = (float)( pos - (int)pos );
			}
		}
		/* The column is one frame. The fade lives in shaderRGBA, which this
		   packet does not carry, so the picture reads it from backlerp. */
		if ( Q_stristr( model->name, "models/misc/telep" ) ) {
			dst->backlerp = ent->shaderRGBA[0] * ( 1.0f / 255.0f );
		}
	}
	for ( i = 0; i < frame.numEnts; i++ ) {
		UE_EnsureImage( frame.ents[i].shader );
	}
	for ( i = 0; i < frame.numFx; i++ ) {
		UE_EnsureImage( frame.fx[i].shader );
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
	if ( frame.numFx > 0 ) {
		static int loggedFx;
		if ( !loggedFx ) {
			loggedFx = 1;
			ri.Printf( PRINT_ALL, "unreal spike: fx %d kind %d\n", frame.numFx, frame.fx[0].kind );
		}
	}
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

static void UE_QuitIfPictureClosed( void ) {
#ifdef _WIN32
	DWORD code;
	if ( ue_pictureQuit || !ue_pictureProcess ) {
		return;
	}
	if ( !GetExitCodeProcess( ue_pictureProcess, &code ) || code == STILL_ACTIVE ) {
		return;
	}
	/* The Unreal window is the one the player closes. The SDL window is
	   hidden, so this process would keep running after the picture is gone.
	   quit removes the pid file. Killing the process here would not. */
	ue_pictureQuit = 1;
	ri.Printf( PRINT_ALL, "unreal picture closed\n" );
	ri.Cmd_ExecuteText( EXEC_APPEND, "quit\n" );
#else
	(void)0;
#endif
}

static void UE_BeginFrame( stereoFrame_t stereoFrame ) {
	(void)stereoFrame;
#ifdef _WIN32
	UE_QuitIfPictureClosed();
	UE_ReadInput();
	UE_TryConnect();
#endif
	ue_numQuads = 0;
	ue_rgba[0] = ue_rgba[1] = ue_rgba[2] = ue_rgba[3] = 1.0f;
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
	UE_SendQuads();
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
	re.RegisterSkin = UE_RegisterSkin;
	re.RegisterShader = UE_RegisterShader;
	re.RegisterShaderNoMip = UE_RegisterShader;
	re.LoadWorld = UE_LoadWorld;
	re.SetWorldVisData = UE_NoVis;
	re.EndRegistration = UE_NoEndRegistration;
	re.BeginFrame = UE_BeginFrame;
	re.EndFrame = UE_EndFrame;
	re.MarkFragments = UE_MarkFragments;
	re.LerpTag = UE_LerpTag;
	re.ModelBounds = UE_ModelBounds;
	re.ClearScene = UE_ClearScene;
	re.AddRefEntityToScene = UE_AddEntity;
	re.AddPolyToScene = UE_NoPoly;
	re.LightForPoint = UE_LightForPoint;
	re.AddLightToScene = UE_AddLight;
	re.AddAdditiveLightToScene = UE_AddLight;
	re.RenderScene = UE_RenderScene;
	re.SetColor = UE_SetColor;
	re.DrawStretchPic = UE_Pic;
	re.DrawStretchRaw = UE_Raw;
	re.UploadCinematic = UE_Cinematic;
	re.RegisterFont = UE_NoFont;
	re.RemapShader = UE_NoRemap;
	re.GetEntityToken = UE_GetEntityToken;
	re.inPVS = UE_InPVS;
	re.TakeVideoFrame = UE_NoVideo;
	return &re;
}
