using UnrealBuildTool;

public class GroveInteractionEditor : ModuleRules
{
    public GroveInteractionEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        // The geometry pipeline only exists in the editor. Cooked games play prebuilt meshes.
        PrivateDependencyModuleNames.AddRange(new[] { "Projects", "GeometryCore", "MeshConversion", "MeshDescription",
                                                       "StaticMeshDescription", "Voronoi" });
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "GroveInteraction", "GameplayTags", "UnrealEd", "InputCore", "Slate", "SlateCore", "PropertyEditor", "AssetTools", "ContentBrowser", "AssetRegistry", "ToolMenus", "BlueprintGraph", "Kismet", "Niagara", "ClassViewer", "LevelEditor", "EditorSubsystem", "SubobjectEditor" });
    }
}
