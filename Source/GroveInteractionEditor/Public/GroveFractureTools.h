#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "GroveFractureTools.generated.h"

class UStaticMesh;
class UMaterialInterface;
class UGroveFracturePattern;

/** Non-destructive editor operations. No mesh processing or editor references in the runtime module. */
UCLASS()
class GROVEINTERACTIONEDITOR_API UGroveFractureTools : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
  public:
    /** Asset registry candidates without loading their meshes. Recheck Fits() on selection. */
    UFUNCTION(BlueprintCallable, Category = "Grove|Fracture")
    static TArray<FSoftObjectPath> FindPatterns(UStaticMesh *Model);

    /**
     * Split an opaque closed LOD0 in source local space. PackageName must be a new writable long package name.
     * The returned asset holds its meshes and is marked dirty. The caller decides when to save it.
     * An empty PackageName requests a transient result for preview or tests. Relief is 0..100.
     * Nonzero values subdivide and displace both sides of a shared cut before the Boolean.
     * SeamResolution is the longest side of a narrow-band volume (32..192). Zero omits it.
     */
    UFUNCTION(BlueprintCallable, Category = "Grove|Fracture", meta = (AdvancedDisplay = "Interior,Seed,Relief,SeamResolution"))
    static UGroveFracturePattern *Bake(UStaticMesh *Model, const FString &PackageName, int32 Pieces, FText &Report,
                                       UMaterialInterface *Interior = nullptr, int32 Seed = 137, int32 Relief = 0,
                                       int32 SeamResolution = 128);

    /** Add heat-stress seams to an existing cut. Refuses to replace a previously baked field. */
    UFUNCTION(BlueprintCallable, Category = "Grove|Fracture")
    static bool AddSeams(UGroveFracturePattern *Pattern, FText &Report, int32 SeamResolution = 128);

    /** Local bounds of edge-connected LOD0 shells, ordered by first triangle. Requery after a mesh edit. */
    UFUNCTION(BlueprintCallable, Category = "Grove|Fracture")
    static TArray<FBox> AssemblyBounds(UStaticMesh *Model, FText &Report);

    /** Suggest a deterministic layout by grouping nearby solids of similar dimensions.
     * Open fittings remain attached to the nearest solid. Override the returned ids for art direction. */
    UFUNCTION(BlueprintCallable, Category = "Grove|Fracture")
    static TArray<int32> GroupAssembly(UStaticMesh *Model, int32 MaxPieces, FText &Report);

    /**
     * Split an assembled model along existing seams without cutting its surfaces. One group number per
     * AssemblyBounds entry, dense from zero. Each group needs a closed body. Decorative open shells keep
     * their triangles but contribute no mass. RelativeDensities is optional, indexed per group.
     */
    UFUNCTION(BlueprintCallable, Category = "Grove|Fracture", meta = (AutoCreateRefTerm = "RelativeDensities"))
    static UGroveFracturePattern *BakeAssembly(UStaticMesh *Model, const FString &PackageName,
        const TArray<int32> &Groups, FText &Report, const TArray<float> &RelativeDensities);
};
