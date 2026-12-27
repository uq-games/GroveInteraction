using UnrealBuildTool;

public class GroveInteraction : ModuleRules
{
    public GroveInteraction(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "GameplayTags", "Niagara", "RHI", "RenderCore", "AssetRegistry" });
        PrivateDependencyModuleNames.Add("ImageCore");
    }
}
