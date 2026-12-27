#pragma once
#include "Interaction/Interaction.h"
#include "Interaction/InteractionGeometry.h"
#include "PresentationPlayer.generated.h"

struct FGrovePiecePath;
struct FGroveInstanceGroup;
struct FGroveRunoff;
struct FGroveFuelPath;

USTRUCT()
struct FGroveClip
{
    GENERATED_BODY()
    TWeakObjectPtr<UInteractionBehavior> Behavior;
    TWeakObjectPtr<UInteractionPresentationDefinition> Style;
    // A copied track can outlive an edit to the original style. Keep its resources while a cue is pending.
    UPROPERTY(Transient) FGroveTrack Track;
    FInteractionEvent Input;
    FGameplayTagContainer Before, After;
    int32 Generation = 0, Serial = 0, Index = 0, Copies = 1, Stacks = 1;
    int32 SourcePiece = INDEX_NONE;
    float Age = 0, Duration = 1, Scale = 1, Radius = 100, Fade = 0, Peak = 0;
    bool Started = false, Finished = false;
    TWeakObjectPtr<USceneComponent> Node;
    FVector Origin{}, Normal{}, Scatter{}, LocalContact{};
    FVector Landing{};
    float Arrival = 0;
    bool ContactBound = false, GrowthComplete = false;
    bool Residual = false, Rinsing = false;
    FVector3f GroundParameters = FVector3f(-1.f, -1.f, -1.f);
    TSharedPtr<FGrovePiecePath> Piece;
    TSharedPtr<FGroveInstanceGroup> Group;
    TSharedPtr<FGroveRunoff> Runoff;
    TSharedPtr<FGroveFuelPath> Fuel;
    int32 Instance = INDEX_NONE;
};

UCLASS(Transient)
class GROVEINTERACTION_API UInteractionPresentationPlayer : public UObject
{
    GENERATED_BODY()
  public:
    void Bind(AActor *Owner, FName Part, bool Preview = false, UStaticMeshComponent *Proxy = nullptr);
    void Play(UInteractionBehavior *B, const FInteractionEvent &E, const FGameplayTagContainer &Before,
              const FGameplayTagContainer &After, bool Refresh = false,
              class UMaterialInstanceDynamic *SplitCoat = nullptr);
    void End(UInteractionBehavior *B, bool Cancel, bool Shatter = false);
    void Pulse(const UInteractionBehavior *B);
    void Advance(float Seconds);
    void Clear();
    bool Active() const
    {
        return !Clips.IsEmpty() || Scorch.IsValid();
    }
    int32 Count() const
    {
        return Owned.Num() + (SurfaceSource ? 1 : 0);
    }
    int32 Begins = 0, Updates = 0, Releases = 0, Created = 0, Dropped = 0;
    int32 SurfaceWrites = 0, InstanceWrites = 0, ClockWrites = 0;
    int32 DetailReduced = 0, RestingUpdatesSkipped = 0;
    bool HasPreviewSurface() const;
    /** A transient render instance, shared only when all slots and material capabilities agree. */
    class UInstancedStaticMeshComponent *SharedFrostMesh() const;
    int32 SharedFrostIndex() const;
    /** Last CPU-resolved coverage, including a private film or a shared instance. */
    float ResolvedFrost() const { return HasAppliedSurface && AppliedSurface.HasFrost ? AppliedSurface.Frost : 0.f; }
    bool IsCoatedSlot(int32 Index) const;
    static bool CanCoat(const UStaticMeshComponent *Target, int32 Slot);
    bool Audible = true;
    // A preview owns no gameplay component. Its source details panel owns this optional asset.
    TWeakObjectPtr<UGroveFracturePattern> PreviewFracture;
    UPROPERTY(Transient) TArray<FGroveClip> Clips;
    /** Obtain an up-to-date individual film, e.g. immediately before fracture.
        This allocates a private MID for shared surfaces on first request. */
    class UMaterialInstanceDynamic *SurfaceForTransfer();
    /** Null during shared rendering until explicitly requested. Use HasPreviewSurface for visibility. */
    UPROPERTY(Transient) TObjectPtr<class UMaterialInstanceDynamic> Surface;

  private:
    void Start(FGroveClip &Clip);
    void Remove(FGroveClip &Clip);
    void Render(FGroveClip &Clip);
    void Rebind();
    void Uncoat();
    void CommitSurface();
    void ReleaseBranches();
    TSharedPtr<struct FGroveBranchSway> Branches;
    // The final bend can stay on a fallen tree without keeping any tracks ticking.
    TSharedPtr<struct FGroveBranchFloor> BranchFloor;
    TSharedPtr<struct FGroveScorch> Scorch;
    TSharedPtr<struct FGroveIceMarks> IceMarks;
    TArray<TSharedPtr<FGroveInstanceGroup>> DirtyGroups;
    void Schedule(UInteractionBehavior *B, const FInteractionEvent &E, const FGameplayTagContainer &Before,
                  const FGameplayTagContainer &After, EGroveVisualPhase Phase,
                  UMaterialInstanceDynamic *SplitCoat = nullptr);
    UPROPERTY(Transient) TArray<TObjectPtr<USceneComponent>> Owned;
    UPROPERTY(Transient) TObjectPtr<AActor> Carrier;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> PreviewCoat;
    TWeakObjectPtr<AActor> Subject;
    TWeakObjectPtr<UStaticMeshComponent> ProxyMesh, Mesh;
    TWeakObjectPtr<UStaticMesh> BoundAsset;
    TWeakObjectPtr<UInteractionSubsystem> Budget;
    FName Selection;
    FInteractionGeometry Geometry;
    FTransform LastPose = FTransform::Identity;
    bool EditorPreview = false, Coated = false;
    bool UpdateCoat(UStaticMeshComponent *Target, const FGroveClip &Clip);
    void ReleaseFrostSlot();
    TSharedPtr<struct FGroveFrostSlot> FrostSlot;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> SurfaceSource;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> SkipMaterial;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> SlotOverlays;
    // Resolve all surface tracks first. A settled coating needs no MID writes on subsequent frames.
    struct FCoating
    {
        FLinearColor Dimensions = FLinearColor::White, Origin = FLinearColor::Black, Hue = FLinearColor::White;
        FLinearColor ShockContact = FLinearColor::Black;
        FLinearColor SeamOrigin = FLinearColor::Transparent, SeamScale = FLinearColor::Transparent;
        TWeakObjectPtr<class UVolumeTexture> Seams;
        FLinearColor HeightPlane = FLinearColor::Black, WetSite = FLinearColor::Black;
        FLinearColor WoodAxis = FLinearColor::Black;
        TWeakObjectPtr<UTexture2D> FuelMask;
        float Fuel = 0;
        TWeakObjectPtr<UTexture2D> Pattern;
        float Reach = 1, Coat = 1, Frost = 0, FrostRate = 0, Char = 0, Wet = 0, Crack = 0, Rinse = 0;
        bool HasFrost = false;
    };
    FCoating PendingSurface, AppliedSurface;
    void ApplyPrivateSurface(const FCoating &Next);
    bool HasAppliedSurface = false, HasViewBias = false;
    float Retry = 0, Beat = 0;
    int32 Serial = 0;
};
