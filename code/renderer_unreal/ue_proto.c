#include "ue_proto.h"

#include <stdlib.h>
#include <string.h>

static unsigned char *UE_Alloc( int n ) {
	unsigned char *p = (unsigned char *)malloc( (size_t)n );
	return p;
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

static int UE_NameLen( const char *name ) {
	int n = (int)strlen( name );
	if ( n > UE_NAME_MAX ) {
		n = UE_NAME_MAX;
	}
	return n;
}

static unsigned char *UE_Finish( unsigned char *payload, int payloadLen, int *outLen ) {
	unsigned char *pkt = UE_Alloc( payloadLen + 4 );
	if ( !pkt ) {
		free( payload );
		return NULL;
	}
	UE_PutU32( pkt, (unsigned)payloadLen );
	memcpy( pkt + 4, payload, (size_t)payloadLen );
	free( payload );
	*outLen = payloadLen + 4;
	return pkt;
}

unsigned char *UE_PackHello( int *outLen ) {
	unsigned char *p = UE_Alloc( 12 );
	if ( !p ) {
		return NULL;
	}
	UE_PutU32( p, UE_MSG_HELLO );
	UE_PutU32( p + 4, UE_SPIKE_VERSION );
	UE_PutF32( p + 8, UE_SPIKE_SCALE );
	return UE_Finish( p, 12, outLen );
}

unsigned char *UE_PackMap( const char *name, int *outLen ) {
	int nameLen = 0;
	int payloadLen;
	unsigned char *p;
	if ( name ) {
		nameLen = (int)strlen( name );
	}
	if ( nameLen > UE_NAME_MAX ) {
		nameLen = UE_NAME_MAX;
	}
	payloadLen = 4 + 2 + nameLen;
	p = UE_Alloc( payloadLen );
	if ( !p ) {
		return NULL;
	}
	UE_PutU32( p, UE_MSG_MAP );
	UE_PutU16( p + 4, (unsigned)nameLen );
	if ( nameLen > 0 ) {
		memcpy( p + 6, name, (size_t)nameLen );
	}
	return UE_Finish( p, payloadLen, outLen );
}

static int UE_PartTexBytes( const ueMeshPart_t *part ) {
	if ( !part->rgba || part->texW < 1 || part->texH < 1 || part->texW > 2048 || part->texH > 2048 ) {
		return 0;
	}
	return part->texW * part->texH * 4;
}

static int UE_PartBytes( const ueMesh_t *mesh ) {
	int i;
	int n;
	if ( mesh->numParts < 1 ) {
		return 0;
	}
	n = 4;
	for ( i = 0; i < mesh->numParts && i < UE_MAX_PARTS; i++ ) {
		n += 16 + UE_PartTexBytes( &mesh->parts[i] );
	}
	return n;
}

unsigned char *UE_PackMesh( const ueMesh_t *mesh, int *outLen ) {
	int nameLen = UE_NameLen( mesh->name );
	int vertBytes = mesh->numVerts * (int)sizeof( ueVertex_t );
	int indexBytes = mesh->numIndices * (int)sizeof( unsigned );
	int extra = 0;
	int albedoBytes = 0;
	int partBytes = 0;
	int tail = 0;
	int payloadLen;
	unsigned char *p;
	unsigned char *w;
	int i;
	int f;

	if ( mesh->animFrames > 1 && mesh->animXyz && mesh->animNrm && mesh->numVerts > 0 && mesh->animFrames <= 1024 ) {
		extra = mesh->animFrames - 1;
	}
	if ( mesh->albedo && mesh->albedoW > 0 && mesh->albedoH > 0 && mesh->albedoW <= 2048 && mesh->albedoH <= 2048 ) {
		albedoBytes = mesh->albedoW * mesh->albedoH * 4;
	}
	partBytes = UE_PartBytes( mesh );
	if ( extra > 0 || albedoBytes > 0 || partBytes > 0 ) {
		long long bytes = 4LL + (long long)extra * (long long)mesh->numVerts * 24LL + 4LL + (long long)albedoBytes + (long long)partBytes;
		if ( bytes > 32LL * 1024LL * 1024LL ) {
			extra = 0;
			albedoBytes = 0;
			partBytes = 0;
		} else {
			tail = (int)bytes;
		}
	}
	payloadLen = 4 + 2 + nameLen + 12 + vertBytes + indexBytes + tail;
	p = UE_Alloc( payloadLen );

	if ( !p ) {
		return NULL;
	}
	w = p;
	UE_PutU32( w, UE_MSG_MESH );
	w += 4;
	UE_PutU16( w, (unsigned)nameLen );
	w += 2;
	memcpy( w, mesh->name, (size_t)nameLen );
	w += nameLen;
	UE_PutU32( w, (unsigned)mesh->numVerts );
	w += 4;
	UE_PutU32( w, (unsigned)mesh->numIndices );
	w += 4;
	UE_PutU32( w, 1 );
	w += 4;
	for ( i = 0; i < mesh->numVerts; i++ ) {
		UE_PutF32( w + 0, mesh->verts[i].xyz[0] );
		UE_PutF32( w + 4, mesh->verts[i].xyz[1] );
		UE_PutF32( w + 8, mesh->verts[i].xyz[2] );
		UE_PutF32( w + 12, mesh->verts[i].st[0] );
		UE_PutF32( w + 16, mesh->verts[i].st[1] );
		UE_PutF32( w + 20, mesh->verts[i].normal[0] );
		UE_PutF32( w + 24, mesh->verts[i].normal[1] );
		UE_PutF32( w + 28, mesh->verts[i].normal[2] );
		w += 32;
	}
	for ( i = 0; i < mesh->numIndices; i++ ) {
		UE_PutU32( w, mesh->indices[i] );
		w += 4;
	}
	if ( tail > 0 ) {
		UE_PutU32( w, (unsigned)extra );
		w += 4;
		for ( f = 1; f <= extra; f++ ) {
			const float *xyz = mesh->animXyz + ( f * mesh->numVerts * 3 );
			const float *nrm = mesh->animNrm + ( f * mesh->numVerts * 3 );
			for ( i = 0; i < mesh->numVerts; i++ ) {
				UE_PutF32( w + 0, xyz[i * 3 + 0] );
				UE_PutF32( w + 4, xyz[i * 3 + 1] );
				UE_PutF32( w + 8, xyz[i * 3 + 2] );
				UE_PutF32( w + 12, nrm[i * 3 + 0] );
				UE_PutF32( w + 16, nrm[i * 3 + 1] );
				UE_PutF32( w + 20, nrm[i * 3 + 2] );
				w += 24;
			}
		}
		UE_PutU16( w, albedoBytes > 0 ? (unsigned)mesh->albedoW : 0 );
		UE_PutU16( w + 2, albedoBytes > 0 ? (unsigned)mesh->albedoH : 0 );
		w += 4;
		if ( albedoBytes > 0 ) {
			memcpy( w, mesh->albedo, (size_t)albedoBytes );
			w += albedoBytes;
		}
		if ( partBytes > 0 ) {
			int count = mesh->numParts;
			if ( count > UE_MAX_PARTS ) {
				count = UE_MAX_PARTS;
			}
			UE_PutU16( w, (unsigned)count );
			UE_PutU16( w + 2, 0 );
			w += 4;
			for ( i = 0; i < count; i++ ) {
				const ueMeshPart_t *part = &mesh->parts[i];
				int texBytes = UE_PartTexBytes( part );
				UE_PutU32( w, (unsigned)part->firstIndex );
				w += 4;
				UE_PutU32( w, (unsigned)part->numIndices );
				w += 4;
				/* Bit 0 is the additive blend. Pickup stages keep the rest. */
				UE_PutU32( w, (unsigned)part->additive );
				w += 4;
				UE_PutU16( w, texBytes > 0 ? (unsigned)part->texW : 0 );
				UE_PutU16( w + 2, texBytes > 0 ? (unsigned)part->texH : 0 );
				w += 4;
				if ( texBytes > 0 ) {
					memcpy( w, part->rgba, (size_t)texBytes );
					w += texBytes;
				}
			}
		}
	}
	return UE_Finish( p, payloadLen, outLen );
}

unsigned char *UE_PackFrame( const ueFrame_t *frame, int *outLen ) {
	int payloadLen = 4 + ( 3 + 9 + 2 ) * 4 + 8 + 2;
	int e, L;
	unsigned char *p;
	unsigned char *w;

	for ( e = 0; e < frame->numEnts; e++ ) {
		payloadLen += 2 + UE_NameLen( frame->ents[e].name );
		payloadLen += ( 3 + 9 ) * 4 + 8 + 4 + 12;
	}
	payloadLen += 2;
	payloadLen += frame->numLights * ( 3 + 1 + 3 ) * 4;
	payloadLen += 2;
	payloadLen += frame->numFx * 40;

	p = UE_Alloc( payloadLen );
	if ( !p ) {
		return NULL;
	}
	w = p;
	UE_PutU32( w, UE_MSG_FRAME );
	w += 4;
	for ( e = 0; e < 3; e++ ) {
		UE_PutF32( w, frame->origin[e] );
		w += 4;
	}
	for ( e = 0; e < 9; e++ ) {
		UE_PutF32( w, frame->axis[e] );
		w += 4;
	}
	UE_PutF32( w, frame->fov_x );
	w += 4;
	UE_PutF32( w, frame->fov_y );
	w += 4;
	UE_PutU32( w, (unsigned)frame->time );
	w += 4;
	UE_PutU32( w, (unsigned)frame->rdflags );
	w += 4;
	UE_PutU16( w, (unsigned)frame->numEnts );
	w += 2;
	for ( e = 0; e < frame->numEnts; e++ ) {
		const ueDrawEnt_t *ent = &frame->ents[e];
		int nameLen = UE_NameLen( ent->name );
		UE_PutU16( w, (unsigned)nameLen );
		w += 2;
		memcpy( w, ent->name, (size_t)nameLen );
		w += nameLen;
		for ( L = 0; L < 3; L++ ) {
			UE_PutF32( w, ent->origin[L] );
			w += 4;
		}
		for ( L = 0; L < 9; L++ ) {
			UE_PutF32( w, ent->axis[L] );
			w += 4;
		}
		UE_PutU32( w, (unsigned)ent->frame );
		w += 4;
		UE_PutU32( w, (unsigned)ent->oldframe );
		w += 4;
		UE_PutF32( w, ent->backlerp );
		w += 4;
		UE_PutU32( w, (unsigned)ent->renderfx );
		w += 4;
		UE_PutU32( w, (unsigned)ent->reType );
		w += 4;
		UE_PutU32( w, (unsigned)ent->shader );
		w += 4;
	}
	UE_PutU16( w, (unsigned)frame->numLights );
	w += 2;
	for ( L = 0; L < frame->numLights; L++ ) {
		int k;
		for ( k = 0; k < 3; k++ ) {
			UE_PutF32( w, frame->lights[L].origin[k] );
			w += 4;
		}
		UE_PutF32( w, frame->lights[L].radius );
		w += 4;
		for ( k = 0; k < 3; k++ ) {
			UE_PutF32( w, frame->lights[L].color[k] );
			w += 4;
		}
	}
	UE_PutU16( w, (unsigned)frame->numFx );
	w += 2;
	for ( e = 0; e < frame->numFx; e++ ) {
		const ueFx_t *fx = &frame->fx[e];
		int k;
		UE_PutU16( w, (unsigned)fx->kind );
		w += 2;
		UE_PutU16( w, (unsigned)fx->shader );
		w += 2;
		w[0] = fx->rgba[0];
		w[1] = fx->rgba[1];
		w[2] = fx->rgba[2];
		w[3] = fx->rgba[3];
		w += 4;
		UE_PutF32( w, fx->radius );
		w += 4;
		UE_PutF32( w, fx->rotation );
		w += 4;
		for ( k = 0; k < 3; k++ ) {
			UE_PutF32( w, fx->origin[k] );
			w += 4;
		}
		for ( k = 0; k < 3; k++ ) {
			UE_PutF32( w, fx->end[k] );
			w += 4;
		}
	}
	return UE_Finish( p, payloadLen, outLen );
}

void UE_FreeMesh( ueMesh_t *mesh ) {
	int i;
	free( mesh->verts );
	free( mesh->indices );
	free( mesh->animXyz );
	free( mesh->animNrm );
	free( mesh->albedo );
	free( mesh->lightSt );
	free( mesh->lightPage );
	free( mesh->color );
	for ( i = 0; i < mesh->numParts && i < UE_MAX_PARTS; i++ ) {
		free( mesh->parts[i].rgba );
		mesh->parts[i].rgba = NULL;
	}
	mesh->verts = NULL;
	mesh->indices = NULL;
	mesh->animXyz = NULL;
	mesh->animNrm = NULL;
	mesh->albedo = NULL;
	mesh->lightSt = NULL;
	mesh->lightPage = NULL;
	mesh->color = NULL;
	mesh->numVerts = 0;
	mesh->numIndices = 0;
	mesh->animFrames = 0;
	mesh->albedoW = 0;
	mesh->albedoH = 0;
	mesh->numParts = 0;
}
