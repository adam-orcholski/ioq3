/*
===========================================================================
Phase 0 spike protocol between renderer_unreal and the picture process.

Little-endian. Each datagram is:
  uint32 byteCount   // bytes that follow
  uint32 type
  payload

The picture process listens on 127.0.0.1:UE_SPIKE_PORT.
ioquake3 sends hello, mesh, frame, image, and quads. The picture
sends input back on the same connection. ioquake3 launches the picture
and hides its own SDL window, so the Unreal window is the one the
player uses.

Image (5) is one RGBA picture: u32 handle, u16 width, u16 height, then
width*height*4 bytes, row 0 at the top. Quads (6) are the 2D draws for
that frame: u16 count, u16 vidWidth, u16 vidHeight, then count records
of eight floats (x, y, w, h, s1, t1, s2, t2), four color bytes, and a
u32 image handle. Coordinates are in the virtual window. t = 0 is the
top of the image, matching the 2D stretch pics. A RoQ frame uses the
same image packet with a handle at or above 3000, then a quad.

Map (7) is the BSP that was just loaded: u16 name length, then the name
bytes (maps/q3dm1.bsp). The picture uses it to open a porter level.

A mesh still stores one frame in the vertex block and writes numFrames 1.
When the model animates or has an albedo, a tail follows the indices:
u32 extraFrames, then that many frames of xyz and normal floats (same
layout as the vertex block, without st), then u16 width, u16 height, then
width*height*4 RGBA bytes. extraFrames is the count after frame 0. Width
0 means there is no albedo. When the model has more than one surface, a
part list follows that albedo: u16 count, u16 unused, then count records
of u32 firstIndex, u32 numIndices, u32 flags, u16 width, u16 height,
and that many RGBA bytes, then one mask byte. Bit 0 of the mask is a
red team image and bit 1 is a blue team image, each u16 width, u16
height, and RGBA, in that order. Bit 0 of flags is additive. Bit 1 is
full bright. Bit 2 samples a sphere map. Bit 3 is an alpha overlay.
Bits 4-7 are a UV scale, and 0 means 1. Bits 8-15 and 16-23 are signed
scroll speeds in tenths per second. Bits 24-31 are rotate degrees per
second divided by 2. Width 0 uses the mesh albedo. An older picture
stops after the indices.

Each draw entity ends with a u32 skin kind after the shader handle,
then a u32 powerup shell. Skin 0 is the default, 1 is red, 2 is blue.
Shell 0 is the model itself. 1 is the quad or regen shell, 2 is the
battle suit shell, and 3 is invisibility. A shell is a second draw of
the same model.

A frame may continue after the lights with u16 effect count, then that
many 40-byte records: u16 kind, u16 unused, four color bytes, f32 radius,
f32 rotation, origin xyz, end xyz. Kinds are rail core, lightning, plasma,
smoke, blood, shell, and sprite. An older picture stops after the lights.
===========================================================================
*/
#ifndef UE_PROTO_H
#define UE_PROTO_H

#define UE_SPIKE_PORT		27971
#define UE_SPIKE_VERSION	1
#define UE_SPIKE_SCALE		2.54f
#define UE_SPIKE_MAX_ENTS	512
#define UE_SPIKE_MAX_LIGHTS	32

#define UE_MSG_HELLO	1
#define UE_MSG_MESH	2
#define UE_MSG_FRAME	3
#define UE_MSG_INPUT	4	/* picture -> renderer */
#define UE_MSG_IMAGE	5	/* renderer -> picture */
#define UE_MSG_QUADS	6	/* renderer -> picture */
#define UE_MSG_MAP	7	/* renderer -> picture, bsp name */

#define UE_SPIKE_MAX_FX	160
#define UE_FX_RAIL	1
#define UE_FX_LIGHTNING	2
#define UE_FX_PLASMA	3
#define UE_FX_SMOKE	4
#define UE_FX_BLOOD	5
#define UE_FX_SHELL	6
#define UE_FX_SPRITE	7
#define UE_FX_MARK	8	/* wall mark. end is origin plus the unit outward normal */

#define UE_INPUT_KEY	1	/* u16 key, u8 down */
#define UE_INPUT_MOUSE	2	/* i16 dx, i16 dy */
#define UE_INPUT_CHAR	3	/* u16 code */

#define UE_NAME_MAX	64

typedef struct ueVertex_s {
	float	xyz[3];
	float	st[2];
	float	normal[3];
} ueVertex_t;

#define UE_MAX_PARTS	8

typedef struct ueMeshPart_s {
	int		firstIndex;
	int		numIndices;
	int		additive;	/* Bit 0 is blendfunc add. Higher bits are pickup stages. */
	int		texW;
	int		texH;
	unsigned char	*rgba;
	/* Team skins. Null when that .skin file has no line for the surface. */
	int		texWRed;
	int		texHRed;
	unsigned char	*rgbaRed;
	int		texWBlue;
	int		texHBlue;
	unsigned char	*rgbaBlue;
} ueMeshPart_t;

typedef struct ueMesh_s {
	char		name[UE_NAME_MAX];
	int		numVerts;
	int		numIndices;
	ueVertex_t	*verts;
	unsigned	*indices;
	float		mins[3];
	float		maxs[3];
	/* animFrames includes frame 0. 0 or 1 means the vertex block is enough.
	   animXyz and animNrm are animFrames * numVerts * 3, Quake units. */
	int		animFrames;
	float		*animXyz;
	float		*animNrm;
	int		albedoW;
	int		albedoH;
	unsigned char	*albedo;
	/* BSP lightmap chart, one entry per vertex. Not packed into the mesh
	   packet. Page < 0 means the surface has no lightmap. */
	float		*lightSt;
	int		*lightPage;
	/* BSP draw-vert color, 4 bytes per vertex. Not packed into the mesh
	   packet and not a field of ueVertex_t. A lightmap page below 0 is
	   shaded by this color. */
	unsigned char	*color;
	/* 0 keeps the single albedo. A projectile with a separate flame uses parts. */
	int		numParts;
	ueMeshPart_t	parts[UE_MAX_PARTS];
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
	int	shader;			/* customShader handle, 0 when the mesh texture is enough */
	int	skin;			/* 0 default, 1 red, 2 blue */
	int	shell;			/* 0 model, 1 quad/regen, 2 battle suit, 3 invis */
} ueDrawEnt_t;

typedef struct ueLightMsg_s {
	float	origin[3];
	float	radius;
	float	color[3];
} ueLightMsg_t;

typedef struct ueFx_s {
	int		kind;
	int		shader;
	unsigned char	rgba[4];
	float		radius;
	float		rotation;
	float		origin[3];
	float		end[3];
	/* 0 shows the image whole. 1 or more is an additive animMap:
	   frame = (int)anim - 1, and the fraction blends toward the next row.
	   The row past the last is black. */
	float		anim;
} ueFx_t;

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
	int		numFx;
	ueFx_t		fx[UE_SPIKE_MAX_FX];
} ueFrame_t;

/* Returned buffers are malloc'd. Caller frees them. */
unsigned char *UE_PackHello( int *outLen );
unsigned char *UE_PackMap( const char *name, int *outLen );
unsigned char *UE_PackMesh( const ueMesh_t *mesh, int *outLen );
unsigned char *UE_PackFrame( const ueFrame_t *frame, int *outLen );

void UE_FreeMesh( ueMesh_t *mesh );

#endif
