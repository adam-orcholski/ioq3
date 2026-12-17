#pragma once

#include "CoreMinimal.h"
#include "Components/PointLightComponent.h"
#include "Engine/Texture2D.h"
#include "GameFramework/Actor.h"
#include "InputCoreTypes.h"
#include "SpikeReceiver.generated.h"

class AHUD;
class UCameraComponent;
class ULevelStreamingDynamic;
class UMaterialInterface;
class UNiagaraComponent;
class UNiagaraSystem;
class UDecalComponent;
class UPrimitiveComponent;
class UProceduralMeshComponent;
class USkeletalMesh;
class UStaticMesh;

/**
 * Picture process for the phase 0 spike.
 * Speaks the same little-endian packets as code/renderer_unreal/ue_proto.c.
 * Quake units become centimeters at 2.54, with Y flipped so the left-handed
 * Unreal basis matches the right-handed Quake basis.
 */
UCLASS()
class IOQ3SPIKE_API ASpikeReceiver : public AActor
{
	GENERATED_BODY()

public:
	ASpikeReceiver();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;

	/* 2D stretch pics for this frame. CanvasW and CanvasH are the real view size. */
	void DrawQuads(AHUD* Hud, float CanvasW, float CanvasH) const;

private:
	struct FMeshCopy
	{
		UProceduralMeshComponent* Component = nullptr;
		int32 Frame = -1;
		int32 OldFrame = -1;
		float Lerp = -1.f;
		/* The shell puff is baked into a one-frame copy. A later base draw rebuilds it. */
		bool bPushed = false;
	};

	/* Quad, battle suit, or invis drawn on top of a view weapon. */
	struct FViewShell
	{
		UProceduralMeshComponent* Component = nullptr;
		int32 Frame = -1;
		int32 OldFrame = -1;
		float Lerp = -1.f;
		bool bPushed = false;
	};

	/* One MD3 surface, or one pickup shader stage. Bit 0 of the part flags
	   is the rocket flame. Pickup stages also carry a full-bright bit. */
	struct FMeshPart
	{
		int32 FirstIndex = 0;
		int32 NumIndices = 0;
		bool bAdditive = false;
		bool bUnlit = false;
		bool bEnv = false;
		bool bAlpha = false;
		float ScrollS = 0.f;
		float ScrollT = 0.f;
		float Rotate = 0.f;
		float UvScale = 1.f;
		TArray<uint8> Rgba;
		int32 TexW = 0;
		int32 TexH = 0;
		TArray<uint8> RedRgba;
		int32 RedW = 0;
		int32 RedH = 0;
		TArray<uint8> BlueRgba;
		int32 BlueW = 0;
		int32 BlueH = 0;
		UMaterialInterface* Material = nullptr;
		UMaterialInterface* ViewMaterial = nullptr;
		UMaterialInterface* RedMaterial = nullptr;
		UMaterialInterface* BlueMaterial = nullptr;
		/* Original vertex index for each vertex in this section. */
		TArray<int32> SourceVerts;
	};

	struct FSpikeMesh
	{
		FString Name;
		TArray<FVector> Vertices;
		TArray<int32> Indices;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FLinearColor> Colors;
		TArray<FVector> FramePos;
		TArray<FVector> FrameNrm;
		TArray<uint8> Albedo;
		TArray<FMeshPart> Parts;
		int32 NumAnimFrames = 1;
		int32 AlbedoW = 0;
		int32 AlbedoH = 0;
		UMaterialInterface* SkinMaterial = nullptr;
		UMaterialInterface* ViewSkinMaterial = nullptr;
		UMaterialInterface* AddMaterial = nullptr;
		int32 WorldFrame = -1;
		int32 WorldOld = -1;
		float WorldLerp = -1.f;
		int32 ViewFrame = -1;
		int32 ViewOld = -1;
		float ViewLerp = -1.f;
		UProceduralMeshComponent* Component = nullptr;
		UProceduralMeshComponent* ViewComponent = nullptr;
		TArray<FViewShell> ViewShells;
		/* Extra world copies. Slot 0 is Component. Each bot and effect gets one. */
		TArray<FMeshCopy> Copies;
		/* Remake stand-in. Resolved once from /Game/Remake/Models. */
		bool bRemakeResolved = false;
		bool bRemakeHide = false;
		UStaticMesh* RemakeStatic = nullptr;
		USkeletalMesh* RemakeSkel = nullptr;
		TArray<UPrimitiveComponent*> RemakeWorld;
		UPrimitiveComponent* RemakeView = nullptr;
	};

	struct FSpikeEnt
	{
		FString Name;
		FVector Origin = FVector::ZeroVector;
		float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
		int32 Frame = 0;
		int32 OldFrame = 0;
		float Backlerp = 0.f;
		int32 RenderFx = 0;
		int32 Shader = 0;
		/* 0 default, 1 red, 2 blue. */
		int32 Skin = 0;
		/* 0 model, 1 quad or regen, 2 battle suit, 3 invisibility. */
		int32 Shell = 0;
	};

	struct FWatchKey
	{
		FKey Key;
		int32 Quake = 0;
		int32 Char = 0;
		/* Numpad digits keep their glyph when Shift is held. */
		bool bRaw = false;
		bool bDown = false;
	};

	struct FSpikeLight
	{
		FVector Origin = FVector::ZeroVector;
		float Radius = 0.f;
		FLinearColor Color = FLinearColor::White;
	};

	/* One fog brush. DepthCm is fogparms, in centimeters. */
	struct FFogVolume
	{
		FBox Box;
		FLinearColor Color = FLinearColor::White;
		float DepthCm = 4000.f;
	};

	struct FSpikeQuad
	{
		float X = 0.f;
		float Y = 0.f;
		float W = 0.f;
		float H = 0.f;
		float S1 = 0.f;
		float T1 = 0.f;
		float S2 = 1.f;
		float T2 = 1.f;
		FLinearColor Color = FLinearColor::White;
		int32 Handle = 0;
	};

	struct FSpikeFx
	{
		int32 Kind = 0;
		int32 Image = 0;
		FVector Origin = FVector::ZeroVector;
		FVector End = FVector::ZeroVector;
		float Radius = 0.f;
		float Rotation = 0.f;
		/* 0 shows the image whole. 1 or more is an additive animMap row. */
		float Anim = 0.f;
		FLinearColor Color = FLinearColor::White;
	};

	struct FFxSlot
	{
		UProceduralMeshComponent* Mesh = nullptr;
		UNiagaraComponent* Niagara = nullptr;
		UDecalComponent* Decal = nullptr;
		bool bOn = false;
	};

	bool Listen();
	void Poll();
	void Consume(const uint8* Data, int32 Len);
	void BuildMesh(FSpikeMesh& Mesh);
	void FillPartSections(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, bool bView);
	void EnsureViewComponent(FSpikeMesh& Mesh);
	UProceduralMeshComponent* EnsureWorldCopy(FSpikeMesh& Mesh, int32 Index);
	void PlaceWorldCopy(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, const FSpikeEnt& Ent, int32& CacheFrame, int32& CacheOld, float& CacheLerp);
	void PoseComponent(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, int32 Frame, int32 OldFrame, float Backlerp, int32& CacheFrame, int32& CacheOld, float& CacheLerp, float NormalPush);
	void ApplySurfaceMaterial(UProceduralMeshComponent* Comp, const FSpikeMesh& Mesh, UMaterialInterface* Override, bool bView);
	UMaterialInterface* ShellMaterial(int32 Handle, int32 Kind);
	void ShowShell(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, const FSpikeEnt& Ent, int32& CacheFrame, int32& CacheOld, float& CacheLerp, bool& bPushed, bool bView);
	/* One-frame hit models send 1000+row in Frame and the row count in OldFrame. */
	void ShowAnimCrossfade(UProceduralMeshComponent* Comp, const FSpikeMesh& Mesh, const FSpikeEnt& Ent);
	/* Additive sprite animMap. Anim is 1+row plus the blend toward the next row. */
	UMaterialInterface* SpriteAddFrame(UProceduralMeshComponent* Comp, const FSpikeFx& One);
	void RememberAtlas(int32 Handle, int32 W, int32 H, const uint8* Rgba);
	void ApplyFrame();
	void DressPorter(ULevel* Level);
	void ApplyFog();
	void ApplyLights();
	void ApplyFx();
	UMaterialInterface* AddMaterialFor(int32 Handle);
	UMaterialInterface* FxMaterialFor(int32 Handle, bool bBlend);
	/* Smoke is src-alpha. The shared blend material also darkens by vertex alpha. */
	UMaterialInterface* SmokeMaterialFor(int32 Handle);
	UMaterialInterface* MarkMaterialFor(int32 Handle, bool bEnergy);
	void ReadPictureMode();
	void ApplyRemakeRendering();
	FString PictureMapAsset(const FString& Stem) const;
	bool ApplyRemakeStandIn(FSpikeMesh& Mesh);
	UPrimitiveComponent* EnsureRemakePiece(TArray<UPrimitiveComponent*>& Slots, int32 Index, UStaticMesh* StaticMesh, USkeletalMesh* SkelMesh);
	void ShowPorterMap(const FString& BspName);
	void UpdatePorterLevel();
	void RevealPorter();
	void DrivePorterMovers();
	bool HasPorterMover(int32 Model) const;
	void AddFillLight(const FRotator& Rotation);
	void CaptureInput();
	void SendInput();
	void SendRaw(const uint8* Payload, int32 Len);
	void SendKey(int32 Key, bool bDown);
	void SendMouse(int32 DX, int32 DY);
	void SendChar(int32 Code);
	void InstallWatches();
	void AddWatch(const FKey& Key, int32 Quake, int32 Char, bool bRaw = false);
	void ResetKeys();
	static FVector ConvertPoint(float X, float Y, float Z, float Scale);
	static FVector ConvertDir(float X, float Y, float Z);
	FMatrix EntityMatrix(const FSpikeEnt& Ent) const;

	uint32 ReadU32(const uint8*& P, const uint8* End, bool& Ok) const;
	uint16 ReadU16(const uint8*& P, const uint8* End, bool& Ok) const;
	float ReadF32(const uint8*& P, const uint8* End, bool& Ok) const;

	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> WorldMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> DoorMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> PlayerMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> ViewWeaponMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> FxAddMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> FxBlendMaterial;

	UPROPERTY()
	TObjectPtr<UNiagaraSystem> SpriteNiagara;

	TArray<FSpikeMesh> Meshes;
	TArray<FSpikeEnt> Ents;
	TArray<FSpikeLight> Lights;
	TArray<FSpikeFx> Fx;
	TArray<FFxSlot> FxSlots;
	TArray<TObjectPtr<UMaterialInterface>> AddByImage;
	TArray<TObjectPtr<UMaterialInterface>> ShellByImage;
	TArray<TObjectPtr<UMaterialInterface>> FxAddByImage;
	TArray<TObjectPtr<UMaterialInterface>> FxBlendByImage;
	TArray<TObjectPtr<UMaterialInterface>> SmokeByImage;
	TArray<TObjectPtr<UMaterialInterface>> MarkByImage;

	UPROPERTY()
	TArray<TObjectPtr<UPointLightComponent>> LightPool;
	FVector CamOrigin = FVector::ZeroVector;
	FVector CamForward = FVector::ForwardVector;
	FVector CamUp = FVector::UpVector;
	float FovX = 90.f;
	float Scale = 2.54f;

	class FSocket* ListenSocket = nullptr;
	class FSocket* ClientSocket = nullptr;
	TArray<uint8> Inbox;
	bool bUnlitPicture = false;
	bool bLoggedFrame = false;
	FVector LoggedCamOrigin = FVector::ZeroVector;
	FVector LoggedDoorOrigin = FVector::ZeroVector;
	bool bLoggedDoor = false;
	bool bInputReady = false;
	bool bShiftDown = false;
	bool bCtrlDown = false;
	bool bAltDown = false;
	bool bCommandDown = false;
	bool bCapsOn = false;
	int32 MouseWarmup = 0;
	TArray<FWatchKey> WatchKeys;
	TArray<FSpikeQuad> Quads;
	float QuadVidW = 1280.f;
	float QuadVidH = 720.f;
	bool bLoggedQuads = false;
	bool bLoggedViewWeapon = false;
	bool bLoggedShell = false;
	bool bLoggedSarge = false;
	bool bLoggedLight = false;
	bool bLoggedCinematic = false;
	bool bLoggedFx = false;
	bool bLoggedNiagara = false;
	/* import draws /Game/Porter. remake draws /Game/Remake and never the imported shell. */
	bool bRemakePicture = false;
	bool bRemakeMapMissing = false;
	bool bPorterReady = false;
	/* The streamed level is loaded, but still hidden. Showing it before the
	   first Quake camera leaves the view inside the mesh. */
	bool bPorterLoaded = false;
	bool bHaveView = false;
	/* Colored world mesh. Stays off while a porter level is loading, so the
	   startup view is not the inside of that mesh. */
	bool bUseFallbackWorld = false;
	FString PorterMap;
	ULevelStreamingDynamic* PorterStream = nullptr;
	/* Imported inline leaves (modelN, modelN_blend). Hidden until a *N entity moves them. */
	struct FPorterMover
	{
		AActor* Actor = nullptr;
		int32 Model = 0;
		bool bShown = false;
	};
	TArray<FPorterMover> PorterMovers;
	TArray<FFogVolume> FogVolumes;
	bool bPorterDressed = false;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> FogMaterial;

	UPROPERTY()
	TArray<TObjectPtr<UTexture2D>> Images;

	/* Square animMap rows, kept so a rail ring or a rocket blast can crossfade. */
	TArray<TArray<uint8>> ImagePixels;
	TArray<int32> ImagePixelsW;
	TArray<int32> ImagePixelsH;
	struct FAnimCache
	{
		int32 Key = -1;
		UTexture2D* Tex = nullptr;
		UMaterialInterface* Mat = nullptr;
	};
	TMap<UProceduralMeshComponent*, FAnimCache> AnimCache;

	UPROPERTY()
	TArray<TObjectPtr<UTexture2D>> ModelTextures;

	UPROPERTY()
	TArray<TObjectPtr<UObject>> RemakeAssets;

	UPROPERTY()
	TArray<TObjectPtr<UPrimitiveComponent>> RemakeHeld;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> ModelMaterials;

	void DropClient();
};
