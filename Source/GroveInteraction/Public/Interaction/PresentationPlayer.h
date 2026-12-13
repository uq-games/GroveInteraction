#pragma once
#include "Interaction/Interaction.h"
#include "Interaction/InteractionGeometry.h"
#include "PresentationPlayer.generated.h"

struct FGroveClip
{
    TWeakObjectPtr<UInteractionBehavior> Behavior;
    TWeakObjectPtr<UInteractionPresentationDefinition> Style;
    FGroveTrack Track;
    FInteractionEvent Input;
    FGameplayTagContainer Before, After;
    int32 Generation = 0, Serial = 0, Index = 0, Stacks = 1;
    float Age = 0, Duration = 1, Scale = 1, Radius = 100, Fade = 0, Peak = 0;
    bool Started = false, Finished = false;
    TWeakObjectPtr<USceneComponent> Node;
    FVector Origin{}, Normal{}, Scatter{}, LocalContact{};
    bool ContactBound = false;
};

UCLASS(Transient)
class GROVEINTERACTION_API UInteractionPresentationPlayer : public UObject
{
    GENERATED_BODY()
  public:
    void Bind(AActor *Owner, FName Part, bool Preview = false, UStaticMeshComponent *Proxy = nullptr);
    void Play(UInteractionBehavior *B, const FInteractionEvent &E, const FGameplayTagContainer &Before,
              const FGameplayTagContainer &After, bool Refresh = false);
    void End(UInteractionBehavior *B, bool Cancel, bool Shatter = false);
    void Pulse(const UInteractionBehavior *B);
    void Advance(float Seconds);
    void Clear();
    bool Active() const
    {
        return !Clips.IsEmpty();
    }
    int32 Count() const
    {
        return Owned.Num() + (Surface ? 1 : 0);
    }
    int32 Begins = 0, Updates = 0, Releases = 0, Created = 0, Dropped = 0;
    bool HasPreviewSurface() const;
    bool IsCoatedSlot(int32 Index) const;
    static bool CanCoat(const UStaticMeshComponent *Target, int32 Slot);
    bool Audible = true;
    TArray<FGroveClip> Clips;
    UPROPERTY(Transient) TObjectPtr<class UMaterialInstanceDynamic> Surface;

  private:
    void Start(FGroveClip &Clip);
    void Remove(FGroveClip &Clip);
    void Render(FGroveClip &Clip);
    void Rebind();
    void Uncoat();
    void Schedule(UInteractionBehavior *B, const FInteractionEvent &E, const FGameplayTagContainer &Before,
                  const FGameplayTagContainer &After, EGroveVisualPhase Phase);
    UPROPERTY(Transient) TArray<TObjectPtr<USceneComponent>> Owned;
    UPROPERTY(Transient) TObjectPtr<AActor> Carrier;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> PreviewCoat;
    TWeakObjectPtr<AActor> Subject;
    TWeakObjectPtr<UStaticMeshComponent> ProxyMesh, Mesh;
    TWeakObjectPtr<UStaticMesh> BoundAsset;
    TWeakObjectPtr<UInteractionSubsystem> Budget;
    FName Selection;
    FInteractionGeometry Geometry;
    bool EditorPreview = false, Coated = false;
    bool UpdateCoat(UStaticMeshComponent *Target, UMaterialInterface *Material);
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> SkipMaterial;
    TArray<TObjectPtr<UMaterialInterface>> SlotOverlays;
    float Retry = 0, Beat = 0;
    int32 Serial = 0;
};
