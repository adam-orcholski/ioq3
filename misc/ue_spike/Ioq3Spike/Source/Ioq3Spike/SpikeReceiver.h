#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SpikeReceiver.generated.h"

class UCameraComponent;
class UMaterialInterface;
class UProceduralMeshComponent;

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

private:
	struct FSpikeMesh
	{
		FString Name;
		TArray<FVector> Vertices;
		TArray<int32> Indices;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		UProceduralMeshComponent* Component = nullptr;
	};

	struct FSpikeEnt
	{
		FString Name;
		FVector Origin = FVector::ZeroVector;
		float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	};

	bool Listen();
	void Poll();
	void Consume(const uint8* Data, int32 Len);
	void BuildMesh(FSpikeMesh& Mesh);
	void ApplyFrame();
	void AddFillLight(const FRotator& Rotation);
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

	TArray<FSpikeMesh> Meshes;
	TArray<FSpikeEnt> Ents;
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

	void DropClient();
};
