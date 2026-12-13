#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SpikeHud.generated.h"

UCLASS()
class IOQ3SPIKE_API ASpikeHud : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;
};
