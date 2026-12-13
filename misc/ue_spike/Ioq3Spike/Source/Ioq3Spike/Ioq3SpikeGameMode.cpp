#include "Ioq3SpikeGameMode.h"
#include "SpikeHud.h"
#include "SpikeReceiver.h"

AIoq3SpikeGameMode::AIoq3SpikeGameMode()
{
	DefaultPawnClass = nullptr;
	HUDClass = ASpikeHud::StaticClass();
}

void AIoq3SpikeGameMode::StartPlay()
{
	Super::StartPlay();
	if (GetWorld())
	{
		GetWorld()->SpawnActor<ASpikeReceiver>(ASpikeReceiver::StaticClass(), FTransform::Identity);
	}
}
