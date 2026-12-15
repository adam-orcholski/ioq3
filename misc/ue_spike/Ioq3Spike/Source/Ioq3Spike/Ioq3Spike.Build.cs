using UnrealBuildTool;

public class Ioq3Spike : ModuleRules
{
	public Ioq3Spike(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"ProceduralMeshComponent",
			"Sockets",
			"Networking",
			"InputCore",
			"Niagara",
			"ImageWrapper"
		});
	}
}
