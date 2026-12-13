using UnrealBuildTool;
using System.Collections.Generic;

public class Ioq3SpikeEditorTarget : TargetRules
{
	public Ioq3SpikeEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("Ioq3Spike");
	}
}
