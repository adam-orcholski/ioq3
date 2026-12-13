using UnrealBuildTool;
using System.Collections.Generic;

public class Ioq3SpikeTarget : TargetRules
{
	public Ioq3SpikeTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("Ioq3Spike");
	}
}
