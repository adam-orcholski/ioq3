#include "Ioq3SpikeGameMode.h"
#include "SpikeReceiver.h"

AIoq3SpikeGameMode::AIoq3SpikeGameMode()
{
	DefaultPawnClass = nullptr;
}

void AIoq3SpikeGameMode::StartPlay()
{
	Super::StartPlay();
	if (GetWorld())
	{
		GetWorld()->SpawnActor<ASpikeReceiver>(ASpikeReceiver::StaticClass(), FTransform::Identity);
	}
}
