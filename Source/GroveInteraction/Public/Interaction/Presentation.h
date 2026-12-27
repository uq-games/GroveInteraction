#pragma once
#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "GameplayTagContainer.h"
#include "Presentation.generated.h"

class UNiagaraSystem;
class UCurveFloat;
class USoundBase;
class UMaterialInterface;
class UTexture2D;
class UStaticMesh;
class UInteractionBehavior;
class UInteractionComponent;
struct FInteractionEvent;

UENUM(BlueprintType)
enum class EGrovePresentation : uint8
{
    Auto,
    Custom,
    Silent,
    Legacy
};
UENUM(BlueprintType)
enum class EGroveModule : uint8
{
    Surface,
    Niagara,
    Cluster,
    Debris,
    Ground,
    Audio,
    Light,
    Reveal
};
UENUM(BlueprintType)
enum class EGroveVisualPhase : uint8
{
    Start,
    Active,
    End,
    Pulse,
    Thaw,
    /** First contact in a collapse, before any rebound. Never dispatches gameplay events. */
    Touchdown
};
UENUM(BlueprintType)
enum class EGrovePoint : uint8
{
    Center,
    Hit,
    Base,
    Crown,
    Actor,
    Height,
    Socket,
    Segment,
    Area
};
UENUM(BlueprintType)
enum class EGroveMotion : uint8
{
    Still,
    Drift,
    Sweep,
    Expand,
    Gather,
    Wake,
    Burst,
    Burn,
    Crack,
    Wet,
    Frost,
    /** Staggered steam sources spanning a long mesh in its own local frame. */
    Vent,
    /** Break only. Time a Niagara or audio track to a baked fragment's first ground contact.
     * Start is the audio fallback for generic debris. Generic debris emits no per-piece dust. */
    FragmentContact,
    /** Active timber only. A ground mark or secondary light at the root, delayed by ignition height. */
    StemHeat,
    /** Start only. One instanced droplet spray followed by a projected ground film. */
    Runoff,
    /** Start only. One transient terrain decal follows the contacts of an authored breakup. */
    ContactShade,
    /** Full-detail timber. The optional GroveFuel01..12 sockets are read at ignition. */
    BoughFire
};

USTRUCT(BlueprintType)
struct GROVEINTERACTION_API FGroveTrack
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, Category = "Track") FName TrackId;
    UPROPERTY(EditAnywhere, Category = "Track") EGroveModule Module = EGroveModule::Niagara;
    UPROPERTY(EditAnywhere, Category = "Track") EGroveVisualPhase Phase = EGroveVisualPhase::Start;
    UPROPERTY(EditAnywhere, Category = "Track") EGrovePoint Anchor = EGrovePoint::Center;
    UPROPERTY(EditAnywhere, Category = "Track") EGroveMotion Motion = EGroveMotion::Still;
    UPROPERTY(EditAnywhere, Category = "Track") FVector Offset = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, Category = "Track") FName Socket;
    UPROPERTY(EditAnywhere, Category = "Track") float Height = .84f;
    UPROPERTY(EditAnywhere, Category = "Track") float Start = 0;
    UPROPERTY(EditAnywhere, Category = "Track") float Duration = 1;
    /** Fit a finite sound to the end of the behavior. Start is still the earliest permitted cue time. */
    UPROPERTY(EditAnywhere, Category = "Track", meta = (EditCondition = "Module == EGroveModule::Audio && Phase == EGroveVisualPhase::Active", EditConditionHides))
    bool AlignSoundToEnd = false;
    UPROPERTY(EditAnywhere, Category = "Track") float Scale = 1;
    /** Start light on the hit point. Radius in cm for a short, bounded pulse. Zero keeps the legacy point light. */
    UPROPERTY(EditAnywhere, Category = "Track", meta = (ClampMin = "0", ClampMax = "64", Units = "cm", EditCondition = "Module == EGroveModule::Light && Phase == EGroveVisualPhase::Start && Anchor == EGrovePoint::Hit", EditConditionHides))
    float FlashRadius = 0.f;
    UPROPERTY(EditAnywhere, Category = "Track") int32 Count = 1;
    /** Group identical opaque copies. Material must support instanced meshes and instance-space mapping. */
    UPROPERTY(EditAnywhere, Category = "Track", meta = (EditCondition = "Module == EGroveModule::Cluster || Module == EGroveModule::Debris", EditConditionHides))
    bool InstanceCopies = false;
    UPROPERTY(EditAnywhere, Category = "Track") bool Detail = false;
    UPROPERTY(EditAnywhere, Category = "Track") FGameplayTag RequiredBefore;
    UPROPERTY(EditAnywhere, Category = "Track") FGameplayTag ExcludeBefore;
    UPROPERTY(EditAnywhere, Category = "Track") FLinearColor Color = FLinearColor::White;
    UPROPERTY(EditAnywhere, Category = "Track") TObjectPtr<UCurveFloat> Curve;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<UNiagaraSystem> System;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<UMaterialInterface> Material;
    /** Optional matching instanced frost shader for fully opaque subjects. See the 18-float layout in Guide.md. */
    UPROPERTY(EditAnywhere, Category = "Resources", meta = (EditCondition = "Module == EGroveModule::Surface && Motion == EGroveMotion::Frost", EditConditionHides))
    TObjectPtr<UMaterialInterface> FrostBatch;
    /** Optional deferred decal for uneven terrain. The mesh and surface material remain the low tier fallback. */
    UPROPERTY(EditAnywhere, Category = "Resources", meta = (EditCondition = "Module == EGroveModule::Ground", EditConditionHides))
    TObjectPtr<UMaterialInterface> GroundProjection;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<USoundBase> Sound;
};

/** Authored in the original mesh's local coordinates, including its pivot. */
USTRUCT(BlueprintType)
struct GROVEINTERACTION_API FGroveFragment
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fracture") TObjectPtr<UStaticMesh> Mesh;
    /** Optional sparse convex support points in local centimetres. Empty uses the mesh bounds. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fracture", AdvancedDisplay) TArray<FVector> Support;
    /** Uniform-density mass properties. A zero volume preserves externally authored collections. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Bake") FVector Centroid = FVector::ZeroVector;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Bake") double VolumeCm3 = 0;
    /** Relative to unit density. Influences recoil and momentum, never the contact footprint. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fracture", meta = (ClampMin = ".05", ClampMax = "20"))
    float RelativeDensity = 1.f;
    /** Stable support planes on the hull. The plane offset is relative to Centroid. */
    UPROPERTY(VisibleAnywhere, Category = "Bake") TArray<FPlane> RestFaces;
};

/** Optional model-specific debris for Break or Explode. Missing or incompatible sets use the ordinary mesh. */
UCLASS(BlueprintType)
class GROVEINTERACTION_API UGroveFracturePattern : public UDataAsset
{
    GENERATED_BODY()
  public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fracture") TObjectPtr<UStaticMesh> Source;
    /** Optional replacement for all slots on explosion debris. A masked material exposing the
     * GroveDebrisResponse CPD vector can cool and erode the pieces at their original size. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fracture")
    TObjectPtr<UMaterialInterface> ExplosionMaterial;
    /** Optional local-space distance to exposed cut edges. Independent of UV islands and world transform. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Bake")
    TObjectPtr<class UVolumeTexture> SeamField;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Bake")
    FBox SeamBounds = FBox(ForceInit);
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fracture", meta = (TitleProperty = "Mesh"))
    TArray<FGroveFragment> Fragments;
    /** Slots copied from the source, before any new interior. Zero preserves externally authored material sets. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Fracture") int32 ExteriorSlots = 0;
#if WITH_EDITORONLY_DATA
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 BakeSeed = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 BakeRelief = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 MatchedFaces = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 DampedRegions = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") double MaxSeamErrorCm = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 InputTriangles = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 AssemblyShells = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 OpenAccessories = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") int32 SeamEdges = 0;
    UPROPERTY(VisibleAnywhere, Category = "Bake") FIntVector SeamGrid = FIntVector::ZeroValue;
    UPROPERTY(VisibleAnywhere, Category = "Bake") float MinSeamCoverage = 0.f;
    UPROPERTY(VisibleAnywhere, Category = "Bake") double VolumeError = 0;
#endif
    bool Fits(const UStaticMesh *Model) const;
};

UCLASS(BlueprintType)
class GROVEINTERACTION_API UInteractionPresentationDefinition : public UDataAsset
{
    GENERATED_BODY()
  public:
    UPROPERTY(EditAnywhere, Category = "Style", AssetRegistrySearchable) FString Title;
    UPROPERTY(EditAnywhere, Category = "Style") int32 Version = 1;
    UPROPERTY(EditAnywhere, Category = "Style") float Growth = .65f;
    UPROPERTY(EditAnywhere, Category = "Style") float Thickness = .72f;
    UPROPERTY(EditAnywhere, Category = "Style") float Density = 1;
    UPROPERTY(EditAnywhere, Category = "Style") FLinearColor Tint = FLinearColor(.18f, .62f, 1);
    UPROPERTY(EditAnywhere, Category = "Style") TObjectPtr<UTexture2D> Pattern;
    UPROPERTY(EditAnywhere, Category = "Style", meta = (TitleProperty = "TrackId")) TArray<FGroveTrack> Tracks;
    FString Diagnose() const;
};
namespace GroveLook
{
GROVEINTERACTION_API FString Type(const UInteractionBehavior *Behavior);
GROVEINTERACTION_API UInteractionPresentationDefinition *Profile(const UInteractionBehavior *Behavior);
GROVEINTERACTION_API FString ProfilePath(const FString &Name);
GROVEINTERACTION_API FString PresetPath(const FString &Name);
} // namespace GroveLook
