using UnrealBuildTool;

public class GroveInteractionEditor : ModuleRules
{
    public GroveInteractionEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "GroveInteraction", "GameplayTags", "UnrealEd", "InputCore", "Slate", "SlateCore", "PropertyEditor", "AssetTools", "ContentBrowser", "AssetRegistry", "ToolMenus", "BlueprintGraph", "Kismet", "Niagara", "ClassViewer", "LevelEditor", "EditorSubsystem", "SubobjectEditor" });
    }
}
