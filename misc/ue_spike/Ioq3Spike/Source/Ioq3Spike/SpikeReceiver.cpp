#include "SpikeReceiver.h"

#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMeshActor.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"

namespace
{
	constexpr int32 SpikePort = 27971;
	constexpr uint32 MsgHello = 1;
	constexpr uint32 MsgMesh = 2;
	constexpr uint32 MsgFrame = 3;
	constexpr int32 NameMax = 64;

	void FinishUnlit(UMaterial* Material, UMaterialExpression* Emissive)
	{
		Material->MaterialDomain = MD_Surface;
		Material->BlendMode = BLEND_Opaque;
		Material->SetShadingModel(MSM_Unlit);
		Material->TwoSided = true;
		Emissive->Material = Material;
		Material->GetExpressionCollection().AddExpression(Emissive);
		if (UMaterialEditorOnlyData* EditorData = Material->GetEditorOnlyData())
		{
			EditorData->EmissiveColor.Connect(0, Emissive);
		}
		Material->UpdateCachedExpressionData();
		Material->ForceRecompileForRendering();
	}

	UMaterial* MakeUnlitColor(UObject* Outer, const FName Name, const FLinearColor Color)
	{
		UMaterial* Material = NewObject<UMaterial>(Outer, Name, RF_Transient);
		UMaterialExpressionConstant3Vector* Constant = NewObject<UMaterialExpressionConstant3Vector>(Material);
		Constant->Constant = Color;
		FinishUnlit(Material, Constant);
		return Material;
	}

	UMaterial* MakeUnlitVertexColor(UObject* Outer, const FName Name)
	{
		UMaterial* Material = NewObject<UMaterial>(Outer, Name, RF_Transient);
		UMaterialExpressionVertexColor* VertexColor = NewObject<UMaterialExpressionVertexColor>(Material);
		FinishUnlit(Material, VertexColor);
		return Material;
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

void ASpikeReceiver::BeginPlay()
{
	Super::BeginPlay();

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
	}

	/* Lit materials stay black here: auto exposure is off and the Entry map's
	   lights do not reach the converted Quake geometry. */
	/* Vertex color, not one flat gray. Same-color walls hide every edge, so the
	   world tint follows the face normal and the room shape stays readable. */
	WorldMaterial = MakeUnlitVertexColor(this, TEXT("SpikeWorld"));
	DoorMaterial = MakeUnlitColor(this, TEXT("SpikeDoor"), FLinearColor(0.88f, 0.25f, 0.25f));
	PlayerMaterial = MakeUnlitColor(this, TEXT("SpikePlayer"), FLinearColor(0.19f, 0.75f, 0.38f));
	bUnlitPicture = WorldMaterial && DoorMaterial && PlayerMaterial
		&& WorldMaterial->GetMaterial() && WorldMaterial->GetMaterial()->GetShadingModels().HasShadingModel(MSM_Unlit);
	if (bUnlitPicture)
	{
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: unlit picture materials"));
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
	}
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

void ASpikeReceiver::BuildMesh(FSpikeMesh& Mesh)
{
	if (!Mesh.Component)
	{
		Mesh.Component = NewObject<UProceduralMeshComponent>(this);
		Mesh.Component->SetupAttachment(GetRootComponent());
		Mesh.Component->RegisterComponent();
	}
	TArray<FProcMeshTangent> Tangents;
	TArray<FLinearColor> Colors;
	Colors.Reserve(Mesh.Vertices.Num());
	const bool bDoor = Mesh.Name.StartsWith(TEXT("*")) && Mesh.Name != TEXT("*0");
	const bool bPlayer = Mesh.Name.Contains(TEXT("players"));
	for (int32 i = 0; i < Mesh.Vertices.Num(); i++)
	{
		if (bDoor)
		{
			Colors.Add(FLinearColor(0.88f, 0.25f, 0.25f));
		}
		else if (bPlayer)
		{
			Colors.Add(FLinearColor(0.19f, 0.75f, 0.38f));
		}
		else
		{
			const FVector N = Mesh.Normals.IsValidIndex(i) ? Mesh.Normals[i].GetSafeNormal() : FVector::UpVector;
			Colors.Add(FLinearColor(
				0.22f + 0.70f * FMath::Abs((float)N.X),
				0.22f + 0.70f * FMath::Abs((float)N.Y),
				0.22f + 0.70f * FMath::Abs((float)N.Z)));
		}
	}
	UMaterialInterface* Mat = WorldMaterial;
	if (Mesh.Name.StartsWith(TEXT("*")) && Mesh.Name != TEXT("*0"))
	{
		Mat = DoorMaterial;
	}
	else if (Mesh.Name.Contains(TEXT("players")))
	{
		Mat = PlayerMaterial;
	}
	Mesh.Component->CreateMeshSection_LinearColor(0, Mesh.Vertices, Mesh.Indices, Mesh.Normals, Mesh.UVs, Colors, Tangents, false);
	if (Mat)
	{
		Mesh.Component->SetMaterial(0, Mat);
	}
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
		if (Ok)
		{
			BuildMesh(*Slot);
			UE_LOG(LogTemp, Display, TEXT("ioq3 spike: mesh %s  %d verts"), *Name, Slot->Vertices.Num());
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
		if (!Ok || NameLen > NameMax || P + NameLen + 68 > End)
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
		ReadU32(P, End, Ok);
		ReadU32(P, End, Ok);
		ReadF32(P, End, Ok);
		ReadU32(P, End, Ok);
		ReadU32(P, End, Ok);
		if (!Ok)
		{
			return;
		}
		Next.Add(MoveTemp(Ent));
	}
	CamOrigin = ConvertPoint(Ox, Oy, Oz, Scale);
	CamForward = ConvertDir(Axis[0], Axis[1], Axis[2]).GetSafeNormal();
	CamUp = ConvertDir(Axis[6], Axis[7], Axis[8]).GetSafeNormal();
	if (PacketFovX > 1.f && PacketFovX < 170.f)
	{
		FovX = PacketFovX;
	}
	Ents = MoveTemp(Next);
	ApplyFrame();
}

void ASpikeReceiver::ApplyFrame()
{
	for (FSpikeMesh& Mesh : Meshes)
	{
		if (!Mesh.Component)
		{
			continue;
		}
		if (Mesh.Name == TEXT("*0"))
		{
			Mesh.Component->SetWorldTransform(FTransform::Identity);
			continue;
		}
		const FSpikeEnt* Found = nullptr;
		for (const FSpikeEnt& Ent : Ents)
		{
			if (Ent.Name == Mesh.Name)
			{
				Found = &Ent;
			}
		}
		if (!Found)
		{
			Mesh.Component->SetVisibility(false);
			continue;
		}
		Mesh.Component->SetVisibility(true);
		Mesh.Component->SetWorldTransform(FTransform(EntityMatrix(*Found)));
	}
	const FRotator ViewRotation = FRotationMatrix::MakeFromXZ(CamForward, CamUp).Rotator();
	if (Camera)
	{
		Camera->SetWorldLocation(CamOrigin);
		Camera->SetWorldRotation(ViewRotation);
		Camera->SetFieldOfView(FovX);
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
		UE_LOG(LogTemp, Display, TEXT("ioq3 spike: frame cam %s fwd %s fov %.1f ents %d view %s"),
			*CamOrigin.ToString(), *CamForward.ToString(), FovX, Ents.Num(),
			ViewTarget == this ? TEXT("receiver") : TEXT("other"));
		LoggedCamOrigin = CamOrigin;
		bLoggedFrame = true;
	}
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

void ASpikeReceiver::DropClient()
{
	if (ClientSocket)
	{
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(ClientSocket);
		ClientSocket = nullptr;
	}
	Inbox.Reset();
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

void ASpikeReceiver::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Poll();
}
