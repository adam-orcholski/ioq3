#include "SpikeReceiver.h"

#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMeshActor.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "GameFramework/HUD.h"
#include "Components/SkyLightComponent.h"
#include "Engine/LevelStreamingDynamic.h"
#include "GameFramework/InputSettings.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "Materials/Material.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Components/DecalComponent.h"
#include "StaticMeshResources.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"
#include "Misc/FileHelper.h"
#include "UnrealClient.h"
#include "HAL/IConsoleManager.h"

namespace
{
	constexpr int32 SpikePort = 27971;
	constexpr int32 RfThirdPerson = 0x0002;
	constexpr int32 RfFirstPerson = 0x0004;
	constexpr uint32 MsgHello = 1;
	constexpr uint32 MsgMesh = 2;
	constexpr uint32 MsgFrame = 3;
	constexpr uint32 MsgImage = 5;
	constexpr uint32 MsgQuads = 6;
	constexpr uint32 MsgMap = 7;
	constexpr int32 NameMax = 64;
	constexpr int32 FxRail = 1;
	constexpr int32 FxLightning = 2;
	constexpr int32 FxPlasma = 3;
	constexpr int32 FxSmoke = 4;
	constexpr int32 FxBlood = 5;
	constexpr int32 FxShell = 6;
	constexpr int32 FxSprite = 7;
	constexpr int32 FxMark = 8;

	UTexture2D* MakeRgbaTexture(UObject* Outer, int32 W, int32 H, const uint8* Rgba)
	{
		if (!Outer || !Rgba || W < 1 || H < 1)
		{
			return nullptr;
		}
		UTexture2D* Tex = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8);
		if (!Tex)
		{
			return nullptr;
		}
		Tex->SRGB = false;
		Tex->CompressionSettings = TC_VectorDisplacementmap;
		Tex->Filter = TF_Bilinear;
		Tex->AddressX = TA_Clamp;
		Tex->AddressY = TA_Clamp;
		Tex->NeverStream = true;
		FTexturePlatformData* Platform = Tex->GetPlatformData();
		if (!Platform || Platform->Mips.Num() < 1)
		{
			return nullptr;
		}
		uint8* Dst = static_cast<uint8*>(Platform->Mips[0].BulkData.Lock(LOCK_READ_WRITE));
		const int32 N = W * H;
		for (int32 i = 0; i < N; i++)
		{
			Dst[i * 4 + 0] = Rgba[i * 4 + 2];
			Dst[i * 4 + 1] = Rgba[i * 4 + 1];
			Dst[i * 4 + 2] = Rgba[i * 4 + 0];
			Dst[i * 4 + 3] = Rgba[i * 4 + 3];
		}
		Platform->Mips[0].BulkData.Unlock();
		Tex->UpdateResource();
		return Tex;
	}

	/* Saved under /Game/Spike by make_spike_materials.py. A cooked game cannot
	   build these graphs. Instances only swap the texture or the color. */
	UMaterialInterface* SpikeMat(const TCHAR* Path)
	{
		UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, Path);
		if (!Mat)
		{
			UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: material missing %s"), Path);
		}
		return Mat;
	}

	UMaterialInstanceDynamic* SpikeColor(UObject* Outer, const TCHAR* Path, const FLinearColor& Color)
	{
		UMaterialInterface* Base = SpikeMat(Path);
		if (!Base)
		{
			return nullptr;
		}
		UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, Outer);
		if (Mid)
		{
			Mid->SetVectorParameterValue(TEXT("Color"), Color);
		}
		return Mid;
	}

	UMaterialInstanceDynamic* SpikeTex(UObject* Outer, const TCHAR* Path, UTexture* Tex)
	{
		UMaterialInterface* Base = SpikeMat(Path);
		if (!Base || !Tex)
		{
			return nullptr;
		}
		UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, Outer);
		if (Mid)
		{
			Mid->SetTextureParameterValue(TEXT("Albedo"), Tex);
		}
		return Mid;
	}

	void SetPickup(UMaterialInstanceDynamic* Mid, bool bEnv, float ScrollS, float ScrollT, float Rotate, float Scale)
	{
		if (!Mid)
		{
			return;
		}
		Mid->SetScalarParameterValue(TEXT("UseEnv"), bEnv ? 1.f : 0.f);
		Mid->SetScalarParameterValue(TEXT("ScrollS"), ScrollS);
		Mid->SetScalarParameterValue(TEXT("ScrollT"), ScrollT);
		Mid->SetScalarParameterValue(TEXT("Rotate"), Rotate);
		Mid->SetScalarParameterValue(TEXT("ScaleS"), Scale);
		Mid->SetScalarParameterValue(TEXT("ScaleT"), Scale);
	}

	UTexture2D* MakeModelTexture(UObject* Outer, int32 W, int32 H, const uint8* Rgba)
	{
		UTexture2D* Tex = MakeRgbaTexture(Outer, W, H, Rgba);
		if (!Tex)
		{
			return nullptr;
		}
		Tex->SRGB = true;
		Tex->AddressX = TA_Wrap;
		Tex->AddressY = TA_Wrap;
		Tex->UpdateResource();
		return Tex;
	}

	/* Quake adds this JPEG in a gamma framebuffer. The picture adds linear
	   light. Decode gamma, then scale, so the soft star stays a star. A hard
	   power cuts the glow into the mesh's corners and bloom turns the core
	   into a ball. */
	void BakeQuakeAdd(TArray<uint8>& Rgba, int32 W, int32 H, float Exponent, float Scale)
	{
		if (W < 1 || H < 1)
		{
			return;
		}
		for (int32 i = 0; i < W * H; i++)
		{
			const int32 O = i * 4;
			for (int32 c = 0; c < 3; c++)
			{
				const float S = (float)Rgba[O + c] / 255.f;
				const float Linear = FMath::Pow(S, Exponent) * Scale;
				Rgba[O + c] = (uint8)FMath::Clamp(FMath::RoundToInt(Linear * 255.f), 0, 255);
			}
		}
	}

	void CameraBillboard(const FVector& Forward, float RollDeg, FVector& Right, FVector& Up)
	{
		FVector Face = Forward.GetSafeNormal();
		if (Face.IsNearlyZero())
		{
			Face = FVector::ForwardVector;
		}
		const FVector Ref = FMath::Abs(Face.Z) < 0.99f ? FVector::UpVector : FVector::ForwardVector;
		Right = FVector::CrossProduct(Ref, Face).GetSafeNormal();
		Up = FVector::CrossProduct(Face, Right).GetSafeNormal();
		const float Rad = FMath::DegreesToRadians(RollDeg);
		const float C = FMath::Cos(Rad);
		const float S = FMath::Sin(Rad);
		const FVector RolledRight = Right * C + Up * S;
		const FVector RolledUp = Up * C - Right * S;
		Right = RolledRight;
		Up = RolledUp;
	}

	bool IsSparkModel(const FString& Name)
	{
		return Name.Contains(TEXT("_flash")) || Name.Contains(TEXT("weaphits/"));
	}


	FLinearColor FxColor(int32 Kind, uint8 R, uint8 G, uint8 B, uint8 A)
	{
		if ((int32)R + (int32)G + (int32)B > 0 && A > 0)
		{
			return FLinearColor(R / 255.f, G / 255.f, B / 255.f, A / 255.f);
		}
		switch (Kind)
		{
		case FxRail: return FLinearColor(1.f, 0.15f, 0.1f, 1.f);
		case FxLightning: return FLinearColor(0.65f, 0.85f, 1.f, 1.f);
		case FxPlasma: return FLinearColor(0.35f, 0.55f, 1.f, 1.f);
		case FxSmoke: return FLinearColor(0.75f, 0.75f, 0.75f, 0.4f);
		case FxBlood: return FLinearColor(0.55f, 0.04f, 0.04f, 0.8f);
		case FxShell: return FLinearColor(0.72f, 0.62f, 0.42f, 1.f);
		default: return FLinearColor::White;
		}
	}

	float FxRadius(int32 Kind, float PacketRadius)
	{
		if (PacketRadius > 0.f)
		{
			return PacketRadius;
		}
		switch (Kind)
		{
		case FxRail: return 4.f;
		case FxLightning: return 8.f;
		case FxShell: return 2.f;
		case FxBlood: return 6.f;
		case FxPlasma: return 16.f;
		default: return 8.f;
		}
	}

	bool FxIsBeam(int32 Kind)
	{
		return Kind == FxRail || Kind == FxLightning;
	}

	bool FxUsesNiagara(int32 Kind)
	{
		/* The textured quad is the effect. The stock Niagara template is a
		   continuous fountain and does not match a Quake puff. */
		(void)Kind;
		return false;
	}

	void AddTube(TArray<FVector>& Verts, TArray<int32>& Indices, TArray<FLinearColor>& Colors, TArray<FVector2D>& UVs, const FVector& A, const FVector& B, float Radius, const FLinearColor& Color)
	{
		FVector Dir = B - A;
		if (Dir.SizeSquared() < 1.f)
		{
			Dir = FVector::ForwardVector;
		}
		else
		{
			Dir.Normalize();
		}
		FVector Side = FVector::CrossProduct(Dir, FVector::UpVector);
		if (Side.SizeSquared() < 0.01f)
		{
			Side = FVector::CrossProduct(Dir, FVector::ForwardVector);
		}
		Side.Normalize();
		const FVector Up = FVector::CrossProduct(Side, Dir).GetSafeNormal();
		const FVector Off[4] = { Side + Up, -Side + Up, -Side - Up, Side - Up };
		const int32 Base = Verts.Num();
		for (int32 End = 0; End < 2; End++)
		{
			const FVector At = End == 0 ? A : B;
			for (int32 Corner = 0; Corner < 4; Corner++)
			{
				Verts.Add(At + Off[Corner] * Radius);
				Colors.Add(Color);
				UVs.Add(FVector2D((float)Corner / 4.f, End == 0 ? 0.f : 1.f));
			}
		}
		for (int32 Corner = 0; Corner < 4; Corner++)
		{
			const int32 Next = (Corner + 1) % 4;
			Indices.Add(Base + Corner);
			Indices.Add(Base + 4 + Corner);
			Indices.Add(Base + Next);
			Indices.Add(Base + Next);
			Indices.Add(Base + 4 + Corner);
			Indices.Add(Base + 4 + Next);
		}
	}

	void UpdateRgbaTexture(UTexture2D* Tex, int32 W, int32 H, const uint8* Rgba)
	{
		if (!Tex || !Rgba || W < 1 || H < 1)
		{
			return;
		}
		FTexturePlatformData* Platform = Tex->GetPlatformData();
		if (!Platform || Platform->Mips.Num() < 1)
		{
			return;
		}
		uint8* Dst = static_cast<uint8*>(Platform->Mips[0].BulkData.Lock(LOCK_READ_WRITE));
		const int32 N = W * H;
		for (int32 i = 0; i < N; i++)
		{
			Dst[i * 4 + 0] = Rgba[i * 4 + 2];
			Dst[i * 4 + 1] = Rgba[i * 4 + 1];
			Dst[i * 4 + 2] = Rgba[i * 4 + 0];
			Dst[i * 4 + 3] = Rgba[i * 4 + 3];
		}
		Platform->Mips[0].BulkData.Unlock();
		Tex->UpdateResource();
	}

	/* Camera-facing rail core. Stock draws a ribbon of half-width 6, tiled
	   once per 256 units, scrolling toward the hit. The fade is already in RGB. */
	void AddRailRibbon(TArray<FVector>& Verts, TArray<int32>& Indices, TArray<FLinearColor>& Colors, TArray<FVector2D>& UVs, const FVector& Muzzle, const FVector& Impact, const FVector& Cam, float HalfWidth, const FLinearColor& Color, float Time)
	{
		const FVector Start = Impact;
		const FVector Finish = Muzzle;
		const float LenCm = FVector::Dist(Start, Finish);
		if (LenCm < 1.f || HalfWidth < 0.1f)
		{
			return;
		}
		FVector Side = FVector::CrossProduct((Start - Cam).GetSafeNormal(), (Finish - Cam).GetSafeNormal()).GetSafeNormal();
		if (Side.IsNearlyZero())
		{
			const FVector Dir = (Finish - Start).GetSafeNormal();
			Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
			if (Side.IsNearlyZero())
			{
				Side = FVector::RightVector;
			}
		}
		const float Tiles = (LenCm / 2.54f) / 256.f;
		const float Scroll = -Time;
		FLinearColor Dim = Color;
		Dim.R *= 0.25f;
		Dim.G *= 0.25f;
		Dim.B *= 0.25f;
		Dim.A = 1.f;
		FLinearColor Full = Color;
		Full.A = 1.f;
		const int32 Base = Verts.Num();
		Verts.Add(Start + Side * HalfWidth);
		Verts.Add(Start - Side * HalfWidth);
		Verts.Add(Finish + Side * HalfWidth);
		Verts.Add(Finish - Side * HalfWidth);
		Colors.Add(Dim);
		Colors.Add(Full);
		Colors.Add(Full);
		Colors.Add(Full);
		UVs.Add(FVector2D(Scroll, 0.f));
		UVs.Add(FVector2D(Scroll, 1.f));
		UVs.Add(FVector2D(Tiles + Scroll, 0.f));
		UVs.Add(FVector2D(Tiles + Scroll, 1.f));
		Indices.Add(Base + 0);
		Indices.Add(Base + 1);
		Indices.Add(Base + 2);
		Indices.Add(Base + 2);
		Indices.Add(Base + 1);
		Indices.Add(Base + 3);
	}
}

ASpikeReceiver::ASpikeReceiver()
{
	PrimaryActorTick.bCanEverTick = true;
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(Root);
	Camera->SetFieldOfView(90.f);
	Camera->bUsePawnControlRotation = false;
	bFindCameraComponentWhenViewTarget = true;
}

bool ASpikeReceiver::Listen()
{
	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!Sockets)
	{
		return false;
	}
	ListenSocket = Sockets->CreateSocket(NAME_Stream, TEXT("Ioq3Spike"), false);
	if (!ListenSocket)
	{
		return false;
	}
	ListenSocket->SetReuseAddr(true);
	ListenSocket->SetNonBlocking(true);
	TSharedRef<FInternetAddr> Addr = Sockets->CreateInternetAddr();
	bool bIpOk = false;
	Addr->SetIp(TEXT("127.0.0.1"), bIpOk);
	Addr->SetPort(SpikePort);
	if (!bIpOk || !ListenSocket->Bind(*Addr) || !ListenSocket->Listen(1))
	{
		UE_LOG(LogTemp, Error, TEXT("ioq3 spike: cannot listen on 127.0.0.1:%d"), SpikePort);
		Sockets->DestroySocket(ListenSocket);
		ListenSocket = nullptr;
		return false;
	}
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: listening on 127.0.0.1:%d"), SpikePort);
	return true;
}

void ASpikeReceiver::AddFillLight(const FRotator& Rotation)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	ADirectionalLight* Light = World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, Rotation);
	if (!Light)
	{
		return;
	}
	if (ULightComponent* Bulb = Light->GetLightComponent())
	{
		Bulb->SetMobility(EComponentMobility::Movable);
		Bulb->SetIntensity(30.f);
		Bulb->SetCastShadows(false);
	}
}

void ASpikeReceiver::ReadPictureMode()
{
	FString Mode;
	if (FParse::Value(FCommandLine::Get(), TEXT("-ioq3picture="), Mode))
	{
		Mode.TrimStartAndEndInline();
		if (Mode.Equals(TEXT("remake"), ESearchCase::IgnoreCase))
		{
			bRemakePicture = true;
		}
		else if (!Mode.Equals(TEXT("import"), ESearchCase::IgnoreCase))
		{
			UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: picture mode %s is unknown, using import"), *Mode);
		}
	}
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: picture mode %s"), bRemakePicture ? TEXT("remake") : TEXT("import"));
}

void ASpikeReceiver::ApplyRemakeRendering()
{
	if (!bRemakePicture)
	{
		return;
	}
	auto SetInt = [](const TCHAR* Name, int32 Value)
	{
		if (IConsoleVariable* Cvar = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Cvar->Set(Value, ECVF_SetByCode);
		}
	};
	/* Import stays on the lightmap. The remake level is Nanite plus Lumen. */
	SetInt(TEXT("r.Nanite"), 1);
	SetInt(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
	SetInt(TEXT("r.ReflectionMethod"), 1);
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: remake picture uses Lumen and Nanite"));
}

void ASpikeReceiver::BeginPlay()
{
	Super::BeginPlay();
	ReadPictureMode();
	ApplyRemakeRendering();

	/* The engine opens its own console on tilde. That key is the Quake console. */
	if (UInputSettings* Settings = GetMutableDefault<UInputSettings>())
	{
		Settings->ConsoleKeys.Reset();
	}

	if (Camera)
	{
		Camera->SetUsingAbsoluteLocation(true);
		Camera->SetUsingAbsoluteRotation(true);
		Camera->PostProcessBlendWeight = 1.f;
		Camera->PostProcessSettings.bOverride_AutoExposureMethod = true;
		Camera->PostProcessSettings.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
		Camera->PostProcessSettings.bOverride_AutoExposureBias = true;
		Camera->PostProcessSettings.AutoExposureBias = 0.f;
		Camera->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
		Camera->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
		/* Quake does not bloom. A low threshold turns the rocket star into a ball
		   and stacks the smoke into a glowing cloud. Only the clipped core blooms. */
		Camera->PostProcessSettings.bOverride_BloomIntensity = true;
		Camera->PostProcessSettings.BloomIntensity = 0.35f;
		Camera->PostProcessSettings.bOverride_BloomThreshold = true;
		Camera->PostProcessSettings.BloomThreshold = 1.f;
		Camera->PostProcessSettings.bOverride_MotionBlurAmount = true;
		Camera->PostProcessSettings.MotionBlurAmount = 0.f;
	}
	/* Temporal AA ghosts a spinning flame and a stack of puffs. FXAA does not. */
	if (IConsoleVariable* Aa = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod")))
	{
		Aa->Set(1, ECVF_SetByCode);
	}
	if (IConsoleVariable* Blur = IConsoleManager::Get().FindConsoleVariable(TEXT("r.MotionBlurQuality")))
	{
		Blur->Set(0, ECVF_SetByCode);
	}

	/* Emissive keeps the hall colors readable with auto exposure off. The lit
	   base color is what dynamic lights add on top of that. */
	/* Vertex color, not one flat gray. Same-color walls hide every edge, so the
	   world tint follows the face normal and the room shape stays readable. */
	WorldMaterial = SpikeMat(TEXT("/Game/Spike/M_LitVertex.M_LitVertex"));
	DoorMaterial = SpikeColor(this, TEXT("/Game/Spike/M_LitColor.M_LitColor"), FLinearColor(0.88f, 0.25f, 0.25f));
	PlayerMaterial = SpikeColor(this, TEXT("/Game/Spike/M_LitColor.M_LitColor"), FLinearColor(0.19f, 0.75f, 0.38f));
	ViewWeaponMaterial = SpikeColor(this, TEXT("/Game/Spike/M_ViewFlat.M_ViewFlat"), FLinearColor(0.72f, 0.62f, 0.42f));
	FxAddMaterial = SpikeMat(TEXT("/Game/Spike/M_FxAdd.M_FxAdd"));
	FxBlendMaterial = SpikeMat(TEXT("/Game/Spike/M_FxBlend.M_FxBlend"));
	SpriteNiagara = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Niagara/DefaultAssets/Templates/Systems/MinimalLightweight.MinimalLightweight"));
	if (SpriteNiagara)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: niagara puff system loaded"));
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: niagara puff system missing, mesh stand-ins only"));
	}
	bUnlitPicture = WorldMaterial && DoorMaterial && PlayerMaterial
		&& WorldMaterial->GetMaterial() && WorldMaterial->GetMaterial()->GetShadingModels().HasShadingModel(MSM_DefaultLit);
	if (bUnlitPicture)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: emissive picture, dynamic lights on"));
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: unlit material failed, using lit fallback"));
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		if (!Base)
		{
			Base = UMaterial::GetDefaultMaterial(MD_Surface);
		}
		UMaterialInstanceDynamic* WorldMid = UMaterialInstanceDynamic::Create(Base, this);
		UMaterialInstanceDynamic* DoorMid = UMaterialInstanceDynamic::Create(Base, this);
		UMaterialInstanceDynamic* PlayerMid = UMaterialInstanceDynamic::Create(Base, this);
		if (WorldMid)
		{
			WorldMid->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.78f, 0.78f, 0.82f));
		}
		if (DoorMid)
		{
			DoorMid->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.88f, 0.25f, 0.25f));
		}
		if (PlayerMid)
		{
			PlayerMid->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.19f, 0.75f, 0.38f));
		}
		WorldMaterial = WorldMid;
		DoorMaterial = DoorMid;
		PlayerMaterial = PlayerMid;
		AddFillLight(FRotator(0.f, 0.f, 0.f));
		AddFillLight(FRotator(0.f, 180.f, 0.f));
		AddFillLight(FRotator(0.f, 90.f, 0.f));
		AddFillLight(FRotator(0.f, -90.f, 0.f));
		AddFillLight(FRotator(-90.f, 0.f, 0.f));
		AddFillLight(FRotator(90.f, 0.f, 0.f));
	}

	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
		{
			It->Destroy();
		}
		/* Look through this camera while the map is still hidden. The
		   controller's own view sits at the origin, inside the brushes. */
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->bAutoManageActiveCameraTarget = false;
			PC->SetViewTarget(this);
		}
	}
	InstallWatches();
	Listen();
}

void ASpikeReceiver::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (Sockets)
	{
		if (ClientSocket)
		{
			Sockets->DestroySocket(ClientSocket);
			ClientSocket = nullptr;
		}
		if (ListenSocket)
		{
			Sockets->DestroySocket(ListenSocket);
			ListenSocket = nullptr;
		}
	}
	Super::EndPlay(EndPlayReason);
}

uint32 ASpikeReceiver::ReadU32(const uint8*& P, const uint8* End, bool& Ok) const
{
	if (!Ok || P + 4 > End)
	{
		Ok = false;
		return 0;
	}
	const uint32 V = (uint32)P[0] | ((uint32)P[1] << 8) | ((uint32)P[2] << 16) | ((uint32)P[3] << 24);
	P += 4;
	return V;
}

uint16 ASpikeReceiver::ReadU16(const uint8*& P, const uint8* End, bool& Ok) const
{
	if (!Ok || P + 2 > End)
	{
		Ok = false;
		return 0;
	}
	const uint16 V = (uint16)P[0] | ((uint16)P[1] << 8);
	P += 2;
	return V;
}

float ASpikeReceiver::ReadF32(const uint8*& P, const uint8* End, bool& Ok) const
{
	const uint32 U = ReadU32(P, End, Ok);
	float F = 0.f;
	FMemory::Memcpy(&F, &U, 4);
	return F;
}

FVector ASpikeReceiver::ConvertPoint(float X, float Y, float Z, float InScale)
{
	return FVector(X * InScale, -Y * InScale, Z * InScale);
}

FVector ASpikeReceiver::ConvertDir(float X, float Y, float Z)
{
	return FVector(X, -Y, Z);
}

FMatrix ASpikeReceiver::EntityMatrix(const FSpikeEnt& Ent) const
{
	const float* A = Ent.Axis;
	/* Local vertex Y is already flipped. These columns undo that on the left axis
	   so identity Quake axes stay the identity Unreal axes. */
	const FVector X(A[0], -A[1], A[2]);
	const FVector Y(-A[3], A[4], -A[5]);
	const FVector Z(A[6], -A[7], A[8]);
	return FMatrix(X, Y, Z, Ent.Origin);
}

UMaterialInterface* ASpikeReceiver::AddMaterialFor(int32 Handle)
{
	if (!Images.IsValidIndex(Handle) || !Images[Handle])
	{
		return nullptr;
	}
	if (AddByImage.Num() <= Handle)
	{
		AddByImage.SetNum(Handle + 1);
	}
	if (AddByImage[Handle])
	{
		return AddByImage[Handle];
	}
	UMaterialInstanceDynamic* Material = SpikeTex(this, TEXT("/Game/Spike/M_AddLinear.M_AddLinear"), Images[Handle]);
	ModelMaterials.Add(Material);
	AddByImage[Handle] = Material;
	return Material;
}

UMaterialInterface* ASpikeReceiver::SmokeMaterialFor(int32 Handle)
{
	if (!Images.IsValidIndex(Handle) || !Images[Handle])
	{
		return nullptr;
	}
	if (SmokeByImage.Num() <= Handle)
	{
		SmokeByImage.SetNum(Handle + 1);
	}
	if (SmokeByImage[Handle])
	{
		return SmokeByImage[Handle];
	}
	UMaterialInstanceDynamic* Material = SpikeTex(this, TEXT("/Game/Spike/M_SmokePuff.M_SmokePuff"), Images[Handle]);
	if (!Material)
	{
		return nullptr;
	}
	ModelMaterials.Add(Material);
	SmokeByImage[Handle] = Material;
	return Material;
}

UMaterialInterface* ASpikeReceiver::FxMaterialFor(int32 Handle, bool bBlend)
{
	if (!Images.IsValidIndex(Handle) || !Images[Handle])
	{
		return nullptr;
	}
	TArray<TObjectPtr<UMaterialInterface>>& Cache = bBlend ? FxBlendByImage : FxAddByImage;
	if (Cache.Num() <= Handle)
	{
		Cache.SetNum(Handle + 1);
	}
	if (Cache[Handle])
	{
		return Cache[Handle];
	}
	UMaterialInstanceDynamic* Material = SpikeTex(
		this,
		bBlend ? TEXT("/Game/Spike/M_FxTexBlend.M_FxTexBlend") : TEXT("/Game/Spike/M_FxTexAdd.M_FxTexAdd"),
		Images[Handle]);
	ModelMaterials.Add(Material);
	Cache[Handle] = Material;
	return Material;
}

UMaterialInterface* ASpikeReceiver::MarkMaterialFor(int32 Handle, bool bEnergy)
{
	if (!Images.IsValidIndex(Handle) || !Images[Handle])
	{
		return nullptr;
	}
	if (MarkByImage.Num() <= Handle)
	{
		MarkByImage.SetNum(Handle + 1);
	}
	if (MarkByImage[Handle])
	{
		return MarkByImage[Handle];
	}
	const TCHAR* Parent = bEnergy
		? TEXT("/Game/Spike/M_MarkEnergy.M_MarkEnergy")
		: TEXT("/Game/Spike/M_MarkDecal.M_MarkDecal");
	UMaterialInstanceDynamic* Material = SpikeTex(this, Parent, Images[Handle]);
	if (!Material)
	{
		return nullptr;
	}
	ModelMaterials.Add(Material);
	MarkByImage[Handle] = Material;
	return Material;
}

void ASpikeReceiver::FillPartSections(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, bool bView)
{
	if (!Comp)
	{
		return;
	}
	Comp->ClearAllMeshSections();
	TArray<FProcMeshTangent> Tangents;
	int32 Section = 0;
	for (FMeshPart& Part : Mesh.Parts)
	{
		UMaterialInterface* Mat = bView && Part.ViewMaterial ? Part.ViewMaterial : Part.Material;
		Part.SourceVerts.Reset();
		if (Part.bAdditive && !Mat)
		{
			continue;
		}
		TArray<int32> Remap;
		Remap.Init(-1, Mesh.Vertices.Num());
		TArray<FVector> V;
		TArray<FVector> N;
		TArray<FVector2D> UV;
		TArray<FLinearColor> C;
		TArray<int32> I;
		const int32 Last = FMath::Min(Part.FirstIndex + Part.NumIndices, Mesh.Indices.Num());
		for (int32 k = Part.FirstIndex; k < Last; k++)
		{
			const int32 Old = Mesh.Indices[k];
			if (!Mesh.Vertices.IsValidIndex(Old))
			{
				continue;
			}
			int32 New = Remap[Old];
			if (New < 0)
			{
				New = V.Num();
				Remap[Old] = New;
				Part.SourceVerts.Add(Old);
				V.Add(Mesh.Vertices[Old]);
				N.Add(Mesh.Normals.IsValidIndex(Old) ? Mesh.Normals[Old] : FVector::UpVector);
				UV.Add(Mesh.UVs.IsValidIndex(Old) ? Mesh.UVs[Old] : FVector2D::ZeroVector);
				C.Add(FLinearColor::White);
			}
			I.Add(New);
		}
		if (I.Num() < 3)
		{
			Part.SourceVerts.Reset();
			continue;
		}
		Comp->CreateMeshSection_LinearColor(Section, V, I, N, UV, C, Tangents, false);
		if (Mat)
		{
			Comp->SetMaterial(Section, Mat);
		}
		Section++;
	}
}

void ASpikeReceiver::BuildMesh(FSpikeMesh& Mesh)
{
	if (Mesh.ViewComponent)
	{
		AnimCache.Remove(Mesh.ViewComponent);
		Mesh.ViewComponent->DestroyComponent();
		Mesh.ViewComponent = nullptr;
	}
	AnimCache.Remove(Mesh.Component);
	for (FViewShell& Shell : Mesh.ViewShells)
	{
		if (Shell.Component)
		{
			AnimCache.Remove(Shell.Component);
			Shell.Component->DestroyComponent();
		}
	}
	Mesh.ViewShells.Reset();
	for (FMeshCopy& Copy : Mesh.Copies)
	{
		if (Copy.Component)
		{
			AnimCache.Remove(Copy.Component);
			Copy.Component->DestroyComponent();
		}
	}
	Mesh.Copies.Reset();
	if (!Mesh.Component)
	{
		Mesh.Component = NewObject<UProceduralMeshComponent>(this);
		Mesh.Component->SetupAttachment(GetRootComponent());
		Mesh.Component->RegisterComponent();
	}
	TArray<FProcMeshTangent> Tangents;
	Mesh.Colors.Reset();
	Mesh.Colors.Reserve(Mesh.Vertices.Num());
	Mesh.SkinMaterial = nullptr;
	Mesh.ViewSkinMaterial = nullptr;
	Mesh.AddMaterial = nullptr;
	const bool bTextured = Mesh.AlbedoW > 0 && Mesh.AlbedoH > 0 && Mesh.Albedo.Num() == Mesh.AlbedoW * Mesh.AlbedoH * 4;
	if (bTextured)
	{
		UTexture2D* Tex = MakeModelTexture(this, Mesh.AlbedoW, Mesh.AlbedoH, Mesh.Albedo.GetData());
		if (Tex)
		{
			ModelTextures.Add(Tex);
			UMaterialInstanceDynamic* Skin = SpikeTex(this, TEXT("/Game/Spike/M_Skin.M_Skin"), Tex);
			UMaterialInstanceDynamic* View = SpikeTex(this, TEXT("/Game/Spike/M_ViewSkin.M_ViewSkin"), Tex);
			UMaterialInstanceDynamic* Add = SpikeTex(this, TEXT("/Game/Spike/M_AddFlame.M_AddFlame"), Tex);
			ModelMaterials.Add(Skin);
			ModelMaterials.Add(View);
			ModelMaterials.Add(Add);
			Mesh.SkinMaterial = Skin;
			Mesh.ViewSkinMaterial = View;
			Mesh.AddMaterial = Add;
		}
		Mesh.Colors.Init(FLinearColor::White, Mesh.Vertices.Num());
		Mesh.Albedo.Empty();
	}
	for (FMeshPart& Part : Mesh.Parts)
	{
		if (Part.TexW > 0 && Part.TexH > 0 && Part.Rgba.Num() == Part.TexW * Part.TexH * 4)
		{
			/* The rocket star and the flare are gamma JPEGs on the stock mesh. */
			const bool bRocketFlame = Mesh.Name.Contains(TEXT("models/ammo/rocket/rocket"))
				&& Part.bAdditive && !Part.bUnlit && !Part.bAlpha;
			UTexture2D* Tex = nullptr;
			if (bRocketFlame)
			{
				TArray<uint8> Flame = Part.Rgba;
				/* 2.2 keeps the orange rays. 0.45 keeps two additive sides
				   under the bloom threshold, so the close flame stays a star. */
				BakeQuakeAdd(Flame, Part.TexW, Part.TexH, 2.2f, 0.45f);
				Tex = MakeRgbaTexture(this, Part.TexW, Part.TexH, Flame.GetData());
				if (Tex)
				{
					Tex->AddressX = TA_Wrap;
					Tex->AddressY = TA_Wrap;
					Tex->UpdateResource();
				}
			}
			else
			{
				Tex = MakeModelTexture(this, Part.TexW, Part.TexH, Part.Rgba.GetData());
			}
			if (Tex)
			{
				ModelTextures.Add(Tex);
				/* Other weapon flames keep the hot-core clip. A pickup stage is
				   full bright, and an environment stage ignores the MD3 uv. */
				const TCHAR* Path = TEXT("/Game/Spike/M_Skin.M_Skin");
				if (Part.bAlpha)
				{
					Path = TEXT("/Game/Spike/M_PickupAlpha.M_PickupAlpha");
				}
				else if (Part.bUnlit && Part.bAdditive)
				{
					Path = TEXT("/Game/Spike/M_PickupAdd.M_PickupAdd");
				}
				else if (Part.bUnlit)
				{
					Path = TEXT("/Game/Spike/M_PickupSolid.M_PickupSolid");
				}
				else if (Part.bAdditive)
				{
					Path = bRocketFlame
						? TEXT("/Game/Spike/M_AddLinear.M_AddLinear")
						: TEXT("/Game/Spike/M_AddFlame.M_AddFlame");
				}
				UMaterialInstanceDynamic* Mat = SpikeTex(this, Path, Tex);
				if (Part.bUnlit)
				{
					SetPickup(Mat, Part.bEnv, Part.ScrollS, Part.ScrollT, Part.Rotate, Part.UvScale);
					/* teleportEffect is tcMod scale 1 4. The packed scale is one number. */
					if (Mesh.Name.Contains(TEXT("misc/telep")))
					{
						Mat->SetScalarParameterValue(TEXT("ScaleT"), 4.f);
					}
				}
				if (!Mat)
				{
					UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: material missing %s"), Path);
				}
				ModelMaterials.Add(Mat);
				Part.Material = Mat;
				if (Part.bAdditive || Part.bUnlit)
				{
					Part.ViewMaterial = Mat;
				}
				else
				{
					UMaterialInstanceDynamic* View = SpikeTex(this, TEXT("/Game/Spike/M_ViewSkin.M_ViewSkin"), Tex);
					ModelMaterials.Add(View);
					Part.ViewMaterial = View;
				}
			}
		}
		auto TeamMat = [this](TArray<uint8>& Bytes, int32 W, int32 H, UMaterialInterface*& Out)
		{
			Out = nullptr;
			if (W < 1 || H < 1 || Bytes.Num() != W * H * 4)
			{
				Bytes.Empty();
				return;
			}
			UTexture2D* TeamTex = MakeModelTexture(this, W, H, Bytes.GetData());
			Bytes.Empty();
			if (!TeamTex)
			{
				return;
			}
			ModelTextures.Add(TeamTex);
			UMaterialInstanceDynamic* TeamSkin = SpikeTex(this, TEXT("/Game/Spike/M_Skin.M_Skin"), TeamTex);
			if (TeamSkin)
			{
				ModelMaterials.Add(TeamSkin);
				Out = TeamSkin;
			}
		};
		TeamMat(Part.RedRgba, Part.RedW, Part.RedH, Part.RedMaterial);
		TeamMat(Part.BlueRgba, Part.BlueW, Part.BlueH, Part.BlueMaterial);
		Part.Rgba.Empty();
		if (!Part.Material && !Part.bAdditive)
		{
			Part.Material = Mesh.SkinMaterial;
			Part.ViewMaterial = Mesh.ViewSkinMaterial;
		}
	}
	if (!Mesh.SkinMaterial)
	{
		const bool bDoor = Mesh.Name.StartsWith(TEXT("*")) && Mesh.Name != TEXT("*0");
		const bool bPlayer = Mesh.Name.Contains(TEXT("players"));
		for (int32 i = 0; i < Mesh.Vertices.Num(); i++)
		{
			if (bDoor)
			{
				Mesh.Colors.Add(FLinearColor(0.88f, 0.25f, 0.25f));
			}
			else if (bPlayer)
			{
				Mesh.Colors.Add(FLinearColor(0.19f, 0.75f, 0.38f));
			}
			else
			{
				const FVector N = Mesh.Normals.IsValidIndex(i) ? Mesh.Normals[i].GetSafeNormal() : FVector::UpVector;
				Mesh.Colors.Add(FLinearColor(
					0.22f + 0.70f * FMath::Abs((float)N.X),
					0.22f + 0.70f * FMath::Abs((float)N.Y),
					0.22f + 0.70f * FMath::Abs((float)N.Z)));
			}
		}
	}
	UMaterialInterface* Mat = WorldMaterial.Get();
	if (IsSparkModel(Mesh.Name) && Mesh.AddMaterial)
	{
		Mat = Mesh.AddMaterial;
	}
	else if (Mesh.SkinMaterial)
	{
		Mat = Mesh.SkinMaterial;
	}
	else if (Mesh.Name.StartsWith(TEXT("*")) && Mesh.Name != TEXT("*0"))
	{
		Mat = DoorMaterial.Get();
	}
	else if (Mesh.Name.Contains(TEXT("players")))
	{
		Mat = PlayerMaterial.Get();
	}
	Mesh.Component->ClearAllMeshSections();
	if (Mesh.Parts.Num() > 0)
	{
		FillPartSections(Mesh, Mesh.Component, false);
	}
	else
	{
		Mesh.Component->CreateMeshSection_LinearColor(0, Mesh.Vertices, Mesh.Indices, Mesh.Normals, Mesh.UVs, Mesh.Colors, Tangents, false);
		if (Mat)
		{
			Mesh.Component->SetMaterial(0, Mat);
		}
	}
	Mesh.WorldFrame = -1;
	Mesh.WorldOld = -1;
	Mesh.WorldLerp = -1.f;
	Mesh.ViewFrame = -1;
	Mesh.ViewOld = -1;
	Mesh.ViewLerp = -1.f;
	if (Mesh.NumAnimFrames < 1)
	{
		Mesh.NumAnimFrames = 1;
	}
	if (Mesh.FramePos.Num() != Mesh.NumAnimFrames * Mesh.Vertices.Num())
	{
		Mesh.NumAnimFrames = 1;
		Mesh.FramePos.Reset();
		Mesh.FrameNrm.Reset();
		Mesh.FramePos.Append(Mesh.Vertices);
		Mesh.FrameNrm.Append(Mesh.Normals);
	}
}

void ASpikeReceiver::EnsureViewComponent(FSpikeMesh& Mesh)
{
	if (Mesh.ViewComponent || Mesh.Vertices.Num() < 1)
	{
		return;
	}
	Mesh.ViewComponent = NewObject<UProceduralMeshComponent>(this);
	Mesh.ViewComponent->SetupAttachment(GetRootComponent());
	Mesh.ViewComponent->RegisterComponent();
	TArray<FProcMeshTangent> Tangents;
	TArray<FLinearColor> Colors;
	if (Mesh.ViewSkinMaterial)
	{
		Colors.Init(FLinearColor::White, Mesh.Vertices.Num());
	}
	else
	{
		Colors.Init(FLinearColor(0.72f, 0.62f, 0.42f), Mesh.Vertices.Num());
	}
	if (Mesh.Parts.Num() > 0)
	{
		FillPartSections(Mesh, Mesh.ViewComponent, true);
	}
	else
	{
		Mesh.ViewComponent->CreateMeshSection_LinearColor(0, Mesh.Vertices, Mesh.Indices, Mesh.Normals, Mesh.UVs, Colors, Tangents, false);
		UMaterialInterface* ViewMat = nullptr;
		if (IsSparkModel(Mesh.Name) && Mesh.AddMaterial)
		{
			ViewMat = Mesh.AddMaterial;
		}
		else
		{
			ViewMat = Mesh.ViewSkinMaterial;
		}
		if (!ViewMat)
		{
			ViewMat = ViewWeaponMaterial.Get();
		}
		if (!ViewMat)
		{
			ViewMat = PlayerMaterial.Get();
		}
		Mesh.ViewComponent->SetMaterial(0, ViewMat);
	}
	Mesh.ViewComponent->SetTranslucentSortPriority(100);
	Mesh.ViewComponent->SetVisibility(false);
	Mesh.ViewComponent->SetCastShadow(false);
}

UProceduralMeshComponent* ASpikeReceiver::EnsureWorldCopy(FSpikeMesh& Mesh, int32 Index)
{
	if (Index <= 0)
	{
		return Mesh.Component;
	}
	const int32 Slot = Index - 1;
	while (Mesh.Copies.Num() <= Slot)
	{
		FMeshCopy Copy;
		Copy.Component = NewObject<UProceduralMeshComponent>(this);
		Copy.Component->SetupAttachment(GetRootComponent());
		Copy.Component->RegisterComponent();
		Copy.Component->SetCastShadow(false);
		Copy.Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		TArray<FProcMeshTangent> Tangents;
		if (Mesh.Parts.Num() > 0)
		{
			FillPartSections(Mesh, Copy.Component, false);
		}
		else
		{
			Copy.Component->CreateMeshSection_LinearColor(0, Mesh.Vertices, Mesh.Indices, Mesh.Normals, Mesh.UVs, Mesh.Colors, Tangents, false);
			if (Mesh.Component && Mesh.Component->GetMaterial(0))
			{
				Copy.Component->SetMaterial(0, Mesh.Component->GetMaterial(0));
			}
		}
		Copy.Component->SetVisibility(false);
		Mesh.Copies.Add(Copy);
	}
	return Mesh.Copies[Slot].Component;
}

void ASpikeReceiver::RememberAtlas(int32 Handle, int32 W, int32 H, const uint8* Rgba)
{
	if (!Rgba || Handle < 1 || W < 1 || H < W || H % W != 0 || W > 256)
	{
		return;
	}
	const int32 Rows = H / W;
	if (Rows < 2 || Rows > 8)
	{
		return;
	}
	if (ImagePixels.Num() <= Handle)
	{
		ImagePixels.SetNum(Handle + 1);
		ImagePixelsW.SetNum(Handle + 1);
		ImagePixelsH.SetNum(Handle + 1);
	}
	ImagePixels[Handle].SetNum(W * H * 4);
	FMemory::Memcpy(ImagePixels[Handle].GetData(), Rgba, (SIZE_T)W * (SIZE_T)H * 4);
	ImagePixelsW[Handle] = W;
	ImagePixelsH[Handle] = H;
}

void ASpikeReceiver::ShowAnimCrossfade(UProceduralMeshComponent* Comp, const FSpikeMesh& Mesh, const FSpikeEnt& Ent)
{
	if (!Comp || Ent.Shader < 1 || !ImagePixels.IsValidIndex(Ent.Shader))
	{
		return;
	}
	const int32 Count = Ent.OldFrame;
	const int32 W = ImagePixelsW[Ent.Shader];
	const int32 H = ImagePixelsH[Ent.Shader];
	const TArray<uint8>& Src = ImagePixels[Ent.Shader];
	if (Count < 2 || W < 1 || H != W * Count || Src.Num() != W * H * 4)
	{
		return;
	}
	int32 Index = Ent.Frame - 1000;
	if (Index < 0)
	{
		Index = 0;
	}
	if (Index >= Count)
	{
		Index = Count - 1;
	}
	const int32 Next = FMath::Min(Index + 1, Count - 1);
	const float Frac = FMath::Clamp(Ent.Backlerp, 0.f, 0.999f);
	const int32 Key = Index * 32 + (int32)(Frac * 31.f);
	FAnimCache& Cache = AnimCache.FindOrAdd(Comp);
	if (Cache.Key != Key || !Cache.Tex)
	{
		TArray<uint8> Out;
		Out.SetNumZeroed(W * W * 4);
		const int32 FrameBytes = W * W * 4;
		const uint8* A = Src.GetData() + Index * FrameBytes;
		const uint8* B = Src.GetData() + Next * FrameBytes;
		const float Keep = 1.f - Frac;
		for (int32 i = 0; i < W * W; i++)
		{
			const float A0 = (A[i * 4 + 3] / 255.f) * Keep;
			const float A1 = (B[i * 4 + 3] / 255.f) * Frac;
			const float Cover = A0 + A1 * (1.f - A0);
			uint8 R = 0;
			uint8 G = 0;
			uint8 Bc = 0;
			uint8 Ao = 0;
			if (Cover > 0.001f)
			{
				const float Inv = 1.f / Cover;
				R = (uint8)FMath::Clamp((A[i * 4 + 0] / 255.f * A0 + B[i * 4 + 0] / 255.f * A1 * (1.f - A0)) * Inv * 255.f, 0.f, 255.f);
				G = (uint8)FMath::Clamp((A[i * 4 + 1] / 255.f * A0 + B[i * 4 + 1] / 255.f * A1 * (1.f - A0)) * Inv * 255.f, 0.f, 255.f);
				Bc = (uint8)FMath::Clamp((A[i * 4 + 2] / 255.f * A0 + B[i * 4 + 2] / 255.f * A1 * (1.f - A0)) * Inv * 255.f, 0.f, 255.f);
				Ao = (uint8)FMath::Clamp(Cover * 255.f, 0.f, 255.f);
			}
			Out[i * 4 + 0] = R;
			Out[i * 4 + 1] = G;
			Out[i * 4 + 2] = Bc;
			Out[i * 4 + 3] = Ao;
		}
		if (!Cache.Tex)
		{
			Cache.Tex = MakeRgbaTexture(this, W, W, Out.GetData());
			if (Cache.Tex)
			{
				ModelTextures.Add(Cache.Tex);
			}
		}
		else
		{
			UpdateRgbaTexture(Cache.Tex, W, W, Out.GetData());
		}
		if (Cache.Tex && !Cache.Mat)
		{
			Cache.Mat = SpikeTex(this, TEXT("/Game/Spike/M_FxTexBlend.M_FxTexBlend"), Cache.Tex);
			if (Cache.Mat)
			{
				ModelMaterials.Add(Cache.Mat);
			}
		}
		Cache.Key = Key;
		static bool bLoggedRing = false;
		if (!bLoggedRing)
		{
			bLoggedRing = true;
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: anim crossfade %s frame %d/%d"), *Mesh.Name, Index, Count);
		}
	}
	if (Cache.Mat)
	{
		Comp->SetMaterial(0, Cache.Mat);
	}
	if (Mesh.Parts.Num() == 0)
	{
		const FProcMeshSection* Section = Comp->GetProcMeshSection(0);
		if (Section && Section->ProcVertexBuffer.Num() == Mesh.Vertices.Num())
		{
			TArray<FLinearColor> White;
			TArray<FProcMeshTangent> Tangents;
			White.Init(FLinearColor::White, Mesh.Vertices.Num());
			Comp->UpdateMeshSection_LinearColor(0, Mesh.Vertices, Mesh.Normals, Mesh.UVs, White, Tangents);
		}
	}
}

UMaterialInterface* ASpikeReceiver::SpriteAddFrame(UProceduralMeshComponent* Comp, const FSpikeFx& One)
{
	if (!Comp || One.Image < 1 || !ImagePixels.IsValidIndex(One.Image))
	{
		return nullptr;
	}
	const int32 W = ImagePixelsW[One.Image];
	const int32 H = ImagePixelsH[One.Image];
	const TArray<uint8>& Src = ImagePixels[One.Image];
	if (W < 1 || H < W || H % W != 0 || Src.Num() != W * H * 4)
	{
		return nullptr;
	}
	const int32 Count = H / W;
	if (Count < 2 || Count > 8)
	{
		return nullptr;
	}
	const int32 Packed = (int32)One.Anim;
	int32 Index = Packed - 1;
	if (Index < 0)
	{
		Index = 0;
	}
	if (Index >= Count)
	{
		Index = Count - 1;
	}
	const float Frac = FMath::Clamp(One.Anim - (float)Packed, 0.f, 0.999f);
	const int32 Key = Index * 32 + (int32)(Frac * 31.f);
	FAnimCache& Cache = AnimCache.FindOrAdd(Comp);
	if (Cache.Key != Key || !Cache.Tex)
	{
		TArray<uint8> Out;
		Out.SetNumZeroed(W * W * 4);
		const int32 FrameBytes = W * W * 4;
		const uint8* A = Src.GetData() + Index * FrameBytes;
		const uint8* B = (Index + 1 < Count) ? Src.GetData() + (Index + 1) * FrameBytes : nullptr;
		const float Keep = 1.f - Frac;
		for (int32 i = 0; i < W * W; i++)
		{
			const int32 O = i * 4;
			Out[O + 0] = (uint8)FMath::Clamp(A[O + 0] * Keep + (B ? B[O + 0] * Frac : 0.f), 0.f, 255.f);
			Out[O + 1] = (uint8)FMath::Clamp(A[O + 1] * Keep + (B ? B[O + 1] * Frac : 0.f), 0.f, 255.f);
			Out[O + 2] = (uint8)FMath::Clamp(A[O + 2] * Keep + (B ? B[O + 2] * Frac : 0.f), 0.f, 255.f);
			Out[O + 3] = 255;
		}
		/* The blast JPEG is gamma. Decode it so the orange stays orange. */
		BakeQuakeAdd(Out, W, W, 2.2f, 1.f);
		if (!Cache.Tex)
		{
			Cache.Tex = MakeRgbaTexture(this, W, W, Out.GetData());
			if (Cache.Tex)
			{
				ModelTextures.Add(Cache.Tex);
			}
		}
		else
		{
			UpdateRgbaTexture(Cache.Tex, W, W, Out.GetData());
		}
		if (Cache.Tex && !Cache.Mat)
		{
			Cache.Mat = SpikeTex(this, TEXT("/Game/Spike/M_FxTexAdd.M_FxTexAdd"), Cache.Tex);
			if (Cache.Mat)
			{
				ModelMaterials.Add(Cache.Mat);
			}
		}
		Cache.Key = Key;
	}
	return Cache.Mat;
}

void ASpikeReceiver::PlaceWorldCopy(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, const FSpikeEnt& Ent, int32& CacheFrame, int32& CacheOld, float& CacheLerp)
{
	if (!Comp)
	{
		return;
	}
	/* The view gun stays shadowless. A rocket's flame card is a huge disc,
	   so a mesh with an additive part does not cast. The first-person body
	   is hidden and still casts, or the player has no shadow.
	   The hide does not depend on the shadow. The shotgun laser is additive,
	   and the world gun was left in the eye view, swinging with the legs. */
	bool bCast = !IsSparkModel(Mesh.Name) && !Mesh.Name.Contains(TEXT("powerups/"));
	if (bCast)
	{
		for (const FMeshPart& Part : Mesh.Parts)
		{
			if (Part.bAdditive)
			{
				bCast = false;
				break;
			}
		}
	}
	const bool bThirdPerson = (Ent.RenderFx & RfThirdPerson) != 0;
	Comp->SetCastHiddenShadow(bCast && bThirdPerson);
	Comp->SetCastShadow(bCast);
	Comp->SetVisibility(!bThirdPerson);
	Comp->SetWorldTransform(FTransform(EntityMatrix(Ent)));
	/* Spawn column. backlerp is the entity fade, not a pose blend. */
	if (Mesh.Name.Contains(TEXT("misc/telep")))
	{
		const float Fade = FMath::Clamp(Ent.Backlerp, 0.f, 1.f);
		const FLinearColor Tint(Fade, Fade, Fade, 1.f);
		const int32 Sections = Comp->GetNumMaterials();
		for (int32 Section = 0; Section < Sections; Section++)
		{
			if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Comp->GetMaterial(Section)))
			{
				Mid->SetVectorParameterValue(TEXT("Tint"), Tint);
			}
		}
	}
	if (Mesh.Name.Contains(TEXT("players/")))
	{
		int32 Section = 0;
		for (const FMeshPart& Part : Mesh.Parts)
		{
			if (Part.SourceVerts.Num() < 3)
			{
				continue;
			}
			UMaterialInterface* SkinMat = Part.Material;
			if (Ent.Skin == 1 && Part.RedMaterial)
			{
				SkinMat = Part.RedMaterial;
			}
			else if (Ent.Skin == 2 && Part.BlueMaterial)
			{
				SkinMat = Part.BlueMaterial;
			}
			if (SkinMat)
			{
				Comp->SetMaterial(Section, SkinMat);
			}
			Section++;
		}
	}
	if (IsSparkModel(Mesh.Name))
	{
		UMaterialInterface* Spark = Ent.Shader > 0 ? AddMaterialFor(Ent.Shader) : nullptr;
		if (!Spark)
		{
			Spark = Mesh.AddMaterial;
		}
		if (Spark)
		{
			Comp->SetMaterial(0, Spark);
		}
	}
	PoseComponent(Mesh, Comp, Ent.Frame, Ent.OldFrame, Ent.Backlerp, CacheFrame, CacheOld, CacheLerp, 0.f);
	if (Ent.Frame >= 1000 && Ent.OldFrame >= 2 && Mesh.NumAnimFrames < 2)
	{
		ShowAnimCrossfade(Comp, Mesh, Ent);
	}
}

void ASpikeReceiver::ApplySurfaceMaterial(UProceduralMeshComponent* Comp, const FSpikeMesh& Mesh, UMaterialInterface* Override, bool bView)
{
	if (!Comp)
	{
		return;
	}
	if (Mesh.Parts.Num() < 1)
	{
		UMaterialInterface* Mat = Override;
		if (!Mat)
		{
			Mat = bView ? Mesh.ViewSkinMaterial : Mesh.SkinMaterial;
		}
		if (!Mat && bView)
		{
			Mat = ViewWeaponMaterial.Get();
		}
		if (Mat)
		{
			Comp->SetMaterial(0, Mat);
		}
		return;
	}
	int32 Section = 0;
	for (const FMeshPart& Part : Mesh.Parts)
	{
		if (Part.SourceVerts.Num() < 3)
		{
			continue;
		}
		UMaterialInterface* Mat = Override;
		if (!Mat)
		{
			Mat = (bView && Part.ViewMaterial) ? Part.ViewMaterial : Part.Material;
		}
		if (Mat)
		{
			Comp->SetMaterial(Section, Mat);
		}
		Section++;
	}
}

UMaterialInterface* ASpikeReceiver::ShellMaterial(int32 Handle, int32 Kind)
{
	if (Kind < 1 || !Images.IsValidIndex(Handle) || !Images[Handle])
	{
		return nullptr;
	}
	if (ShellByImage.Num() <= Handle)
	{
		ShellByImage.SetNum(Handle + 1);
	}
	if (ShellByImage[Handle])
	{
		return ShellByImage[Handle];
	}
	/* Quad scrolls like the weapon shader. Battle suit is the gold shell. */
	float ScrollS = 1.f;
	float ScrollT = 0.1f;
	float Rotate = 30.f;
	if (Kind == 2)
	{
		ScrollS = 0.3f;
		ScrollT = 0.3f;
		Rotate = 333.f;
	}
	else if (Kind == 3)
	{
		ScrollS = 0.f;
		ScrollT = 0.f;
		Rotate = 0.f;
	}
	/* Shader images are clamped for HUD pics. A shell scrolls and rotates, and
	   Quake repeats the map. Clamp holds every face on the border, which is
	   the white frame of the battle-suit spin. */
	UTexture2D* Tex = Images[Handle];
	if (Tex->AddressX != TA_Wrap || Tex->AddressY != TA_Wrap)
	{
		Tex->AddressX = TA_Wrap;
		Tex->AddressY = TA_Wrap;
		Tex->UpdateResource();
	}
	UMaterialInstanceDynamic* Material = SpikeTex(this, TEXT("/Game/Spike/M_PickupAdd.M_PickupAdd"), Tex);
	SetPickup(Material, true, ScrollS, ScrollT, Rotate, 1.f);
	ModelMaterials.Add(Material);
	ShellByImage[Handle] = Material;
	return Material;
}

static void PushShellSections(UProceduralMeshComponent* Comp, float Push)
{
	if (!Comp || Push == 0.f)
	{
		return;
	}
	const int32 Sections = Comp->GetNumSections();
	for (int32 Section = 0; Section < Sections; Section++)
	{
		FProcMeshSection* Sec = Comp->GetProcMeshSection(Section);
		if (!Sec || Sec->ProcVertexBuffer.Num() < 3)
		{
			continue;
		}
		TArray<FVector> Pos;
		TArray<FVector> Nrm;
		TArray<FVector2D> UV;
		TArray<FLinearColor> Color;
		TArray<FProcMeshTangent> Tangents;
		Pos.Reserve(Sec->ProcVertexBuffer.Num());
		Nrm.Reserve(Sec->ProcVertexBuffer.Num());
		UV.Reserve(Sec->ProcVertexBuffer.Num());
		Color.Reserve(Sec->ProcVertexBuffer.Num());
		Tangents.Reserve(Sec->ProcVertexBuffer.Num());
		for (const FProcMeshVertex& Vert : Sec->ProcVertexBuffer)
		{
			Pos.Add(Vert.Position + Vert.Normal * Push);
			Nrm.Add(Vert.Normal);
			UV.Add(Vert.UV0);
			Color.Add(FLinearColor(Vert.Color));
			Tangents.Add(Vert.Tangent);
		}
		Comp->UpdateMeshSection_LinearColor(Section, Pos, Nrm, UV, Color, Tangents);
	}
}

void ASpikeReceiver::ShowShell(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, const FSpikeEnt& Ent, int32& CacheFrame, int32& CacheOld, float& CacheLerp, bool& bPushed, bool bView)
{
	if (!Comp)
	{
		return;
	}
	UMaterialInterface* Mat = ShellMaterial(Ent.Shader, Ent.Shell);
	if (Mat)
	{
		ApplySurfaceMaterial(Comp, Mesh, Mat, bView);
	}
	Comp->SetCastShadow(false);
	Comp->SetCastHiddenShadow(false);
	Comp->SetVisibility((Ent.RenderFx & RfThirdPerson) == 0);
	/* Quake fattens the shell by half a unit so it does not fight the model. */
	const float Push = 0.5f * Scale;
	if (Mesh.NumAnimFrames >= 2)
	{
		PoseComponent(Mesh, Comp, Ent.Frame, Ent.OldFrame, Ent.Backlerp, CacheFrame, CacheOld, CacheLerp, Push);
	}
	else if (!bPushed)
	{
		PushShellSections(Comp, Push);
		bPushed = true;
	}
}

void ASpikeReceiver::PoseComponent(FSpikeMesh& Mesh, UProceduralMeshComponent* Comp, int32 Frame, int32 OldFrame, float Backlerp, int32& CacheFrame, int32& CacheOld, float& CacheLerp, float NormalPush)
{
	const int32 Count = Mesh.Vertices.Num();
	if (!Comp || Count < 1 || Mesh.NumAnimFrames < 2)
	{
		return;
	}
	if (Mesh.FramePos.Num() != Mesh.NumAnimFrames * Count || Mesh.FrameNrm.Num() != Mesh.FramePos.Num())
	{
		return;
	}
	Frame = FMath::Clamp(Frame, 0, Mesh.NumAnimFrames - 1);
	OldFrame = FMath::Clamp(OldFrame, 0, Mesh.NumAnimFrames - 1);
	const float Lerp = FMath::Clamp(Backlerp, 0.f, 1.f);
	if (CacheFrame == Frame && CacheOld == OldFrame && FMath::IsNearlyEqual(CacheLerp, Lerp))
	{
		return;
	}
	CacheFrame = Frame;
	CacheOld = OldFrame;
	CacheLerp = Lerp;
	const FVector* NewP = Mesh.FramePos.GetData() + Frame * Count;
	const FVector* OldP = Mesh.FramePos.GetData() + OldFrame * Count;
	const FVector* NewN = Mesh.FrameNrm.GetData() + Frame * Count;
	const FVector* OldN = Mesh.FrameNrm.GetData() + OldFrame * Count;
	TArray<FVector> Pos;
	TArray<FVector> Nrm;
	Pos.SetNumUninitialized(Count);
	Nrm.SetNumUninitialized(Count);
	const float Front = 1.f - Lerp;
	if (Frame == OldFrame || Lerp <= 0.001f)
	{
		FMemory::Memcpy(Pos.GetData(), NewP, sizeof(FVector) * Count);
		FMemory::Memcpy(Nrm.GetData(), NewN, sizeof(FVector) * Count);
	}
	else if (Lerp >= 0.999f)
	{
		FMemory::Memcpy(Pos.GetData(), OldP, sizeof(FVector) * Count);
		FMemory::Memcpy(Nrm.GetData(), OldN, sizeof(FVector) * Count);
	}
	else
	{
		for (int32 i = 0; i < Count; i++)
		{
			Pos[i] = OldP[i] * Lerp + NewP[i] * Front;
			Nrm[i] = (OldN[i] * Lerp + NewN[i] * Front).GetSafeNormal();
		}
	}
	if (NormalPush != 0.f)
	{
		for (int32 i = 0; i < Count; i++)
		{
			Pos[i] += Nrm[i] * NormalPush;
		}
	}
	TArray<FProcMeshTangent> Tangents;
	if (Mesh.Parts.Num() > 0)
	{
		/* Each surface is its own section. The index list is not the section order. */
		int32 Section = 0;
		for (const FMeshPart& Part : Mesh.Parts)
		{
			if (Part.SourceVerts.Num() < 3)
			{
				continue;
			}
			TArray<FVector> SP;
			TArray<FVector> SN;
			TArray<FVector2D> SUV;
			TArray<FLinearColor> SC;
			const int32 N = Part.SourceVerts.Num();
			SP.SetNumUninitialized(N);
			SN.SetNumUninitialized(N);
			SUV.SetNumUninitialized(N);
			SC.Init(FLinearColor::White, N);
			for (int32 i = 0; i < N; i++)
			{
				const int32 Src = Part.SourceVerts[i];
				SP[i] = Pos.IsValidIndex(Src) ? Pos[Src] : FVector::ZeroVector;
				SN[i] = Nrm.IsValidIndex(Src) ? Nrm[Src] : FVector::UpVector;
				SUV[i] = Mesh.UVs.IsValidIndex(Src) ? Mesh.UVs[Src] : FVector2D::ZeroVector;
			}
			Comp->UpdateMeshSection_LinearColor(Section, SP, SN, SUV, SC, Tangents);
			Section++;
		}
		return;
	}
	Comp->UpdateMeshSection_LinearColor(0, Pos, Nrm, Mesh.UVs, Mesh.Colors, Tangents);
}

void ASpikeReceiver::Consume(const uint8* Data, int32 Len)
{
	const uint8* P = Data;
	const uint8* End = Data + Len;
	bool Ok = true;
	const uint32 Type = ReadU32(P, End, Ok);
	if (!Ok)
	{
		return;
	}
	if (Type == MsgMap)
	{
		const uint16 NameLen = ReadU16(P, End, Ok);
		if (!Ok || NameLen < 1 || NameLen > NameMax || P + NameLen > End)
		{
			return;
		}
		FString Name;
		Name.Reserve(NameLen);
		for (uint16 i = 0; i < NameLen; i++)
		{
			Name.AppendChar((TCHAR)P[i]);
		}
		ShowPorterMap(Name);
		return;
	}
	if (Type == MsgHello)
	{
		const uint32 Version = ReadU32(P, End, Ok);
		const float PacketScale = ReadF32(P, End, Ok);
		if (Ok && Version == 1 && PacketScale > 0.f)
		{
			Scale = PacketScale;
		}
		return;
	}
	if (Type == MsgMesh)
	{
		const uint16 NameLen = ReadU16(P, End, Ok);
		if (!Ok || NameLen > NameMax || P + NameLen > End)
		{
			return;
		}
		FString Name;
		Name.Reserve(NameLen);
		for (uint16 i = 0; i < NameLen; i++)
		{
			Name.AppendChar((TCHAR)P[i]);
		}
		P += NameLen;
		const uint32 NumVerts = ReadU32(P, End, Ok);
		const uint32 NumIndices = ReadU32(P, End, Ok);
		const uint32 NumFrames = ReadU32(P, End, Ok);
		if (!Ok || NumFrames != 1 || NumVerts > 2000000 || NumIndices > 6000000)
		{
			return;
		}
		if (P + (int64)NumVerts * 32 + (int64)NumIndices * 4 > End)
		{
			return;
		}
		FSpikeMesh* Slot = nullptr;
		for (FSpikeMesh& Existing : Meshes)
		{
			if (Existing.Name == Name)
			{
				Slot = &Existing;
				break;
			}
		}
		if (!Slot)
		{
			Slot = &Meshes.AddDefaulted_GetRef();
		}
		Slot->Name = Name;
		Slot->Vertices.Reset();
		Slot->Normals.Reset();
		Slot->UVs.Reset();
		Slot->Indices.Reset();
		Slot->FramePos.Reset();
		Slot->FrameNrm.Reset();
		Slot->Albedo.Reset();
		Slot->Parts.Reset();
		Slot->NumAnimFrames = 1;
		Slot->AlbedoW = 0;
		Slot->AlbedoH = 0;
		Slot->Vertices.Reserve(NumVerts);
		Slot->Normals.Reserve(NumVerts);
		Slot->UVs.Reserve(NumVerts);
		for (uint32 i = 0; i < NumVerts; i++)
		{
			const float X = ReadF32(P, End, Ok);
			const float Y = ReadF32(P, End, Ok);
			const float Z = ReadF32(P, End, Ok);
			const float S = ReadF32(P, End, Ok);
			const float T = ReadF32(P, End, Ok);
			const float Nx = ReadF32(P, End, Ok);
			const float Ny = ReadF32(P, End, Ok);
			const float Nz = ReadF32(P, End, Ok);
			Slot->Vertices.Add(ConvertPoint(X, Y, Z, Scale));
			Slot->UVs.Add(FVector2D(S, T));
			Slot->Normals.Add(ConvertDir(Nx, Ny, Nz).GetSafeNormal());
		}
		Slot->Indices.Reserve(NumIndices * 2);
		for (uint32 i = 0; i + 2 < NumIndices; i += 3)
		{
			const int32 A = (int32)ReadU32(P, End, Ok);
			const int32 B = (int32)ReadU32(P, End, Ok);
			const int32 C = (int32)ReadU32(P, End, Ok);
			Slot->Indices.Add(A);
			Slot->Indices.Add(B);
			Slot->Indices.Add(C);
			/* The Y flip reverses facing. A one-sided material needs both windings.
			   The unlit picture material is two-sided, so one winding is enough
			   and the two copies would z-fight. */
			if (!bUnlitPicture)
			{
				Slot->Indices.Add(A);
				Slot->Indices.Add(C);
				Slot->Indices.Add(B);
			}
		}
		if (Ok && P + 8 <= End)
		{
			const uint32 Extra = ReadU32(P, End, Ok);
			const int64 FrameBytes = (int64)Extra * (int64)NumVerts * 24;
			if (!Ok || Extra > 1024 || NumVerts > 100000 || FrameBytes < 0 || P + FrameBytes + 4 > End)
			{
				Ok = false;
			}
			else
			{
				Slot->FramePos.Reserve((int32)((Extra + 1) * NumVerts));
				Slot->FrameNrm.Reserve((int32)((Extra + 1) * NumVerts));
				Slot->FramePos.Append(Slot->Vertices);
				Slot->FrameNrm.Append(Slot->Normals);
				for (uint32 f = 0; f < Extra; f++)
				{
					for (uint32 v = 0; v < NumVerts; v++)
					{
						const float X = ReadF32(P, End, Ok);
						const float Y = ReadF32(P, End, Ok);
						const float Z = ReadF32(P, End, Ok);
						const float Nx = ReadF32(P, End, Ok);
						const float Ny = ReadF32(P, End, Ok);
						const float Nz = ReadF32(P, End, Ok);
						Slot->FramePos.Add(ConvertPoint(X, Y, Z, Scale));
						Slot->FrameNrm.Add(ConvertDir(Nx, Ny, Nz).GetSafeNormal());
					}
				}
				const uint16 TexW = ReadU16(P, End, Ok);
				const uint16 TexH = ReadU16(P, End, Ok);
				bool bTexDone = TexW == 0;
				if (Ok && TexW > 0 && TexH > 0 && TexW <= 2048 && TexH <= 2048)
				{
					const int64 TexBytes = (int64)TexW * (int64)TexH * 4;
					if (P + TexBytes <= End)
					{
						Slot->AlbedoW = (int32)TexW;
						Slot->AlbedoH = (int32)TexH;
						Slot->Albedo.Append(P, (int32)TexBytes);
						P += TexBytes;
						bTexDone = true;
					}
				}
				/* Surfaces after the albedo. The flame is its own additive part. */
				if (bTexDone && Ok && P + 4 <= End)
				{
					const uint16 PartCount = ReadU16(P, End, Ok);
					(void)ReadU16(P, End, Ok);
					if (!Ok || PartCount > 8)
					{
						Slot->Parts.Reset();
					}
					else
					{
						for (uint16 PartIndex = 0; PartIndex < PartCount && Ok; PartIndex++)
						{
							if (P + 16 > End)
							{
								Ok = false;
								break;
							}
							FMeshPart Part;
							Part.FirstIndex = (int32)ReadU32(P, End, Ok);
							Part.NumIndices = (int32)ReadU32(P, End, Ok);
							const uint32 PartFlags = ReadU32(P, End, Ok);
							/* Only bit 0 is the flame blend. Scroll lives in the high bytes. */
							Part.bAdditive = (PartFlags & 1u) != 0;
							Part.bUnlit = (PartFlags & 2u) != 0;
							Part.bEnv = (PartFlags & 4u) != 0;
							Part.bAlpha = (PartFlags & 8u) != 0;
							const uint32 ScaleN = (PartFlags >> 4) & 15u;
							Part.UvScale = ScaleN == 0 ? 1.f : (float)ScaleN;
							Part.ScrollS = (float)(int32)(int8)((PartFlags >> 8) & 255u) / 10.f;
							Part.ScrollT = (float)(int32)(int8)((PartFlags >> 16) & 255u) / 10.f;
							Part.Rotate = (float)((PartFlags >> 24) & 255u) * 2.f;
							Part.TexW = (int32)ReadU16(P, End, Ok);
							Part.TexH = (int32)ReadU16(P, End, Ok);
							if (!Ok || Part.NumIndices < 3 || Part.TexW < 0 || Part.TexH < 0 || Part.TexW > 2048 || Part.TexH > 2048)
							{
								Ok = false;
								break;
							}
							if (Part.TexW > 0 && Part.TexH > 0)
							{
								const int64 PartBytes = (int64)Part.TexW * (int64)Part.TexH * 4;
								if (P + PartBytes > End)
								{
									Ok = false;
									break;
								}
								Part.Rgba.Append(P, (int32)PartBytes);
								P += PartBytes;
							}
							if (P < End)
							{
								const uint8 Mask = *P++;
								auto ReadTeam = [&](TArray<uint8>& Bytes, int32& W, int32& H)
								{
									if (P + 4 > End)
									{
										Ok = false;
										return;
									}
									W = (int32)ReadU16(P, End, Ok);
									H = (int32)ReadU16(P, End, Ok);
									if (!Ok || W < 1 || H < 1 || W > 2048 || H > 2048)
									{
										Ok = false;
										return;
									}
									const int64 TeamBytes = (int64)W * (int64)H * 4;
									if (P + TeamBytes > End)
									{
										Ok = false;
										return;
									}
									Bytes.Append(P, (int32)TeamBytes);
									P += TeamBytes;
								};
								if (Ok && (Mask & 1u) != 0)
								{
									ReadTeam(Part.RedRgba, Part.RedW, Part.RedH);
								}
								if (Ok && (Mask & 2u) != 0)
								{
									ReadTeam(Part.BlueRgba, Part.BlueW, Part.BlueH);
								}
							}
							if (!Ok)
							{
								break;
							}
							Slot->Parts.Add(MoveTemp(Part));
						}
						if (!Ok)
						{
							Slot->Parts.Reset();
							Ok = true;
						}
					}
				}
				if (Ok && Extra > 0)
				{
					Slot->NumAnimFrames = (int32)Extra + 1;
				}
			}
		}
		if (Ok)
		{
			BuildMesh(*Slot);
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: mesh %s  %d verts frames %d tex %dx%d parts %d"),
				*Name, Slot->Vertices.Num(), Slot->NumAnimFrames, Slot->AlbedoW, Slot->AlbedoH, Slot->Parts.Num());
		}
		return;
	}
	if (Type == MsgImage)
	{
		const uint32 Handle = ReadU32(P, End, Ok);
		const uint16 W = ReadU16(P, End, Ok);
		const uint16 H = ReadU16(P, End, Ok);
		if (!Ok || Handle == 0 || Handle > 4096 || W < 1 || H < 1 || W > 2048 || H > 2048)
		{
			return;
		}
		const int64 Bytes = (int64)W * (int64)H * 4;
		if (P + Bytes != End)
		{
			return;
		}
		UTexture2D* Tex = MakeRgbaTexture(this, (int32)W, (int32)H, P);
		if (!Tex)
		{
			return;
		}
		if (Images.Num() <= (int32)Handle)
		{
			Images.SetNum((int32)Handle + 1);
		}
		Images[Handle] = Tex;
		RememberAtlas((int32)Handle, (int32)W, (int32)H, P);
		if (Handle >= 3000)
		{
			if (!bLoggedCinematic)
			{
				bLoggedCinematic = true;
				UE_LOG(LogTemp, Display, TEXT("ioq3 spike: cinematic %u %dx%d"), Handle, W, H);
			}
		}
		else
		{
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: image %u %dx%d"), Handle, W, H);
		}
		return;
	}
	if (Type == MsgQuads)
	{
		const uint16 Count = ReadU16(P, End, Ok);
		const uint16 VidW = ReadU16(P, End, Ok);
		const uint16 VidH = ReadU16(P, End, Ok);
		if (!Ok || Count > 2048 || VidW < 1 || VidH < 1)
		{
			return;
		}
		if (P + (int64)Count * 40 != End)
		{
			return;
		}
		TArray<FSpikeQuad> Next;
		Next.Reserve(Count);
		for (uint16 i = 0; i < Count; i++)
		{
			FSpikeQuad Quad;
			Quad.X = ReadF32(P, End, Ok);
			Quad.Y = ReadF32(P, End, Ok);
			Quad.W = ReadF32(P, End, Ok);
			Quad.H = ReadF32(P, End, Ok);
			Quad.S1 = ReadF32(P, End, Ok);
			Quad.T1 = ReadF32(P, End, Ok);
			Quad.S2 = ReadF32(P, End, Ok);
			Quad.T2 = ReadF32(P, End, Ok);
			const uint8 R = Ok && P < End ? *P++ : 0;
			const uint8 G = Ok && P < End ? *P++ : 0;
			const uint8 B = Ok && P < End ? *P++ : 0;
			const uint8 A = Ok && P < End ? *P++ : 0;
			const uint32 Handle = ReadU32(P, End, Ok);
			Quad.Color = FLinearColor(R / 255.f, G / 255.f, B / 255.f, A / 255.f);
			Quad.Handle = (int32)Handle;
			if (Ok && A > 0 && Quad.W != 0.f && Quad.H != 0.f)
			{
				Next.Add(Quad);
			}
		}
		if (!Ok)
		{
			return;
		}
		Quads = MoveTemp(Next);
		QuadVidW = (float)VidW;
		QuadVidH = (float)VidH;
		if (!bLoggedQuads && Quads.Num() > 0)
		{
			bLoggedQuads = true;
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: quads %d"), Quads.Num());
		}
		return;
	}
	if (Type != MsgFrame)
	{
		return;
	}
	float Ox = ReadF32(P, End, Ok);
	float Oy = ReadF32(P, End, Ok);
	float Oz = ReadF32(P, End, Ok);
	float Axis[9];
	for (int i = 0; i < 9; i++)
	{
		Axis[i] = ReadF32(P, End, Ok);
	}
	const float PacketFovX = ReadF32(P, End, Ok);
	ReadF32(P, End, Ok);
	ReadU32(P, End, Ok);
	ReadU32(P, End, Ok);
	const uint16 NumEnts = ReadU16(P, End, Ok);
	if (!Ok)
	{
		return;
	}
	TArray<FSpikeEnt> Next;
	Next.Reserve(NumEnts);
	for (uint16 i = 0; i < NumEnts; i++)
	{
		const uint16 NameLen = ReadU16(P, End, Ok);
		if (!Ok || NameLen > NameMax || P + NameLen + 80 > End)
		{
			return;
		}
		FSpikeEnt Ent;
		for (uint16 c = 0; c < NameLen; c++)
		{
			Ent.Name.AppendChar((TCHAR)P[c]);
		}
		P += NameLen;
		const float Ex = ReadF32(P, End, Ok);
		const float Ey = ReadF32(P, End, Ok);
		const float Ez = ReadF32(P, End, Ok);
		Ent.Origin = ConvertPoint(Ex, Ey, Ez, Scale);
		for (int a = 0; a < 9; a++)
		{
			Ent.Axis[a] = ReadF32(P, End, Ok);
		}
		Ent.Frame = (int32)ReadU32(P, End, Ok);
		Ent.OldFrame = (int32)ReadU32(P, End, Ok);
		Ent.Backlerp = ReadF32(P, End, Ok);
		Ent.RenderFx = (int32)ReadU32(P, End, Ok);
		ReadU32(P, End, Ok);
		Ent.Shader = (int32)ReadU32(P, End, Ok);
		Ent.Skin = (int32)ReadU32(P, End, Ok);
		Ent.Shell = (int32)ReadU32(P, End, Ok);
		if (!Ok)
		{
			return;
		}
		Next.Add(MoveTemp(Ent));
	}
	const uint16 NumLights = ReadU16(P, End, Ok);
	TArray<FSpikeLight> NextLights;
	if (Ok)
	{
		NextLights.Reserve(FMath::Min((int32)NumLights, 32));
	}
	for (uint16 i = 0; i < NumLights; i++)
	{
		const float Lx = ReadF32(P, End, Ok);
		const float Ly = ReadF32(P, End, Ok);
		const float Lz = ReadF32(P, End, Ok);
		const float Radius = ReadF32(P, End, Ok);
		const float R = ReadF32(P, End, Ok);
		const float G = ReadF32(P, End, Ok);
		const float B = ReadF32(P, End, Ok);
		if (!Ok)
		{
			return;
		}
		if (NextLights.Num() >= 32 || Radius <= 0.f)
		{
			continue;
		}
		FSpikeLight Lit;
		Lit.Origin = ConvertPoint(Lx, Ly, Lz, Scale);
		Lit.Radius = Radius * Scale;
		Lit.Color = FLinearColor(R, G, B);
		NextLights.Add(Lit);
	}
	TArray<FSpikeFx> NextFx;
	if (Ok && P + 2 <= End)
	{
		const uint16 NumFx = ReadU16(P, End, Ok);
		if (Ok && NumFx <= 160 && P + (int64)NumFx * 44 <= End)
		{
			NextFx.Reserve(NumFx);
			for (uint16 i = 0; i < NumFx; i++)
			{
				const uint16 Kind = ReadU16(P, End, Ok);
				const uint16 Image = ReadU16(P, End, Ok);
				const uint8 R = Ok && P < End ? *P++ : 0;
				const uint8 G = Ok && P < End ? *P++ : 0;
				const uint8 B = Ok && P < End ? *P++ : 0;
				const uint8 A = Ok && P < End ? *P++ : 0;
				const float Radius = ReadF32(P, End, Ok);
				const float Rotation = ReadF32(P, End, Ok);
				const float OxFx = ReadF32(P, End, Ok);
				const float OyFx = ReadF32(P, End, Ok);
				const float OzFx = ReadF32(P, End, Ok);
				const float Ex = ReadF32(P, End, Ok);
				const float Ey = ReadF32(P, End, Ok);
				const float Ez = ReadF32(P, End, Ok);
				const float Anim = ReadF32(P, End, Ok);
				if (!Ok || Kind < FxRail || Kind > FxMark)
				{
					continue;
				}
				FSpikeFx One;
				One.Kind = (int32)Kind;
				One.Image = (int32)Image;
				One.Origin = ConvertPoint(OxFx, OyFx, OzFx, Scale);
				One.End = ConvertPoint(Ex, Ey, Ez, Scale);
				One.Radius = FxRadius((int32)Kind, Radius) * Scale;
				One.Rotation = Rotation;
				One.Anim = Anim;
				if (One.Image > 0 && (int32)R + (int32)G + (int32)B == 0)
				{
					const float Alpha = A > 0 ? A / 255.f : 1.f;
					One.Color = FLinearColor(1.f, 1.f, 1.f, Alpha);
				}
				else
				{
					One.Color = FxColor((int32)Kind, R, G, B, A);
				}
				NextFx.Add(One);
			}
		}
	}
	if (!Ok)
	{
		return;
	}
	CamOrigin = ConvertPoint(Ox, Oy, Oz, Scale);
	CamForward = ConvertDir(Axis[0], Axis[1], Axis[2]).GetSafeNormal();
	CamUp = ConvertDir(Axis[6], Axis[7], Axis[8]).GetSafeNormal();
	if (PacketFovX > 1.f && PacketFovX < 170.f)
	{
		FovX = PacketFovX;
	}
	Ents = MoveTemp(Next);
	Lights = MoveTemp(NextLights);
	Fx = MoveTemp(NextFx);
	ApplyFrame();
}

void ASpikeReceiver::ApplyFx()
{
	if (!bPorterReady && !bUseFallbackWorld)
	{
		for (FFxSlot& Slot : FxSlots)
		{
			if (Slot.Mesh)
			{
				Slot.Mesh->SetVisibility(false);
			}
			if (Slot.Niagara)
			{
				Slot.Niagara->Deactivate();
				Slot.Niagara->SetVisibility(false);
				Slot.bOn = false;
			}
			if (Slot.Decal)
			{
				Slot.Decal->SetVisibility(false);
			}
		}
		return;
	}
	while (FxSlots.Num() < Fx.Num())
	{
		FFxSlot Slot;
		Slot.Mesh = NewObject<UProceduralMeshComponent>(this);
		Slot.Mesh->SetupAttachment(GetRootComponent());
		Slot.Mesh->SetUsingAbsoluteLocation(true);
		Slot.Mesh->SetUsingAbsoluteRotation(true);
		Slot.Mesh->SetUsingAbsoluteScale(true);
		Slot.Mesh->RegisterComponent();
		Slot.Mesh->SetCastShadow(false);
		Slot.Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		FxSlots.Add(Slot);
	}
	for (int32 i = 0; i < FxSlots.Num(); i++)
	{
		FFxSlot& Slot = FxSlots[i];
		if (!Slot.Mesh)
		{
			continue;
		}
		if (!Fx.IsValidIndex(i))
		{
			Slot.Mesh->SetVisibility(false);
			if (Slot.Niagara)
			{
				Slot.Niagara->Deactivate();
				Slot.Niagara->SetVisibility(false);
			}
			if (Slot.Decal)
			{
				Slot.Decal->SetVisibility(false);
			}
			Slot.bOn = false;
			continue;
		}
		const FSpikeFx& One = Fx[i];
		if (One.Kind == FxMark)
		{
			Slot.Mesh->SetVisibility(false);
			if (Slot.Niagara)
			{
				Slot.Niagara->Deactivate();
				Slot.Niagara->SetVisibility(false);
				Slot.bOn = false;
			}
			const FVector Outward = (One.End - One.Origin).GetSafeNormal();
			if (Outward.IsNearlyZero() || One.Radius < 1.f)
			{
				if (Slot.Decal)
				{
					Slot.Decal->SetVisibility(false);
				}
				continue;
			}
			if (!Slot.Decal)
			{
				Slot.Decal = NewObject<UDecalComponent>(this);
				Slot.Decal->SetupAttachment(GetRootComponent());
				Slot.Decal->SetUsingAbsoluteLocation(true);
				Slot.Decal->SetUsingAbsoluteRotation(true);
				Slot.Decal->SetUsingAbsoluteScale(true);
				Slot.Decal->RegisterComponent();
				Slot.Decal->SetFadeScreenSize(0.f);
			}
			const float Half = FMath::Max(One.Radius, 1.f);
			const FVector Size(16.f, Half, Half);
			Slot.Decal->SetWorldLocation(One.Origin);
			Slot.Decal->SetWorldRotation(FRotationMatrix::MakeFromX(Outward).Rotator());
			Slot.Decal->SetWorldScale3D(FVector::OneVector);
			if (!Slot.Decal->DecalSize.Equals(Size, 0.5f))
			{
				Slot.Decal->DecalSize = Size;
				Slot.Decal->MarkRenderStateDirty();
			}
			const bool bEnergy = One.Rotation > 0.5f;
			UMaterialInterface* MarkMat = One.Image > 0 ? MarkMaterialFor(One.Image, bEnergy) : nullptr;
			if (MarkMat && Slot.Decal->GetDecalMaterial() != MarkMat)
			{
				Slot.Decal->SetDecalMaterial(MarkMat);
			}
			if (!Slot.Decal->DecalColor.Equals(One.Color))
			{
				Slot.Decal->SetDecalColor(One.Color);
			}
			Slot.Decal->SetVisibility(MarkMat != nullptr);
			continue;
		}
		if (Slot.Decal)
		{
			Slot.Decal->SetVisibility(false);
		}
		TArray<FVector> Verts;
		TArray<int32> Indices;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FLinearColor> Colors;
		TArray<FProcMeshTangent> Tangents;
		UMaterialInterface* AnimMat = nullptr;
		const bool bBeam = FxIsBeam(One.Kind) && FVector::DistSquared(One.Origin, One.End) > 16.f;
		if (bBeam)
		{
			if (One.Kind == FxLightning)
			{
				const FVector Dir = (One.End - One.Origin).GetSafeNormal();
				FVector Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
				if (Side.IsNearlyZero())
				{
					Side = FVector::RightVector;
				}
				const float Wobble = FMath::Sin((float)GetWorld()->GetTimeSeconds() * 37.f) * 16.f;
				const FVector Mid = (One.Origin + One.End) * 0.5f + Side * Wobble;
				AddTube(Verts, Indices, Colors, UVs, One.Origin, Mid, One.Radius, One.Color);
				AddTube(Verts, Indices, Colors, UVs, Mid, One.End, One.Radius * 0.65f, One.Color);
			}
			else if (One.Kind == FxRail)
			{
				if (One.Image > 0 && Images.IsValidIndex(One.Image) && Images[One.Image])
				{
					UTexture2D* Core = Images[One.Image];
					if (Core->AddressX != TA_Wrap || Core->AddressY != TA_Wrap)
					{
						Core->AddressX = TA_Wrap;
						Core->AddressY = TA_Wrap;
						Core->UpdateResource();
					}
				}
				const float Time = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
				AddRailRibbon(Verts, Indices, Colors, UVs, One.Origin, One.End, CamOrigin, One.Radius, One.Color, Time);
			}
			else
			{
				AddTube(Verts, Indices, Colors, UVs, One.Origin, One.End, One.Radius, One.Color);
			}
			Slot.Mesh->SetWorldTransform(FTransform::Identity);
			Slot.Mesh->SetTranslucentSortPriority(0);
		}
		else
		{
			const float R = FMath::Max(One.Radius, 1.f);
			FLinearColor SpriteColor = One.Color;
			if (One.Anim >= 1.f)
			{
				AnimMat = SpriteAddFrame(Slot.Mesh, One);
				if (AnimMat)
				{
					/* The crossfade is the fade. The sprite alpha is ignored by GL_ONE. */
					SpriteColor.A = 1.f;
				}
			}
			Colors.Init(SpriteColor, 4);
			UVs.Add(FVector2D(0.f, 1.f));
			UVs.Add(FVector2D(1.f, 1.f));
			UVs.Add(FVector2D(1.f, 0.f));
			UVs.Add(FVector2D(0.f, 0.f));
			/* Smoke hangs in place. An Euler billboard flips as the view
			   crosses vertical, so the puff pops. Build it in world space. */
			if (One.Kind == FxSmoke)
			{
				FVector Right = FVector::RightVector;
				FVector Up = FVector::UpVector;
				CameraBillboard(CamForward, One.Rotation, Right, Up);
				Verts.Add(One.Origin - Right * R - Up * R);
				Verts.Add(One.Origin + Right * R - Up * R);
				Verts.Add(One.Origin + Right * R + Up * R);
				Verts.Add(One.Origin - Right * R + Up * R);
				Slot.Mesh->SetWorldTransform(FTransform::Identity);
				/* Stable order. Distance sort pops when puffs overlap. */
				Slot.Mesh->SetTranslucentSortPriority(-2000 + i);
			}
			else
			{
				Verts.Add(FVector(0.f, -R, -R));
				Verts.Add(FVector(0.f, R, -R));
				Verts.Add(FVector(0.f, R, R));
				Verts.Add(FVector(0.f, -R, R));
				FRotator Face = FRotationMatrix::MakeFromX(CamForward).Rotator();
				Face.Roll += One.Rotation;
				Slot.Mesh->SetWorldLocation(One.Origin);
				Slot.Mesh->SetWorldRotation(Face);
				Slot.Mesh->SetWorldScale3D(FVector::OneVector);
				Slot.Mesh->SetTranslucentSortPriority(0);
			}
			Indices.Append({ 0, 1, 2, 0, 2, 3 });
		}
		Normals.Init(FVector::UpVector, Verts.Num());
		if (UVs.Num() != Verts.Num())
		{
			UVs.Init(FVector2D(0.f, 0.f), Verts.Num());
		}
		const bool bSmoke = One.Kind == FxSmoke;
		const bool bBlend = bSmoke || One.Kind == FxBlood || One.Kind == FxShell;
		UMaterialInterface* FxMat = AnimMat;
		if (!FxMat && bSmoke)
		{
			FxMat = SmokeMaterialFor(One.Image);
		}
		if (!FxMat && One.Image > 0)
		{
			FxMat = FxMaterialFor(One.Image, bBlend);
		}
		if (!FxMat)
		{
			FxMat = bBlend ? FxBlendMaterial.Get() : FxAddMaterial.Get();
		}
		/* Create allocates a new buffer. A shot that keeps its vertex count
		   only needs the positions replaced. */
		const FProcMeshSection* Existing = Slot.Mesh->GetProcMeshSection(0);
		if (Existing && Existing->ProcVertexBuffer.Num() == Verts.Num())
		{
			Slot.Mesh->UpdateMeshSection_LinearColor(0, Verts, Normals, UVs, Colors, Tangents);
		}
		else
		{
			Slot.Mesh->CreateMeshSection_LinearColor(0, Verts, Indices, Normals, UVs, Colors, Tangents, false);
		}
		if (FxMat && Slot.Mesh->GetMaterial(0) != FxMat)
		{
			Slot.Mesh->SetMaterial(0, FxMat);
		}
		Slot.Mesh->SetVisibility(true);
		if (Slot.Niagara && FxUsesNiagara(One.Kind))
		{
			Slot.Niagara->SetVisibility(true);
			Slot.Niagara->SetWorldLocation(bBeam ? (One.Origin + One.End) * 0.5f : One.Origin);
			const float Spark = FMath::Clamp(One.Radius / 80.f, 0.04f, 0.8f);
			Slot.Niagara->SetWorldScale3D(FVector(Spark));
			if (!Slot.bOn)
			{
				Slot.Niagara->Activate(true);
			}
			Slot.bOn = true;
		}
		else if (Slot.Niagara)
		{
			Slot.Niagara->Deactivate();
			Slot.Niagara->SetVisibility(false);
			Slot.bOn = false;
		}
	}
	if (!bLoggedFx && Fx.Num() > 0)
	{
		bLoggedFx = true;
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: fx %d kind %d r %.1f"), Fx.Num(), Fx[0].Kind, Fx[0].Radius);
	}
}

void ASpikeReceiver::ShowPorterMap(const FString& BspName)
{
	const FString Stem = FPaths::GetBaseFilename(BspName);
	if (Stem.IsEmpty() || Stem == PorterMap)
	{
		return;
	}
	PorterMovers.Reset();
	if (PorterStream)
	{
		PorterStream->SetIsRequestingUnloadAndRemoval(true);
		PorterStream = nullptr;
		bPorterReady = false;
		bPorterLoaded = false;
	}
	bHaveView = false;
	bUseFallbackWorld = false;
	bRemakeMapMissing = false;
	bPorterDressed = false;
	FogVolumes.Reset();
	const FString Asset = PictureMapAsset(Stem);
	if (!FPackageName::DoesPackageExist(Asset))
	{
		PorterMap.Reset();
		if (bRemakePicture)
		{
			bRemakeMapMissing = true;
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: remake level %s is not built"), *Asset);
		}
		else
		{
			bUseFallbackWorld = true;
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: no porter level %s"), *Asset);
		}
		return;
	}
	bool bOk = false;
	/* bInitiallyVisible defaults on. The load then draws the map from the
	   origin for the whole upload, which is the startup crystal. */
	ULevelStreamingDynamic::FLoadLevelInstanceParams Params(GetWorld(), Asset, FTransform::Identity);
	Params.bInitiallyVisible = false;
	PorterStream = ULevelStreamingDynamic::LoadLevelInstance(Params, bOk);
	if (!bOk || !PorterStream)
	{
		PorterStream = nullptr;
		PorterMap.Reset();
		if (bRemakePicture)
		{
			bRemakeMapMissing = true;
		}
		else
		{
			bUseFallbackWorld = true;
		}
		UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: %s level failed %s"), bRemakePicture ? TEXT("remake") : TEXT("porter"), *Asset);
		return;
	}
	PorterMap = Stem;
	bPorterReady = false;
	bPorterLoaded = false;
	PorterStream->SetShouldBeVisible(false);
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: loading %s level %s"), bRemakePicture ? TEXT("remake") : TEXT("porter"), *Asset);
}

void ASpikeReceiver::RevealPorter()
{
	if (!bPorterLoaded || !bHaveView || bPorterReady || !PorterStream)
	{
		return;
	}
	PorterStream->SetShouldBeVisible(true);
	bPorterReady = true;
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: %s level %s shown"), bRemakePicture ? TEXT("remake") : TEXT("porter"), *PorterMap);
}

FString ASpikeReceiver::PictureMapAsset(const FString& Stem) const
{
	const TCHAR* Root = bRemakePicture ? TEXT("/Game/Remake") : TEXT("/Game/Porter");
	return FString::Printf(TEXT("%s/%s_picture"), Root, *Stem);
}

static bool RemakePackageFor(const FString& Name, FString& OutPackage, bool& bHideFamily)
{
	bHideFamily = false;
	FString Path = Name;
	Path.ReplaceInline(TEXT("\\"), TEXT("/"));
	if (!Path.StartsWith(TEXT("models/")))
	{
		return false;
	}
	const FString Rel = Path.Mid(7);
	int32 Slash = INDEX_NONE;
	if (!Rel.FindLastChar(TEXT('/'), Slash) || Slash < 1)
	{
		return false;
	}
	const FString Dir = Rel.Left(Slash);
	const FString File = FPaths::GetBaseFilename(Rel.Mid(Slash + 1));
	if (Dir.StartsWith(TEXT("players/")))
	{
		const FString Family = FPaths::GetCleanFilename(Dir);
		const FString FamilyPkg = FString::Printf(TEXT("/Game/Remake/Models/%s/%s"), *Dir, *Family);
		if ((File == TEXT("upper") || File == TEXT("head")) && FPackageName::DoesPackageExist(FamilyPkg))
		{
			bHideFamily = true;
			return false;
		}
		if (File == TEXT("lower") && FPackageName::DoesPackageExist(FamilyPkg))
		{
			OutPackage = FamilyPkg;
			return true;
		}
	}
	const FString PartPkg = FString::Printf(TEXT("/Game/Remake/Models/%s/%s"), *Dir, *File);
	if (FPackageName::DoesPackageExist(PartPkg))
	{
		OutPackage = PartPkg;
		return true;
	}
	return false;
}

UPrimitiveComponent* ASpikeReceiver::EnsureRemakePiece(TArray<UPrimitiveComponent*>& Slots, int32 Index, UStaticMesh* StaticMesh, USkeletalMesh* SkelMesh)
{
	while (Slots.Num() <= Index)
	{
		UPrimitiveComponent* Comp = nullptr;
		if (StaticMesh)
		{
			UStaticMeshComponent* Piece = NewObject<UStaticMeshComponent>(this);
			Piece->SetStaticMesh(StaticMesh);
			Comp = Piece;
		}
		else
		{
			USkeletalMeshComponent* Piece = NewObject<USkeletalMeshComponent>(this);
			Piece->SetSkeletalMeshAsset(SkelMesh);
			Comp = Piece;
		}
		Comp->SetMobility(EComponentMobility::Movable);
		Comp->SetupAttachment(GetRootComponent());
		Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Comp->RegisterComponent();
		Comp->SetVisibility(false);
		RemakeHeld.Add(Comp);
		Slots.Add(Comp);
	}
	return Slots[Index];
}

bool ASpikeReceiver::ApplyRemakeStandIn(FSpikeMesh& Mesh)
{
	if (!bRemakePicture)
	{
		return false;
	}
	if (!Mesh.bRemakeResolved)
	{
		Mesh.bRemakeResolved = true;
		FString Package;
		bool bHideFamily = false;
		if (RemakePackageFor(Mesh.Name, Package, bHideFamily) && !Package.IsEmpty())
		{
			const FString ObjectPath = Package + TEXT(".") + FPackageName::GetShortName(Package);
			Mesh.RemakeStatic = LoadObject<UStaticMesh>(nullptr, *ObjectPath);
			if (!Mesh.RemakeStatic)
			{
				Mesh.RemakeSkel = LoadObject<USkeletalMesh>(nullptr, *ObjectPath);
			}
			if (Mesh.RemakeStatic)
			{
				RemakeAssets.Add(Mesh.RemakeStatic);
			}
			if (Mesh.RemakeSkel)
			{
				RemakeAssets.Add(Mesh.RemakeSkel);
			}
			if (Mesh.RemakeStatic || Mesh.RemakeSkel)
			{
				UE_LOG(LogTemp, Display, TEXT("ioq3 spike: remake model %s"), *ObjectPath);
			}
			else
			{
				UE_LOG(LogTemp, Warning, TEXT("ioq3 spike: remake package %s has no mesh"), *Package);
			}
		}
		Mesh.bRemakeHide = bHideFamily;
	}
	if (Mesh.bRemakeHide)
	{
		Mesh.Component->SetVisibility(false);
		Mesh.Component->SetCastHiddenShadow(false);
		if (Mesh.ViewComponent)
		{
			Mesh.ViewComponent->SetVisibility(false);
		}
		for (FMeshCopy& Copy : Mesh.Copies)
		{
			if (Copy.Component)
			{
				Copy.Component->SetVisibility(false);
				Copy.Component->SetCastHiddenShadow(false);
			}
		}
		return true;
	}
	if (!Mesh.RemakeStatic && !Mesh.RemakeSkel)
	{
		return false;
	}
	Mesh.Component->SetVisibility(false);
	Mesh.Component->SetCastHiddenShadow(false);
	if (Mesh.ViewComponent)
	{
		Mesh.ViewComponent->SetVisibility(false);
	}
	for (FMeshCopy& Copy : Mesh.Copies)
	{
		if (Copy.Component)
		{
			Copy.Component->SetVisibility(false);
			Copy.Component->SetCastHiddenShadow(false);
		}
	}
	const FSpikeEnt* ViewEnt = nullptr;
	TArray<const FSpikeEnt*> WorldHits;
	for (const FSpikeEnt& Ent : Ents)
	{
		if (Ent.Name != Mesh.Name)
		{
			continue;
		}
		if (Ent.RenderFx & RfFirstPerson)
		{
			ViewEnt = &Ent;
		}
		else
		{
			WorldHits.Add(&Ent);
		}
	}
	for (int32 Hit = 0; Hit < WorldHits.Num(); Hit++)
	{
		UPrimitiveComponent* Comp = EnsureRemakePiece(Mesh.RemakeWorld, Hit, Mesh.RemakeStatic, Mesh.RemakeSkel);
		if (!Comp)
		{
			continue;
		}
		const bool bShadowOnly = (WorldHits[Hit]->RenderFx & RfThirdPerson) != 0;
		Comp->SetWorldTransform(FTransform(EntityMatrix(*WorldHits[Hit])));
		Comp->SetCastHiddenShadow(bShadowOnly);
		Comp->SetCastShadow(true);
		Comp->SetVisibility(!bShadowOnly);
	}
	for (int32 Extra = WorldHits.Num(); Extra < Mesh.RemakeWorld.Num(); Extra++)
	{
		if (Mesh.RemakeWorld[Extra])
		{
			Mesh.RemakeWorld[Extra]->SetVisibility(false);
			Mesh.RemakeWorld[Extra]->SetCastHiddenShadow(false);
		}
	}
	if (!ViewEnt)
	{
		if (Mesh.RemakeView)
		{
			Mesh.RemakeView->SetVisibility(false);
		}
		return true;
	}
	TArray<UPrimitiveComponent*> ViewSlot;
	if (Mesh.RemakeView)
	{
		ViewSlot.Add(Mesh.RemakeView);
	}
	Mesh.RemakeView = EnsureRemakePiece(ViewSlot, 0, Mesh.RemakeStatic, Mesh.RemakeSkel);
	if (Mesh.RemakeView)
	{
		Mesh.RemakeView->SetWorldTransform(FTransform(EntityMatrix(*ViewEnt)));
		Mesh.RemakeView->SetCastShadow(false);
		Mesh.RemakeView->SetTranslucentSortPriority(100);
		Mesh.RemakeView->SetVisibility(true);
	}
	return true;
}

static bool NameHas(const FString& Name, const TCHAR* Part)
{
	return Name.ToLower().Contains(Part);
}

static UTexture* FirstTexture(const UMaterialInterface* Mat)
{
	if (!Mat)
	{
		return nullptr;
	}
	UTexture* Albedo = nullptr;
	if (Mat->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Albedo")), Albedo) && Albedo)
	{
		return Albedo;
	}
	TArray<UTexture*> Tex;
	Mat->GetUsedTextures(Tex);
	for (UTexture* Item : Tex)
	{
		if (Item)
		{
			return Item;
		}
	}
	return nullptr;
}

static bool SlotNameHas(const UMaterialInterface* Mat, const TCHAR* Part)
{
	if (!Mat)
	{
		return false;
	}
	if (NameHas(Mat->GetName(), Part))
	{
		return true;
	}
	if (UTexture* Tex = FirstTexture(Mat))
	{
		return NameHas(Tex->GetName(), Part);
	}
	return false;
}

static bool ScrollMaterialName(const UMaterialInterface* Mat)
{
	return SlotNameHas(Mat, TEXT("liquid")) || SlotNameHas(Mat, TEXT("slime")) || SlotNameHas(Mat, TEXT("water"));
}

static bool FireSheet(const UMaterialInterface* Mat, float& Scale, float& Freq)
{
	if (SlotNameHas(Mat, TEXT("skullarch_b")))
	{
		Scale = 1.5f;
		Freq = 5.6f;
		return true;
	}
	if (SlotNameHas(Mat, TEXT("killblockgeomtrn")))
	{
		Scale = 2.f;
		Freq = 1.6f;
		return true;
	}
	if (SlotNameHas(Mat, TEXT("demon_block15fx")) || SlotNameHas(Mat, TEXT("largerblock3b_ow")))
	{
		Scale = 4.f;
		Freq = 1.6f;
		return true;
	}
	return false;
}

static bool FlameSlot(const UMaterialInterface* Mat)
{
	return SlotNameHas(Mat, TEXT("flame1")) || SlotNameHas(Mat, TEXT("flame2"));
}

static bool LoadSeries(UTexture** Out, int32 Count, const TCHAR* Prefix)
{
	for (int32 i = 0; i < Count; i++)
	{
		const FString Name = FString::Printf(TEXT("%s%d"), Prefix, i + 1);
		Out[i] = LoadObject<UTexture>(nullptr, *FString::Printf(TEXT("/Game/Porter/Shared/%s.%s"), *Name, *Name));
		if (!Out[i])
		{
			return false;
		}
	}
	return true;
}

static void SetBannerWave(UMaterialInstanceDynamic* Mid, bool bTwoWaves)
{
	Mid->SetScalarParameterValue(TEXT("Amp1"), bTwoWaves ? 3.f : 0.f);
	Mid->SetScalarParameterValue(TEXT("Freq1"), 0.2f);
	Mid->SetScalarParameterValue(TEXT("Spread1"), 1.f / 30.f);
	Mid->SetScalarParameterValue(TEXT("Amp2"), 3.f);
	Mid->SetScalarParameterValue(TEXT("Freq2"), 0.7f);
	Mid->SetScalarParameterValue(TEXT("Spread2"), 0.01f);
}

static void LogSpriteUvs(UStaticMeshComponent* Mesh)
{
	UStaticMesh* Asset = Mesh->GetStaticMesh();
	const FStaticMeshRenderData* RenderData = Asset ? Asset->GetRenderData() : nullptr;
	if (!RenderData || RenderData->LODResources.Num() == 0)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: sprite uv missing render data"));
		return;
	}
	const FStaticMeshLODResources& LOD = RenderData->LODResources[0];
	const FStaticMeshVertexBuffer& VB = LOD.VertexBuffers.StaticMeshVertexBuffer;
	const FPositionVertexBuffer& Pos = LOD.VertexBuffers.PositionVertexBuffer;
	const uint32 Channels = VB.GetNumTexCoords();
	const FIndexArrayView Indices = LOD.IndexBuffer.GetArrayView();
	int32 Logged = 0;
	for (const FStaticMeshSection& Section : LOD.Sections)
	{
		if (Logged >= 2 || Section.NumTriangles < 1 || Section.FirstIndex + 2 >= (uint32)Indices.Num())
		{
			continue;
		}
		UMaterialInterface* Mat = Mesh->GetMaterial(Section.MaterialIndex);
		float Mode = 0.f;
		if (!Mat || !Mat->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("SpriteMode")), Mode) || Mode < 0.5f)
		{
			continue;
		}
		const UMaterial* Base = Mat->GetMaterial();
		const uint32 I0 = Indices[Section.FirstIndex];
		const uint32 I1 = Indices[Section.FirstIndex + 1];
		const uint32 I2 = Indices[Section.FirstIndex + 2];
		const FVector2f UV2 = Channels > 2 ? VB.GetVertexUV(I0, 2) : FVector2f::ZeroVector;
		const FVector2f UV3 = Channels > 3 ? VB.GetVertexUV(I0, 3) : FVector2f::ZeroVector;
		const FVector2f A2 = Channels > 2 ? VB.GetVertexUV(I1, 2) : FVector2f::ZeroVector;
		const FVector2f B2 = Channels > 2 ? VB.GetVertexUV(I2, 2) : FVector2f::ZeroVector;
		const FVector2f A3 = Channels > 3 ? VB.GetVertexUV(I1, 3) : FVector2f::ZeroVector;
		const FVector2f B3 = Channels > 3 ? VB.GetVertexUV(I2, 3) : FVector2f::ZeroVector;
		const FVector3f P = Pos.VertexPosition(I0);
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: sprite slot %d mode %.0f always %d eval %d ch %u tri %u"),
			Section.MaterialIndex, Mode, (Base && Base->bAlwaysEvaluateWorldPositionOffset) ? 1 : 0,
			Mesh->bEvaluateWorldPositionOffset ? 1 : 0, Channels, Section.NumTriangles);
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: sprite uv2 %.4f %.4f | %.4f %.4f | %.4f %.4f"),
			UV2.X, UV2.Y, A2.X, A2.Y, B2.X, B2.Y);
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: sprite uv3 %.4f %.4f | %.4f %.4f | %.4f %.4f pos %.1f %.1f %.1f"),
			UV3.X, UV3.Y, A3.X, A3.Y, B3.X, B3.Y, P.X, P.Y, P.Z);
		Logged++;
	}
}

void ASpikeReceiver::DressPorter(ULevel* Level)
{
	if (!Level || bPorterDressed)
	{
		return;
	}
	bPorterDressed = true;
	FogVolumes.Reset();
	int32 Scrolled = 0;
	int32 Lava = 0;
	int32 Banners = 0;
	int32 Fires = 0;
	int32 Flames = 0;
	int32 Screens = 0;
	int32 Conduits = 0;
	int32 Pools = 0;
	int32 Sprites = 0;
	UTexture* FireTex = LoadObject<UTexture>(nullptr, TEXT("/Game/Porter/Shared/T_FireGorre.T_FireGorre"));
	UTexture* DoorRing = LoadObject<UTexture>(nullptr, TEXT("/Game/Porter/Shared/T_DoorRing.T_DoorRing"));
	UTexture* FlameFrames[8];
	UTexture* LetterFrames[5];
	const bool bFlameFrames = LoadSeries(FlameFrames, 8, TEXT("T_Flame"));
	const bool bLetterFrames = LoadSeries(LetterFrames, 5, TEXT("T_Letters"));
	UTexture* Conduit2 = LoadObject<UTexture>(nullptr, TEXT("/Game/Porter/Shared/T_Conduit2.T_Conduit2"));
	UTexture* Conduit3 = LoadObject<UTexture>(nullptr, TEXT("/Game/Porter/Shared/T_Conduit3.T_Conduit3"));
	for (AActor* Actor : Level->Actors)
	{
		if (!Actor)
		{
			continue;
		}
		const FString Label = Actor->GetActorNameOrLabel();
		UStaticMeshComponent* Mesh = Actor->FindComponentByClass<UStaticMeshComponent>();
		if (!Mesh)
		{
			continue;
		}
		if (Label == TEXT("sky"))
		{
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); Slot++)
			{
				UMaterialInstanceDynamic* Mid = SpikeTex(this, TEXT("/Game/Spike/M_SkyScroll.M_SkyScroll"), FirstTexture(Mesh->GetMaterial(Slot)));
				if (Mid)
				{
					Mesh->SetMaterial(Slot, Mid);
					ModelMaterials.Add(Mid);
				}
			}
			continue;
		}
		if (Label.StartsWith(TEXT("fog")) && Label.Len() > 3 && Label.RightChop(3).IsNumeric())
		{
			FVector Origin = FVector::ZeroVector;
			FVector Extent = FVector::ZeroVector;
			Actor->GetActorBounds(false, Origin, Extent);
			FFogVolume Volume;
			Volume.Box = FBox(Origin - Extent, Origin + Extent);
			Volume.Color = FLinearColor(0.7f, 0.7f, 0.7f);
			Volume.DepthCm = 1700.f * 2.54f;
			for (const FName& Tag : Actor->Tags)
			{
				const FString Text = Tag.ToString();
				if (Text.StartsWith(TEXT("fogc:")))
				{
					TArray<FString> Parts;
					Text.RightChop(5).ParseIntoArray(Parts, TEXT(","));
					if (Parts.Num() == 3)
					{
						Volume.Color = FLinearColor(FCString::Atof(*Parts[0]), FCString::Atof(*Parts[1]), FCString::Atof(*Parts[2]));
					}
				}
				else if (Text.StartsWith(TEXT("fogd:")))
				{
					Volume.DepthCm = FCString::Atof(*Text.RightChop(5));
				}
			}
			FogVolumes.Add(Volume);
			Mesh->SetVisibility(false);
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: fog %s depth %.0f"), *Label, Volume.DepthCm);
			continue;
		}
		bool bLava = false;
		bool bWave = false;
		bool bSprite = false;
		bool bPool = false;
		for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); Slot++)
		{
			UMaterialInterface* Src = Mesh->GetMaterial(Slot);
			if (!Src)
			{
				continue;
			}
			float SpriteMode = 0.f;
			if (Src->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("SpriteMode")), SpriteMode) && SpriteMode > 0.5f)
			{
				bSprite = true;
			}
			/* lavahell is on the opaque world mesh. turb 0 .2 0 .1, not a scroll. */
			if (SlotNameHas(Src, TEXT("lava")))
			{
				UMaterialInstanceDynamic* Mid = SpikeTex(this, TEXT("/Game/Spike/M_Lava.M_Lava"), FirstTexture(Src));
				if (!Mid)
				{
					continue;
				}
				Mesh->SetMaterial(Slot, Mid);
				ModelMaterials.Add(Mid);
				bLava = true;
				Lava++;
				continue;
			}
			float FireScale = 1.f;
			float FireFreq = 1.f;
			if (FireTex && FireSheet(Src, FireScale, FireFreq))
			{
				const bool bKillDoor = DoorRing && SlotNameHas(Src, TEXT("killblockgeomtrn"));
				UMaterialInstanceDynamic* Mid = SpikeTex(
					this,
					bKillDoor ? TEXT("/Game/Spike/M_KillDoor.M_KillDoor") : TEXT("/Game/Spike/M_FireSheet.M_FireSheet"),
					FirstTexture(Src));
				if (Mid)
				{
					Mid->SetTextureParameterValue(TEXT("Fire"), FireTex);
					if (bKillDoor)
					{
						Mid->SetTextureParameterValue(TEXT("Ring"), DoorRing);
						Mid->SetTextureParameterValue(TEXT("RingB"), DoorRing);
					}
					Mid->SetScalarParameterValue(TEXT("Scale"), FireScale);
					Mid->SetScalarParameterValue(TEXT("TurbFreq"), FireFreq);
					/* The carved door's lightmap modulates the fire composite.
					   A sheet with no atlas keeps the white default. */
					float LightScale = 1.f;
					UTexture* LightTex = nullptr;
					if (Src->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("LightScale")), LightScale)
						&& Src->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Lightmap")), LightTex)
						&& LightTex)
					{
						Mid->SetTextureParameterValue(TEXT("Lightmap"), LightTex);
						Mid->SetScalarParameterValue(TEXT("LightScale"), LightScale);
					}
					Mesh->SetMaterial(Slot, Mid);
					ModelMaterials.Add(Mid);
					Fires++;
				}
				continue;
			}
			if (SlotNameHas(Src, TEXT("protobanner")) || SlotNameHas(Src, TEXT("banner_strgg")))
			{
				UMaterialInstanceDynamic* Mid = SpikeTex(this, TEXT("/Game/Spike/M_Banner.M_Banner"), FirstTexture(Src));
				if (Mid)
				{
					SetBannerWave(Mid, SlotNameHas(Src, TEXT("protobanner")));
					Mesh->SetMaterial(Slot, Mid);
					ModelMaterials.Add(Mid);
					bWave = true;
					Banners++;
				}
				continue;
			}
			if (bFlameFrames && FlameSlot(Src))
			{
				if (UMaterialInterface* Base = SpikeMat(TEXT("/Game/Spike/M_FlameAnim.M_FlameAnim")))
				{
					UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, this);
					if (Mid)
					{
						for (int32 Frame = 0; Frame < 8; Frame++)
						{
							Mid->SetTextureParameterValue(*FString::Printf(TEXT("F%d"), Frame), FlameFrames[Frame]);
						}
						Mesh->SetMaterial(Slot, Mid);
						ModelMaterials.Add(Mid);
						Flames++;
					}
				}
				continue;
			}
			if (bLetterFrames && SlotNameHas(Src, TEXT("computer_blocks17")))
			{
				UMaterialInstanceDynamic* Mid = SpikeTex(this, TEXT("/Game/Spike/M_ScreenAnim.M_ScreenAnim"), FirstTexture(Src));
				if (Mid)
				{
					for (int32 Frame = 0; Frame < 5; Frame++)
					{
						Mid->SetTextureParameterValue(*FString::Printf(TEXT("L%d"), Frame), LetterFrames[Frame]);
					}
					Mesh->SetMaterial(Slot, Mid);
					ModelMaterials.Add(Mid);
					Screens++;
				}
				continue;
			}
			/* x_conduit sits on the blend mesh. The slot texture is the base panel. */
			if (Conduit2 && Conduit3 && SlotNameHas(Src, TEXT("x_conduit")))
			{
				UMaterialInstanceDynamic* Mid = SpikeTex(this, TEXT("/Game/Spike/M_Conduit.M_Conduit"), FirstTexture(Src));
				if (Mid)
				{
					Mid->SetTextureParameterValue(TEXT("C2"), Conduit2);
					Mid->SetTextureParameterValue(TEXT("C3"), Conduit3);
					Mesh->SetMaterial(Slot, Mid);
					ModelMaterials.Add(Mid);
					Conduits++;
				}
				continue;
			}
			/* calm_poollight only. Other liquids stay on the scroll parents. */
			if (Label.Contains(TEXT("_blend")) && SlotNameHas(Src, TEXT("pool3d_5c2")))
			{
				if (UMaterialInterface* Base = SpikeMat(TEXT("/Game/Spike/M_PoolWater.M_PoolWater")))
				{
					UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, this);
					if (Mid)
					{
						Mesh->SetMaterial(Slot, Mid);
						ModelMaterials.Add(Mid);
						bPool = true;
						Pools++;
						UE_LOG(LogTemp, Display, TEXT("ioq3 spike: pool water %s"), *Src->GetName());
					}
				}
				continue;
			}
			if (!Label.Contains(TEXT("_blend")) || !ScrollMaterialName(Src))
			{
				continue;
			}
			const TCHAR* Parent = Src->GetBlendMode() == BLEND_Additive
				? TEXT("/Game/Spike/M_ScrollAdd.M_ScrollAdd")
				: TEXT("/Game/Spike/M_ScrollBlend.M_ScrollBlend");
			UMaterialInstanceDynamic* Mid = SpikeTex(this, Parent, FirstTexture(Src));
			if (!Mid)
			{
				continue;
			}
			float ScrollScale = 1.f;
			UTexture* ScrollLight = nullptr;
			if (Src->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("LightScale")), ScrollScale)
				&& Src->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Lightmap")), ScrollLight)
				&& ScrollLight)
			{
				Mid->SetTextureParameterValue(TEXT("Lightmap"), ScrollLight);
				Mid->SetScalarParameterValue(TEXT("LightScale"), ScrollScale);
			}
			Mesh->SetMaterial(Slot, Mid);
			ModelMaterials.Add(Mid);
			Scrolled++;
		}
		if (bLava || bWave || bSprite || bPool)
		{
			Mesh->SetEvaluateWorldPositionOffset(true);
			if (bSprite)
			{
				Sprites++;
				LogSpriteUvs(Mesh);
			}
		}
	}
	if (FogVolumes.Num() > 0 && Camera && !FogMaterial)
	{
		if (UMaterialInterface* Base = SpikeMat(TEXT("/Game/Spike/M_FogDistance.M_FogDistance")))
		{
			FogMaterial = UMaterialInstanceDynamic::Create(Base, this);
			Camera->PostProcessSettings.AddBlendable(FogMaterial, 0.f);
		}
	}
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: dressed fog %d scroll %d lava %d fire %d banner %d flame %d screen %d conduit %d pool %d"), FogVolumes.Num(), Scrolled, Lava, Fires, Banners, Flames, Screens, Conduits, Pools);
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: sprite wpo %d"), Sprites);
}

void ASpikeReceiver::ApplyFog()
{
	if (!Camera || !FogMaterial)
	{
		return;
	}
	// The full-screen fog pass painted every pixel, including outside the pit.
	for (FWeightedBlendable& Item : Camera->PostProcessSettings.WeightedBlendables.Array)
	{
		if (Item.Object == FogMaterial)
		{
			Item.Weight = 0.f;
		}
	}
}

static bool LevelUsesLightmap(const ULevel* Level)
{
	if (!Level)
	{
		return false;
	}
	for (AActor* Actor : Level->Actors)
	{
		if (!Actor)
		{
			continue;
		}
		TArray<UPrimitiveComponent*> Prims;
		Actor->GetComponents<UPrimitiveComponent>(Prims);
		for (UPrimitiveComponent* Prim : Prims)
		{
			if (!Prim)
			{
				continue;
			}
			for (int32 Slot = 0; Slot < Prim->GetNumMaterials(); Slot++)
			{
				const UMaterialInterface* Mat = Prim->GetMaterial(Slot);
				float Scale = 0.f;
				if (Mat && Mat->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("LightScale")), Scale))
				{
					return true;
				}
			}
		}
	}
	return false;
}

/* modelN, modelN_<section>, and the same names with _blend. model0 is the world. */
static int32 PorterLabelModel(const FString& Label)
{
	if (!Label.StartsWith(TEXT("model")) || Label.Len() <= 5 || !FChar::IsDigit(Label[5]))
	{
		return 0;
	}
	int32 Index = 5;
	int32 Model = 0;
	while (Index < Label.Len() && FChar::IsDigit(Label[Index]))
	{
		Model = Model * 10 + (Label[Index] - TEXT('0'));
		Index++;
	}
	if (Model <= 0)
	{
		return 0;
	}
	if (Index == Label.Len())
	{
		return Model;
	}
	if (Label[Index] != TEXT('_'))
	{
		return 0;
	}
	Index++;
	if (Label.Mid(Index) == TEXT("blend"))
	{
		return Model;
	}
	if (Index >= Label.Len() || !FChar::IsDigit(Label[Index]))
	{
		return 0;
	}
	while (Index < Label.Len() && FChar::IsDigit(Label[Index]))
	{
		Index++;
	}
	if (Index == Label.Len() || Label.Mid(Index) == TEXT("_blend"))
	{
		return Model;
	}
	return 0;
}

static int32 InlineStarModel(const FString& Name)
{
	if (!Name.StartsWith(TEXT("*")) || Name.Len() < 2)
	{
		return 0;
	}
	int32 Model = 0;
	for (int32 i = 1; i < Name.Len(); i++)
	{
		if (!FChar::IsDigit(Name[i]))
		{
			return 0;
		}
		Model = Model * 10 + (Name[i] - TEXT('0'));
	}
	return Model;
}

void ASpikeReceiver::UpdatePorterLevel()
{
	if (!PorterStream || bPorterLoaded)
	{
		return;
	}
	ULevel* Level = PorterStream->GetLoadedLevel();
	if (!Level)
	{
		return;
	}
	PorterMovers.Reset();
	const bool bLightmap = LevelUsesLightmap(Level);
	bool bHasSky = false;
	int32 Hidden = 0;
	for (AActor* Actor : Level->Actors)
	{
		if (!Actor)
		{
			continue;
		}
		const FString Label = Actor->GetActorNameOrLabel();
		if (Label.Contains(TEXT("sky_light")))
		{
			bHasSky = true;
		}
		/* Two directionals with the same priority print an orange warning
		   over the picture. The hall fill wins for fog and translucency.
		   Opaque surfaces still take both lights. */
		if (Label == TEXT("ioq3_fill"))
		{
			if (UDirectionalLightComponent* Fill = Actor->FindComponentByClass<UDirectionalLightComponent>())
			{
				Fill->SetForwardShadingPriority(1);
				/* Horizontal. It misses floors, so it is not the shadow light.
				   A lightmap already carries this fill, so the picture turns it off. */
				Fill->SetCastShadows(false);
				if (bLightmap)
				{
					Fill->SetIntensity(0.f);
				}
			}
		}
		/* Stair treads face up, so the horizontal hall fill misses them.
		   The downward fill lights those tops and the floors, and it is the
		   one shadow. The shell does not cast, so the ceiling does not
		   black out the room. */
		if (Label == TEXT("ioq3_fill_down"))
		{
			if (UDirectionalLightComponent* Down = Actor->FindComponentByClass<UDirectionalLightComponent>())
			{
				Down->SetForwardShadingPriority(0);
				if (bLightmap)
				{
					Down->SetIntensity(0.f);
					Down->SetCastShadows(false);
				}
				else
				{
					Down->SetIntensity(4.f);
					Down->SetCastShadows(true);
					Down->SetDynamicShadowDistanceMovableLight(16000.f);
				}
			}
		}
		if (bLightmap && Label.StartsWith(TEXT("light")) && Label.Len() > 5 && Label.Mid(5).IsNumeric())
		{
			if (UPointLightComponent* Lamp = Actor->FindComponentByClass<UPointLightComponent>())
			{
				Lamp->SetIntensity(0.f);
				Lamp->SetCastShadows(false);
			}
		}
		if (ULightComponent* Lamp = Actor->FindComponentByClass<ULightComponent>())
		{
			if (!Actor->FindComponentByClass<USkyLightComponent>())
			{
				Lamp->SetSpecularScale(0.f);
			}
		}
		/* The sky dome wraps the map. If it casts, the fill paints the
		   whole level in shadow. Fog and blends are not solid occluders.
		   model0 is one closed shell, so a directional from infinity would
		   leave every interior point in shadow. It only receives. */
		if (Label == TEXT("sky") || Label.StartsWith(TEXT("fog")) || Label.Contains(TEXT("_blend")) || Label.StartsWith(TEXT("model0")))
		{
			TArray<UPrimitiveComponent*> Prims;
			Actor->GetComponents<UPrimitiveComponent>(Prims);
			for (UPrimitiveComponent* Prim : Prims)
			{
				if (Prim)
				{
					Prim->SetCastShadow(false);
				}
			}
		}
		if (Actor->ActorHasTag(TEXT("ioq3.inline")) || (Label.StartsWith(TEXT("model")) && !Label.StartsWith(TEXT("model0"))))
		{
			Actor->SetActorHiddenInGame(true);
			Hidden++;
			const int32 Model = PorterLabelModel(Label);
			/* The blend card is the old specular mask. The solid face lives
			   on the opaque leaf, and this actor would draw the holes again. */
			UStaticMeshComponent* DoorMesh = Actor->FindComponentByClass<UStaticMeshComponent>();
			if (Model > 0 && DoorMesh && DoorMesh->GetStaticMesh() && !Label.EndsWith(TEXT("_blend")))
			{
				FPorterMover Mover;
				Mover.Actor = Actor;
				Mover.Model = Model;
				PorterMovers.Add(Mover);
			}
		}
	}
	/* An older import has no sky light. Leave the live mesh in place.
	   A remake level brings its own lights and does not need this actor. */
	if (!bHasSky && !bRemakePicture)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: porter level %s has no sky light"), *PorterMap);
		PorterMovers.Reset();
		PorterStream->SetIsRequestingUnloadAndRemoval(true);
		PorterStream = nullptr;
		PorterMap.Reset();
		bPorterReady = false;
		bUseFallbackWorld = true;
		return;
	}
	/* Real-time capture needs a sky-atmosphere material and asserts on this
	   dome. A warm baked color is the fill, and it does not print the warning. */
	for (AActor* Actor : Level->Actors)
	{
		USkyLightComponent* SkyLight = Actor ? Actor->FindComponentByClass<USkyLightComponent>() : nullptr;
		if (!SkyLight)
		{
			continue;
		}
		SkyLight->bRealTimeCapture = false;
		SkyLight->bLowerHemisphereIsBlack = true;
		SkyLight->SetIntensity(bLightmap ? 0.f : 2.f);
		SkyLight->SetLightColor(FLinearColor(1.f, 0.7f, 0.4f));
		SkyLight->MarkRenderStateDirty();
		break;
	}
	if (bLightmap)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: lightmap on, stand-in lights off"));
	}
	if (!bRemakePicture)
	{
		DressPorter(Level);
	}
	bPorterLoaded = true;
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: %s level %s loaded, hid %d movers, driving %d"),
		bRemakePicture ? TEXT("remake") : TEXT("porter"), *PorterMap, Hidden, PorterMovers.Num());
}

void ASpikeReceiver::DrawQuads(AHUD* Hud, float CanvasW, float CanvasH) const
{
	if (!Hud || CanvasW < 1.f || CanvasH < 1.f || QuadVidW < 1.f || QuadVidH < 1.f)
	{
		return;
	}
	const float ScaleX = CanvasW / QuadVidW;
	const float ScaleY = CanvasH / QuadVidH;
	for (const FSpikeQuad& Quad : Quads)
	{
		if (!Images.IsValidIndex(Quad.Handle) || !Images[Quad.Handle])
		{
			continue;
		}
		Hud->DrawTexture(
			Images[Quad.Handle],
			Quad.X * ScaleX,
			Quad.Y * ScaleY,
			Quad.W * ScaleX,
			Quad.H * ScaleY,
			Quad.S1,
			Quad.T1,
			Quad.S2 - Quad.S1,
			Quad.T2 - Quad.T1,
			Quad.Color,
			BLEND_Translucent);
	}
}

void ASpikeReceiver::ApplyLights()
{
	while (LightPool.Num() < Lights.Num())
	{
		UPointLightComponent* Bulb = NewObject<UPointLightComponent>(this);
		Bulb->SetupAttachment(GetRootComponent());
		Bulb->SetUsingAbsoluteLocation(true);
		Bulb->RegisterComponent();
		Bulb->SetMobility(EComponentMobility::Movable);
		Bulb->SetCastShadows(false);
		Bulb->SetUseInverseSquaredFalloff(false);
		Bulb->SetLightFalloffExponent(2.f);
		Bulb->SetVisibility(false);
		LightPool.Add(Bulb);
	}
	for (int32 i = 0; i < LightPool.Num(); i++)
	{
		UPointLightComponent* Bulb = LightPool[i];
		if (!Bulb)
		{
			continue;
		}
		if (!Lights.IsValidIndex(i))
		{
			Bulb->SetVisibility(false);
			continue;
		}
		const FSpikeLight& Lit = Lights[i];
		const float Bright = FMath::Max3(Lit.Color.R, Lit.Color.G, Lit.Color.B);
		Bulb->SetVisibility(true);
		Bulb->SetWorldLocation(Lit.Origin);
		Bulb->SetAttenuationRadius(FMath::Max(Lit.Radius, 16.f));
		/* Quake's intensity value is the radius. The center of the glow is a
		   tint near the hall fill, and a rocket blast is wider, not brighter.
		   Specular stays off so the steps do not sparkle. */
		Bulb->SetSpecularScale(0.f);
		Bulb->SetIntensity(FMath::Clamp(15.f * FMath::Max(Bright, 0.25f), 4.f, 20.f));
		Bulb->SetLightColor(Lit.Color);
	}
	if (!bLoggedLight && Lights.Num() > 0)
	{
		bLoggedLight = true;
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: dlight n=%d r=%.0f at %s"),
			Lights.Num(), Lights[0].Radius, *Lights[0].Origin.ToString());
	}
}

bool ASpikeReceiver::HasPorterMover(int32 Model) const
{
	for (const FPorterMover& Mover : PorterMovers)
	{
		if (Mover.Model == Model && Mover.Actor)
		{
			return true;
		}
	}
	return false;
}

void ASpikeReceiver::DrivePorterMovers()
{
	if (!bPorterReady || PorterMovers.Num() < 1)
	{
		return;
	}
	for (const FSpikeEnt& Ent : Ents)
	{
		const int32 Model = InlineStarModel(Ent.Name);
		if (Model <= 0)
		{
			continue;
		}
		const FTransform Xform(EntityMatrix(Ent));
		int32 Shown = 0;
		for (FPorterMover& Mover : PorterMovers)
		{
			if (Mover.Model != Model || !Mover.Actor)
			{
				continue;
			}
			if (!Mover.bShown)
			{
				TArray<UPrimitiveComponent*> Prims;
				Mover.Actor->GetComponents<UPrimitiveComponent>(Prims);
				for (UPrimitiveComponent* Prim : Prims)
				{
					if (Prim && Prim->Mobility != EComponentMobility::Movable)
					{
						Prim->SetMobility(EComponentMobility::Movable);
					}
				}
				Mover.Actor->SetActorHiddenInGame(false);
				Mover.bShown = true;
				Shown++;
			}
			Mover.Actor->SetActorTransform(Xform);
		}
		if (Shown > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: porter door *%d actors %d at %s"),
				Model, Shown, *Ent.Origin.ToString());
		}
	}
}

void ASpikeReceiver::ApplyFrame()
{
	for (FSpikeMesh& Mesh : Meshes)
	{
		for (FViewShell& Shell : Mesh.ViewShells)
		{
			if (Shell.Component)
			{
				Shell.Component->SetVisibility(false);
			}
		}
		if (!Mesh.Component)
		{
			continue;
		}
		/* Hold every live mesh until the textured level is up. Showing the
		   colored world during that wait is the startup glitch. */
		if (!bPorterReady && !bUseFallbackWorld && !(bRemakePicture && bRemakeMapMissing))
		{
			Mesh.Component->SetVisibility(false);
			if (Mesh.ViewComponent)
			{
				Mesh.ViewComponent->SetVisibility(false);
			}
			for (FMeshCopy& Copy : Mesh.Copies)
			{
				if (Copy.Component)
				{
					Copy.Component->SetVisibility(false);
				}
			}
			continue;
		}
		/* Remake never draws the imported BSP shell. Players and items stay. */
		if (bRemakePicture && Mesh.Name.StartsWith(TEXT("*")))
		{
			Mesh.Component->SetVisibility(false);
			Mesh.Component->SetCastHiddenShadow(false);
			if (Mesh.ViewComponent)
			{
				Mesh.ViewComponent->SetVisibility(false);
			}
			for (FMeshCopy& Copy : Mesh.Copies)
			{
				if (Copy.Component)
				{
					Copy.Component->SetVisibility(false);
					Copy.Component->SetCastHiddenShadow(false);
				}
			}
			continue;
		}
		if (Mesh.Name == TEXT("*0"))
		{
			Mesh.Component->SetWorldTransform(FTransform::Identity);
			/* The porter level is the textured world. This mesh is the fallback. */
			Mesh.Component->SetVisibility(!bPorterReady);
			continue;
		}
		/* Imported leaves already wear the door shaders. This copy is the flat stand-in. */
		const int32 DoorModel = InlineStarModel(Mesh.Name);
		if (bPorterReady && DoorModel > 0 && HasPorterMover(DoorModel))
		{
			Mesh.Component->SetVisibility(false);
			Mesh.Component->SetCastHiddenShadow(false);
			if (Mesh.ViewComponent)
			{
				Mesh.ViewComponent->SetVisibility(false);
			}
			for (FMeshCopy& Copy : Mesh.Copies)
			{
				if (Copy.Component)
				{
					Copy.Component->SetVisibility(false);
					Copy.Component->SetCastHiddenShadow(false);
				}
			}
			continue;
		}
		if (ApplyRemakeStandIn(Mesh))
		{
			continue;
		}
		const FSpikeEnt* ViewBase = nullptr;
		TArray<const FSpikeEnt*> ViewShells;
		TArray<const FSpikeEnt*> WorldBases;
		TArray<const FSpikeEnt*> WorldShells;
		for (const FSpikeEnt& Ent : Ents)
		{
			if (Ent.Name != Mesh.Name)
			{
				continue;
			}
			if (Ent.RenderFx & RfFirstPerson)
			{
				if (Ent.Shell > 0)
				{
					ViewShells.Add(&Ent);
				}
				else
				{
					ViewBase = &Ent;
				}
			}
			else if (Ent.Shell > 0)
			{
				WorldShells.Add(&Ent);
			}
			else
			{
				WorldBases.Add(&Ent);
			}
		}
		if (WorldBases.Num() < 1)
		{
			Mesh.Component->SetVisibility(false);
			Mesh.Component->SetCastHiddenShadow(false);
		}
		for (int32 Hit = 0; Hit < WorldBases.Num(); Hit++)
		{
			UProceduralMeshComponent* Comp = EnsureWorldCopy(Mesh, Hit);
			if (Hit > 0 && Mesh.Copies[Hit - 1].bPushed)
			{
				FillPartSections(Mesh, Comp, false);
				Mesh.Copies[Hit - 1].bPushed = false;
				Mesh.Copies[Hit - 1].Frame = -1;
			}
			int32& CacheFrame = Hit == 0 ? Mesh.WorldFrame : Mesh.Copies[Hit - 1].Frame;
			int32& CacheOld = Hit == 0 ? Mesh.WorldOld : Mesh.Copies[Hit - 1].OldFrame;
			float& CacheLerp = Hit == 0 ? Mesh.WorldLerp : Mesh.Copies[Hit - 1].Lerp;
			PlaceWorldCopy(Mesh, Comp, *WorldBases[Hit], CacheFrame, CacheOld, CacheLerp);
		}
		const int32 ShellSlot0 = WorldBases.Num() == 0 ? 1 : WorldBases.Num();
		for (int32 Hit = 0; Hit < WorldShells.Num(); Hit++)
		{
			const int32 Slot = ShellSlot0 + Hit;
			UProceduralMeshComponent* Comp = EnsureWorldCopy(Mesh, Slot);
			Comp->SetWorldTransform(FTransform(EntityMatrix(*WorldShells[Hit])));
			int32& CacheFrame = Mesh.Copies[Slot - 1].Frame;
			int32& CacheOld = Mesh.Copies[Slot - 1].OldFrame;
			float& CacheLerp = Mesh.Copies[Slot - 1].Lerp;
			ShowShell(Mesh, Comp, *WorldShells[Hit], CacheFrame, CacheOld, CacheLerp, Mesh.Copies[Slot - 1].bPushed, false);
		}
		const int32 UsedSlots = ShellSlot0 + WorldShells.Num();
		for (int32 Extra = WorldBases.Num() > 0 ? UsedSlots : 0; Extra <= Mesh.Copies.Num(); Extra++)
		{
			if (WorldBases.Num() < 1 && Extra == 0)
			{
				continue;
			}
			if (Extra >= UsedSlots && Extra > 0)
			{
				UProceduralMeshComponent* Comp = Mesh.Copies[Extra - 1].Component;
				if (Comp)
				{
					Comp->SetVisibility(false);
					Comp->SetCastHiddenShadow(false);
				}
			}
		}
		if (!bLoggedSarge && Mesh.Name.Contains(TEXT("sarge/lower")) && WorldBases.Num() >= 2)
		{
			bLoggedSarge = true;
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: sarge bodies %d"), WorldBases.Num());
		}
		if (ViewBase)
		{
			EnsureViewComponent(Mesh);
			if (Mesh.ViewComponent)
			{
				Mesh.ViewComponent->SetVisibility(true);
				Mesh.ViewComponent->SetWorldTransform(FTransform(EntityMatrix(*ViewBase)));
				if (IsSparkModel(Mesh.Name))
				{
					UMaterialInterface* Spark = ViewBase->Shader > 0 ? AddMaterialFor(ViewBase->Shader) : nullptr;
					if (!Spark)
					{
						Spark = Mesh.AddMaterial;
					}
					if (Spark)
					{
						Mesh.ViewComponent->SetMaterial(0, Spark);
					}
				}
				PoseComponent(Mesh, Mesh.ViewComponent, ViewBase->Frame, ViewBase->OldFrame, ViewBase->Backlerp, Mesh.ViewFrame, Mesh.ViewOld, Mesh.ViewLerp, 0.f);
				if (!bLoggedViewWeapon)
				{
					bLoggedViewWeapon = true;
					UE_LOG(LogTemp, Display, TEXT("ioq3 spike: view weapon %s"), *Mesh.Name);
				}
			}
		}
		else if (Mesh.ViewComponent)
		{
			Mesh.ViewComponent->SetVisibility(false);
		}
		for (int32 Hit = 0; Hit < ViewShells.Num(); Hit++)
		{
			while (Mesh.ViewShells.Num() <= Hit)
			{
				FViewShell Created;
				Created.Component = NewObject<UProceduralMeshComponent>(this);
				Created.Component->SetupAttachment(GetRootComponent());
				Created.Component->RegisterComponent();
				Created.Component->SetCastShadow(false);
				Created.Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Created.Component->SetTranslucentSortPriority(120);
				Created.Component->SetVisibility(false);
				if (Mesh.Parts.Num() > 0)
				{
					FillPartSections(Mesh, Created.Component, true);
				}
				else if (Mesh.Vertices.Num() > 0)
				{
					TArray<FProcMeshTangent> Tangents;
					TArray<FLinearColor> Colors;
					Colors.Init(FLinearColor::White, Mesh.Vertices.Num());
					Created.Component->CreateMeshSection_LinearColor(0, Mesh.Vertices, Mesh.Indices, Mesh.Normals, Mesh.UVs, Colors, Tangents, false);
				}
				Mesh.ViewShells.Add(Created);
			}
			FViewShell& Slot = Mesh.ViewShells[Hit];
			if (!Slot.Component)
			{
				continue;
			}
			Slot.Component->SetWorldTransform(FTransform(EntityMatrix(*ViewShells[Hit])));
			ShowShell(Mesh, Slot.Component, *ViewShells[Hit], Slot.Frame, Slot.OldFrame, Slot.Lerp, Slot.bPushed, true);
			if (!bLoggedShell)
			{
				bLoggedShell = true;
				UE_LOG(LogTemp, Display, TEXT("ioq3 spike: weapon shell %d %s"), ViewShells[Hit]->Shell, *Mesh.Name);
			}
		}
	}
	ApplyLights();
	ApplyFx();
	const FRotator ViewRotation = FRotationMatrix::MakeFromXZ(CamForward, CamUp).Rotator();
	if (Camera)
	{
		Camera->SetWorldLocation(CamOrigin);
		Camera->SetWorldRotation(ViewRotation);
		Camera->SetFieldOfView(FovX);
		ApplyFog();
	}
	if (APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
	{
		PC->bAutoManageActiveCameraTarget = false;
		if (PC->GetViewTarget() != this)
		{
			PC->SetViewTarget(this);
		}
	}
	if (!bLoggedFrame || !LoggedCamOrigin.Equals(CamOrigin, 32.f))
	{
		const AActor* ViewTarget = nullptr;
		if (const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
		{
			ViewTarget = PC->GetViewTarget();
		}
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: frame cam %s fwd %s fov %.1f ents %d lights %d view %s"),
			*CamOrigin.ToString(), *CamForward.ToString(), FovX, Ents.Num(), Lights.Num(),
			ViewTarget == this ? TEXT("receiver") : TEXT("other"));
		LoggedCamOrigin = CamOrigin;
		bLoggedFrame = true;
	}
	/* The first frame only places the camera. Showing the map on that same
	   frame still renders the origin view, which is inside the mesh. */
	const bool bViewWasReady = bHaveView;
	bHaveView = true;
	if (bViewWasReady)
	{
		RevealPorter();
	}
	DrivePorterMovers();
	for (const FSpikeEnt& Ent : Ents)
	{
		if (Ent.Name == TEXT("*1"))
		{
			if (!bLoggedDoor || !LoggedDoorOrigin.Equals(Ent.Origin, 8.f))
			{
				UE_LOG(LogTemp, Display, TEXT("ioq3 spike: door *1 at %s"), *Ent.Origin.ToString());
				LoggedDoorOrigin = Ent.Origin;
				bLoggedDoor = true;
			}
		}
	}
}

/* Same values as code/client/keycodes.h. This file cannot include that header. */
enum
{
	QK_COMMAND = 128,
	QK_CAPSLOCK = 129,
	QK_PAUSE = 131,
	QK_UPARROW = 132,
	QK_DOWNARROW = 133,
	QK_LEFTARROW = 134,
	QK_RIGHTARROW = 135,
	QK_INS = 139,
	QK_DEL = 140,
	QK_PGDN = 141,
	QK_PGUP = 142,
	QK_HOME = 143,
	QK_END = 144,
	QK_F1 = 145,
	QK_KP_HOME = 160,
	QK_KP_UPARROW = 161,
	QK_KP_PGUP = 162,
	QK_KP_LEFTARROW = 163,
	QK_KP_5 = 164,
	QK_KP_RIGHTARROW = 165,
	QK_KP_END = 166,
	QK_KP_DOWNARROW = 167,
	QK_KP_PGDN = 168,
	QK_KP_ENTER = 169,
	QK_KP_INS = 170,
	QK_KP_DEL = 171,
	QK_KP_SLASH = 172,
	QK_KP_MINUS = 173,
	QK_KP_PLUS = 174,
	QK_KP_NUMLOCK = 175,
	QK_KP_STAR = 176,
	QK_MOUSE1 = 178,
	QK_MOUSE4 = 181,
	QK_MOUSE5 = 182,
	QK_MWHEELDOWN = 183,
	QK_MWHEELUP = 184,
	QK_SCROLLOCK = 335,
	QK_PAD0_A = 340,
	QK_PAD0_B = 341,
	QK_PAD0_X = 342,
	QK_PAD0_Y = 343,
	QK_PAD0_BACK = 344,
	QK_PAD0_START = 346,
	QK_PAD0_LEFTSTICK_CLICK = 347,
	QK_PAD0_RIGHTSTICK_CLICK = 348,
	QK_PAD0_LEFTSHOULDER = 349,
	QK_PAD0_RIGHTSHOULDER = 350,
	QK_PAD0_DPAD_UP = 351,
	QK_PAD0_DPAD_DOWN = 352,
	QK_PAD0_DPAD_LEFT = 353,
	QK_PAD0_DPAD_RIGHT = 354,
	QK_PAD0_LEFTSTICK_LEFT = 355,
	QK_PAD0_LEFTSTICK_RIGHT = 356,
	QK_PAD0_LEFTSTICK_UP = 357,
	QK_PAD0_LEFTSTICK_DOWN = 358,
	QK_PAD0_RIGHTSTICK_LEFT = 359,
	QK_PAD0_RIGHTSTICK_RIGHT = 360,
	QK_PAD0_RIGHTSTICK_UP = 361,
	QK_PAD0_RIGHTSTICK_DOWN = 362,
	QK_PAD0_LEFTTRIGGER = 363,
	QK_PAD0_RIGHTTRIGGER = 364,
	QK_CONSOLE = 371
};

/* Quake wants the typed glyph already shifted. Ctrl+letter is the control code. */
static int32 SpikeTypedChar(int32 Code, bool bShift, bool bCaps, bool bCtrl, bool bRaw)
{
	if (Code <= 0 || bRaw)
	{
		return Code;
	}
	if (bCtrl && Code >= 'a' && Code <= 'z')
	{
		return Code - 'a' + 1;
	}
	bool bUpper = bShift;
	if (bCaps && Code >= 'a' && Code <= 'z')
	{
		bUpper = !bUpper;
	}
	if (!bUpper)
	{
		return Code;
	}
	if (Code >= 'a' && Code <= 'z')
	{
		return Code - 'a' + 'A';
	}
	switch (Code)
	{
	case '1': return '!';
	case '2': return '@';
	case '3': return '#';
	case '4': return '$';
	case '5': return '%';
	case '6': return '^';
	case '7': return '&';
	case '8': return '*';
	case '9': return '(';
	case '0': return ')';
	case '-': return '_';
	case '=': return '+';
	case '[': return '{';
	case ']': return '}';
	case '\\': return '|';
	case ';': return ':';
	case '\'': return '"';
	case ',': return '<';
	case '.': return '>';
	case '/': return '?';
	default: return Code;
	}
}

void ASpikeReceiver::InstallWatches()
{
	const FKey Letters[] = {
		EKeys::A, EKeys::B, EKeys::C, EKeys::D, EKeys::E, EKeys::F, EKeys::G, EKeys::H,
		EKeys::I, EKeys::J, EKeys::K, EKeys::L, EKeys::M, EKeys::N, EKeys::O, EKeys::P,
		EKeys::Q, EKeys::R, EKeys::S, EKeys::T, EKeys::U, EKeys::V, EKeys::W, EKeys::X,
		EKeys::Y, EKeys::Z
	};
	for (int32 i = 0; i < UE_ARRAY_COUNT(Letters); ++i)
	{
		AddWatch(Letters[i], 'a' + i, 'a' + i);
	}
	const FKey Digits[] = {
		EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four,
		EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine
	};
	for (int32 i = 0; i < UE_ARRAY_COUNT(Digits); ++i)
	{
		AddWatch(Digits[i], '0' + i, '0' + i);
	}
	const FKey Functions[] = {
		EKeys::F1, EKeys::F2, EKeys::F3, EKeys::F4, EKeys::F5, EKeys::F6,
		EKeys::F7, EKeys::F8, EKeys::F9, EKeys::F10, EKeys::F11, EKeys::F12
	};
	for (int32 i = 0; i < UE_ARRAY_COUNT(Functions); ++i)
	{
		AddWatch(Functions[i], QK_F1 + i, 0);
	}

	AddWatch(EKeys::SpaceBar, ' ', ' ');
	AddWatch(EKeys::Tab, '\t', 0);
	AddWatch(EKeys::Enter, '\r', '\r');
	AddWatch(EKeys::Escape, 27, 0);
	/* Field_KeyDownEvent ignores K_BACKSPACE. SDL also queues char 8 (ctrl-h),
	   which is what Field_CharEvent deletes. */
	AddWatch(EKeys::BackSpace, 127, 8);
	AddWatch(EKeys::CapsLock, QK_CAPSLOCK, 0);
	AddWatch(EKeys::Pause, QK_PAUSE, 0);
	AddWatch(EKeys::ScrollLock, QK_SCROLLOCK, 0);
	AddWatch(EKeys::Insert, QK_INS, 0);
	AddWatch(EKeys::Delete, QK_DEL, 0);
	AddWatch(EKeys::Home, QK_HOME, 0);
	AddWatch(EKeys::End, QK_END, 0);
	AddWatch(EKeys::PageUp, QK_PGUP, 0);
	AddWatch(EKeys::PageDown, QK_PGDN, 0);
	AddWatch(EKeys::Up, QK_UPARROW, 0);
	AddWatch(EKeys::Down, QK_DOWNARROW, 0);
	AddWatch(EKeys::Left, QK_LEFTARROW, 0);
	AddWatch(EKeys::Right, QK_RIGHTARROW, 0);

	AddWatch(EKeys::Semicolon, ';', ';');
	AddWatch(EKeys::Equals, '=', '=');
	AddWatch(EKeys::Comma, ',', ',');
	AddWatch(EKeys::Hyphen, '-', '-');
	AddWatch(EKeys::Underscore, '_', '_');
	AddWatch(EKeys::Period, '.', '.');
	AddWatch(EKeys::Slash, '/', '/');
	AddWatch(EKeys::LeftBracket, '[', '[');
	AddWatch(EKeys::Backslash, '\\', '\\');
	AddWatch(EKeys::RightBracket, ']', ']');
	AddWatch(EKeys::Apostrophe, '\'', '\'');
	AddWatch(EKeys::Quote, '"', '"');
	AddWatch(EKeys::Ampersand, '&', '&');
	AddWatch(EKeys::Asterix, '*', '*');
	AddWatch(EKeys::Caret, '^', '^');
	AddWatch(EKeys::Colon, ':', ':');
	AddWatch(EKeys::Dollar, '$', '$');
	AddWatch(EKeys::Exclamation, '!', '!');
	AddWatch(EKeys::LeftParantheses, '(', '(');
	AddWatch(EKeys::RightParantheses, ')', ')');
	/* 371 is K_CONSOLE. No character: the toggle would otherwise type a backtick. */
	AddWatch(EKeys::Tilde, QK_CONSOLE, 0);

	AddWatch(EKeys::NumPadZero, QK_KP_INS, '0', true);
	AddWatch(EKeys::NumPadOne, QK_KP_END, '1', true);
	AddWatch(EKeys::NumPadTwo, QK_KP_DOWNARROW, '2', true);
	AddWatch(EKeys::NumPadThree, QK_KP_PGDN, '3', true);
	AddWatch(EKeys::NumPadFour, QK_KP_LEFTARROW, '4', true);
	AddWatch(EKeys::NumPadFive, QK_KP_5, '5', true);
	AddWatch(EKeys::NumPadSix, QK_KP_RIGHTARROW, '6', true);
	AddWatch(EKeys::NumPadSeven, QK_KP_HOME, '7', true);
	AddWatch(EKeys::NumPadEight, QK_KP_UPARROW, '8', true);
	AddWatch(EKeys::NumPadNine, QK_KP_PGUP, '9', true);
	AddWatch(EKeys::Multiply, QK_KP_STAR, '*', true);
	AddWatch(EKeys::Add, QK_KP_PLUS, '+', true);
	AddWatch(EKeys::Subtract, QK_KP_MINUS, '-', true);
	AddWatch(EKeys::Decimal, QK_KP_DEL, '.', true);
	AddWatch(EKeys::Divide, QK_KP_SLASH, '/', true);
	AddWatch(EKeys::NumLock, QK_KP_NUMLOCK, 0);

	AddWatch(EKeys::LeftMouseButton, QK_MOUSE1, 0);
	AddWatch(EKeys::RightMouseButton, QK_MOUSE1 + 1, 0);
	AddWatch(EKeys::MiddleMouseButton, QK_MOUSE1 + 2, 0);
	AddWatch(EKeys::ThumbMouseButton, QK_MOUSE4, 0);
	AddWatch(EKeys::ThumbMouseButton2, QK_MOUSE5, 0);

	AddWatch(EKeys::Gamepad_FaceButton_Bottom, QK_PAD0_A, 0);
	AddWatch(EKeys::Gamepad_FaceButton_Right, QK_PAD0_B, 0);
	AddWatch(EKeys::Gamepad_FaceButton_Left, QK_PAD0_X, 0);
	AddWatch(EKeys::Gamepad_FaceButton_Top, QK_PAD0_Y, 0);
	AddWatch(EKeys::Gamepad_Special_Left, QK_PAD0_BACK, 0);
	AddWatch(EKeys::Gamepad_Special_Right, QK_PAD0_START, 0);
	AddWatch(EKeys::Gamepad_LeftThumbstick, QK_PAD0_LEFTSTICK_CLICK, 0);
	AddWatch(EKeys::Gamepad_RightThumbstick, QK_PAD0_RIGHTSTICK_CLICK, 0);
	AddWatch(EKeys::Gamepad_LeftShoulder, QK_PAD0_LEFTSHOULDER, 0);
	AddWatch(EKeys::Gamepad_RightShoulder, QK_PAD0_RIGHTSHOULDER, 0);
	AddWatch(EKeys::Gamepad_DPad_Up, QK_PAD0_DPAD_UP, 0);
	AddWatch(EKeys::Gamepad_DPad_Down, QK_PAD0_DPAD_DOWN, 0);
	AddWatch(EKeys::Gamepad_DPad_Left, QK_PAD0_DPAD_LEFT, 0);
	AddWatch(EKeys::Gamepad_DPad_Right, QK_PAD0_DPAD_RIGHT, 0);
	AddWatch(EKeys::Gamepad_LeftStick_Left, QK_PAD0_LEFTSTICK_LEFT, 0);
	AddWatch(EKeys::Gamepad_LeftStick_Right, QK_PAD0_LEFTSTICK_RIGHT, 0);
	AddWatch(EKeys::Gamepad_LeftStick_Up, QK_PAD0_LEFTSTICK_UP, 0);
	AddWatch(EKeys::Gamepad_LeftStick_Down, QK_PAD0_LEFTSTICK_DOWN, 0);
	AddWatch(EKeys::Gamepad_RightStick_Left, QK_PAD0_RIGHTSTICK_LEFT, 0);
	AddWatch(EKeys::Gamepad_RightStick_Right, QK_PAD0_RIGHTSTICK_RIGHT, 0);
	AddWatch(EKeys::Gamepad_RightStick_Up, QK_PAD0_RIGHTSTICK_UP, 0);
	AddWatch(EKeys::Gamepad_RightStick_Down, QK_PAD0_RIGHTSTICK_DOWN, 0);
	AddWatch(EKeys::Gamepad_LeftTrigger, QK_PAD0_LEFTTRIGGER, 0);
	AddWatch(EKeys::Gamepad_RightTrigger, QK_PAD0_RIGHTTRIGGER, 0);

	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: forwarding %d keys"), WatchKeys.Num());
}

void ASpikeReceiver::AddWatch(const FKey& Key, int32 Quake, int32 Char, bool bRaw)
{
	FWatchKey Watch;
	Watch.Key = Key;
	Watch.Quake = Quake;
	Watch.Char = Char;
	Watch.bRaw = bRaw;
	WatchKeys.Add(Watch);
}

void ASpikeReceiver::ResetKeys()
{
	bShiftDown = false;
	bCtrlDown = false;
	bAltDown = false;
	bCommandDown = false;
	bCapsOn = false;
	MouseWarmup = 0;
	for (FWatchKey& Watch : WatchKeys)
	{
		Watch.bDown = false;
	}
}

void ASpikeReceiver::SendRaw(const uint8* Payload, int32 Len)
{
	if (!ClientSocket || !Payload || Len <= 0)
	{
		return;
	}
	TArray<uint8> Buf;
	Buf.SetNumUninitialized(4 + Len);
	Buf[0] = (uint8)(Len & 255);
	Buf[1] = (uint8)((Len >> 8) & 255);
	Buf[2] = (uint8)((Len >> 16) & 255);
	Buf[3] = (uint8)((Len >> 24) & 255);
	FMemory::Memcpy(Buf.GetData() + 4, Payload, (SIZE_T)Len);
	int32 Sent = 0;
	ClientSocket->Send(Buf.GetData(), Buf.Num(), Sent);
}

void ASpikeReceiver::SendKey(int32 Key, bool bDown)
{
	uint8 Payload[8] = {};
	Payload[0] = 4;
	Payload[4] = 1;
	Payload[5] = (uint8)(Key & 255);
	Payload[6] = (uint8)((Key >> 8) & 255);
	Payload[7] = bDown ? 1 : 0;
	SendRaw(Payload, 8);
}

void ASpikeReceiver::SendMouse(int32 DX, int32 DY)
{
	if (DX == 0 && DY == 0)
	{
		return;
	}
	DX = FMath::Clamp(DX, -32768, 32767);
	DY = FMath::Clamp(DY, -32768, 32767);
	const uint16 UX = (uint16)(int16)DX;
	const uint16 UY = (uint16)(int16)DY;
	uint8 Payload[9] = {};
	Payload[0] = 4;
	Payload[4] = 2;
	Payload[5] = (uint8)(UX & 255);
	Payload[6] = (uint8)((UX >> 8) & 255);
	Payload[7] = (uint8)(UY & 255);
	Payload[8] = (uint8)((UY >> 8) & 255);
	SendRaw(Payload, 9);
}

void ASpikeReceiver::SendChar(int32 Code)
{
	if (Code <= 0)
	{
		return;
	}
	uint8 Payload[7] = {};
	Payload[0] = 4;
	Payload[4] = 3;
	Payload[5] = (uint8)(Code & 255);
	Payload[6] = (uint8)((Code >> 8) & 255);
	SendRaw(Payload, 7);
}

void ASpikeReceiver::CaptureInput()
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC || bInputReady)
	{
		return;
	}
	FInputModeGameOnly Mode;
	Mode.SetConsumeCaptureMouseDown(true);
	PC->SetInputMode(Mode);
	PC->bShowMouseCursor = false;
	if (UGameViewportClient* Viewport = World->GetGameViewport())
	{
		Viewport->SetMouseCaptureMode(EMouseCaptureMode::CapturePermanently_IncludingInitialMouseDown);
		Viewport->SetHideCursorDuringCapture(true);
		Viewport->SetMouseLockMode(EMouseLockMode::LockOnCapture);
	}
	if (!PC->PlayerInput)
	{
		return;
	}
	FInputAxisProperties Props;
	if (PC->PlayerInput->GetAxisProperties(EKeys::MouseX, Props))
	{
		Props.Sensitivity = 1.f;
		Props.Exponent = 1.f;
		Props.bInvert = false;
		PC->PlayerInput->SetAxisProperties(EKeys::MouseX, Props);
	}
	if (PC->PlayerInput->GetAxisProperties(EKeys::MouseY, Props))
	{
		Props.Sensitivity = 1.f;
		Props.Exponent = 1.f;
		Props.bInvert = false;
		PC->PlayerInput->SetAxisProperties(EKeys::MouseY, Props);
	}
	bInputReady = true;
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: mouse and keys in this window"));
}

void ASpikeReceiver::SendInput()
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC || !ClientSocket)
	{
		return;
	}

	auto Edge = [this](bool bNow, bool& bWas, int32 Key, int32 CharCode, bool bRawChar)
	{
		if (bNow == bWas)
		{
			return;
		}
		if (bNow && !bWas && Key == QK_CAPSLOCK)
		{
			bCapsOn = !bCapsOn;
		}
		SendKey(Key, bNow);
		if (bNow && CharCode > 0)
		{
			SendChar(SpikeTypedChar(CharCode, bShiftDown, bCapsOn, bCtrlDown, bRawChar));
		}
		bWas = bNow;
	};

	const bool bShift = PC->IsInputKeyDown(EKeys::LeftShift) || PC->IsInputKeyDown(EKeys::RightShift);
	const bool bCtrl = PC->IsInputKeyDown(EKeys::LeftControl) || PC->IsInputKeyDown(EKeys::RightControl);
	const bool bAlt = PC->IsInputKeyDown(EKeys::LeftAlt) || PC->IsInputKeyDown(EKeys::RightAlt);
	const bool bCommand = PC->IsInputKeyDown(EKeys::LeftCommand) || PC->IsInputKeyDown(EKeys::RightCommand);
	/* Left and right stay one Quake key, so releasing one side while the other is held does not lift it. */
	Edge(bShift, bShiftDown, 138, 0, false);
	Edge(bCtrl, bCtrlDown, 137, 0, false);
	Edge(bAlt, bAltDown, 136, 0, false);
	Edge(bCommand, bCommandDown, QK_COMMAND, 0, false);
	for (FWatchKey& Watch : WatchKeys)
	{
		Edge(PC->IsInputKeyDown(Watch.Key), Watch.bDown, Watch.Quake, Watch.Char, Watch.bRaw);
	}
	if (PC->WasInputKeyJustPressed(EKeys::MouseScrollUp))
	{
		SendKey(QK_MWHEELUP, true);
		SendKey(QK_MWHEELUP, false);
	}
	if (PC->WasInputKeyJustPressed(EKeys::MouseScrollDown))
	{
		SendKey(QK_MWHEELDOWN, true);
		SendKey(QK_MWHEELDOWN, false);
	}

	float DX = 0.f;
	float DY = 0.f;
	PC->GetInputMouseDelta(DX, DY);
	/* The capture recenter and a window move dump a huge delta on the first
	   ticks. Drain those, then cap one frame so a focus jump cannot flip the
	   view to the ceiling. */
	if (MouseWarmup < 8)
	{
		MouseWarmup++;
		return;
	}
	DX = FMath::Clamp(DX, -150.f, 150.f);
	DY = FMath::Clamp(DY, -150.f, 150.f);
	/* The viewport's Y is positive when the cursor moves up. Quake adds a
	   positive sample to pitch, and positive pitch looks down, so negate Y.
	   X is passed through. */
	SendMouse(FMath::RoundToInt(DX), FMath::RoundToInt(-DY));
}

void ASpikeReceiver::DropClient()
{
	if (ClientSocket)
	{
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(ClientSocket);
		ClientSocket = nullptr;
	}
	Inbox.Reset();
	ResetKeys();
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: renderer disconnected"));
}

void ASpikeReceiver::Poll()
{
	if (!ListenSocket)
	{
		return;
	}
	if (ClientSocket)
	{
		/* A closed peer stays readable with no payload. HasPendingData stays
		   false in that case, so the listen socket would never accept again. */
		/* UE's stream Recv returns true with 0 bytes on WOULDBLOCK, and false
		   when the peer has closed. A zero-byte success is an idle socket. */
		uint8 Probe = 0;
		int32 Peeked = 0;
		const bool bOpen = ClientSocket->Recv(&Probe, 1, Peeked, ESocketReceiveFlags::Peek);
		if (!bOpen)
		{
			DropClient();
		}
	}
	if (!ClientSocket)
	{
		bool bPending = false;
		if (!ListenSocket->HasPendingConnection(bPending) || !bPending)
		{
			return;
		}
		ClientSocket = ListenSocket->Accept(TEXT("Ioq3SpikeClient"));
		if (!ClientSocket)
		{
			return;
		}
		ClientSocket->SetNonBlocking(true);
		Inbox.Reset();
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: renderer connected"));
	}

	uint32 Pending = 0;
	if (!ClientSocket->HasPendingData(Pending) || Pending == 0)
	{
		return;
	}
	const int32 Start = Inbox.Num();
	Inbox.AddUninitialized((int32)Pending);
	int32 Read = 0;
	if (!ClientSocket->Recv(Inbox.GetData() + Start, (int32)Pending, Read) || Read <= 0)
	{
		DropClient();
		return;
	}
	if (Read < (int32)Pending)
	{
		Inbox.SetNum(Start + Read);
	}

	while (Inbox.Num() >= 4)
	{
		const uint32 Need = (uint32)Inbox[0] | ((uint32)Inbox[1] << 8) | ((uint32)Inbox[2] << 16) | ((uint32)Inbox[3] << 24);
		if (Need > 64u * 1024u * 1024u)
		{
			DropClient();
			return;
		}
		if ((uint32)Inbox.Num() < 4u + Need)
		{
			break;
		}
		Consume(Inbox.GetData() + 4, (int32)Need);
		Inbox.RemoveAt(0, (int32)(4 + Need), EAllowShrinking::No);
	}
}

static void WriteViewportStill()
{
	/* The picture writes its own view. This is not a desktop grab.
	   A request file holds the png path. The engine saves that file name. */
	static int32 WarmFrames = 0;
	if (FScreenshotRequest::IsScreenshotRequested())
	{
		return;
	}
	const FString Request = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("TEMP")), TEXT("ioq3-spike\\still.request"));
	if (!FPaths::FileExists(Request))
	{
		WarmFrames = 0;
		return;
	}
	WarmFrames++;
	if (WarmFrames < 15)
	{
		return;
	}
	FString Path;
	if (!FFileHelper::LoadFileToString(Path, *Request))
	{
		return;
	}
	Path.TrimStartAndEndInline();
	if (Path.IsEmpty())
	{
		return;
	}
	WarmFrames = 0;
	const FString Name = FPaths::GetCleanFilename(Path);
	FScreenshotRequest::RequestScreenshot(Name, false, false);
	IFileManager::Get().Delete(*Request);
	UE_LOG(LogTemp, Display, TEXT("ioq3 spike: still %s"), *Name);
}

void ASpikeReceiver::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	static double FpsWindow = 0.0;
	static int32 FpsFrames = 0;
	FpsWindow += DeltaSeconds;
	FpsFrames++;
	if (FpsWindow >= 2.0)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: fps %.0f"), FpsFrames / FpsWindow);
		FpsWindow = 0.0;
		FpsFrames = 0;
	}
	Poll();
	UpdatePorterLevel();
	if (bPorterReady || Quads.Num() > 0)
	{
		WriteViewportStill();
	}
	CaptureInput();
	SendInput();
}
