#include "SpikeHud.h"

#include "Engine/Canvas.h"
#include "EngineUtils.h"
#include "SpikeReceiver.h"

void ASpikeHud::DrawHUD()
{
	Super::DrawHUD();
	if (!GetWorld())
	{
		return;
	}
	for (TActorIterator<ASpikeReceiver> It(GetWorld()); It; ++It)
	{
		It->DrawQuads(this, Canvas ? Canvas->SizeX : 0.f, Canvas ? Canvas->SizeY : 0.f);
		break;
	}
}
