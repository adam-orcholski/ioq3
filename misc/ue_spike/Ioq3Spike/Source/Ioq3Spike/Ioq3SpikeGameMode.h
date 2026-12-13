#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "Ioq3SpikeGameMode.generated.h"

UCLASS()
class IOQ3SPIKE_API AIoq3SpikeGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AIoq3SpikeGameMode();

	virtual void StartPlay() override;
};
