/*
===========================================================================
Phase 0 spike protocol between renderer_unreal and the picture process.

Little-endian. Each datagram is:
  uint32 byteCount   // bytes that follow
  uint32 type
  payload

The picture process listens on 127.0.0.1:UE_SPIKE_PORT.
ioquake3 sends hello, mesh, and frame. The picture sends input back
on the same connection. ioquake3 launches the picture and hides its
own SDL window, so the Unreal window is the one the player uses.
===========================================================================
*/
#ifndef UE_PROTO_H
#define UE_PROTO_H

#define UE_SPIKE_PORT		27971
#define UE_SPIKE_VERSION	1
#define UE_SPIKE_SCALE		2.54f
#define UE_SPIKE_MAX_ENTS	128
#define UE_SPIKE_MAX_LIGHTS	32

#define UE_MSG_HELLO	1
#define UE_MSG_MESH	2
#define UE_MSG_FRAME	3
#define UE_MSG_INPUT	4	/* picture -> renderer */

#define UE_INPUT_KEY	1	/* u16 key, u8 down */
#define UE_INPUT_MOUSE	2	/* i16 dx, i16 dy */
#define UE_INPUT_CHAR	3	/* u16 code */

#define UE_NAME_MAX	64

typedef struct ueVertex_s {
	float	xyz[3];
	float	st[2];
	float	normal[3];
} ueVertex_t;

typedef struct ueMesh_s {
	char		name[UE_NAME_MAX];
	int		numVerts;
	int		numIndices;
	ueVertex_t	*verts;
	unsigned	*indices;
	float		mins[3];
	float		maxs[3];
} ueMesh_t;

typedef struct ueDrawEnt_s {
	char	name[UE_NAME_MAX];
	float	origin[3];
	float	axis[9];		/* axis[0]=forward, axis[1]=left, axis[2]=up */
	int	frame;
	int	oldframe;
	float	backlerp;
	int	renderfx;
	int	reType;
} ueDrawEnt_t;

typedef struct ueLightMsg_s {
	float	origin[3];
	float	radius;
	float	color[3];
} ueLightMsg_t;

typedef struct ueFrame_s {
	float		origin[3];
	float		axis[9];
	float		fov_x;
	float		fov_y;
	int		time;
	int		rdflags;
	int		numEnts;
	ueDrawEnt_t	ents[UE_SPIKE_MAX_ENTS];
	int		numLights;
	ueLightMsg_t	lights[UE_SPIKE_MAX_LIGHTS];
} ueFrame_t;

/* Returned buffers are malloc'd. Caller frees them. */
unsigned char *UE_PackHello( int *outLen );
unsigned char *UE_PackMesh( const ueMesh_t *mesh, int *outLen );
unsigned char *UE_PackFrame( const ueFrame_t *frame, int *outLen );

void UE_FreeMesh( ueMesh_t *mesh );

#endif
