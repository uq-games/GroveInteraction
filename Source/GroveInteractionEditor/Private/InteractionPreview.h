#pragma once
#include "Interaction/PresentationPlayer.h"
#include "UObject/StrongObjectPtr.h"
#include "Containers/Ticker.h"

class UStaticMeshComponent;
class FPrimitiveDrawInterface;
class IDetailCustomization;
class IPropertyHandle;

namespace GrovePluginEditor
{
struct FPreview : TSharedFromThis<FPreview>
{
    TWeakObjectPtr<UInteractionComponent> Source;
    TWeakObjectPtr<AActor> Actor;
    TStrongObjectPtr<UInteractionDefinition> View;
    TArray<TStrongObjectPtr<UStaticMeshComponent>> Copies;
    TArray<FTransform> Relative;
    TStrongObjectPtr<UNiagaraComponent> Flame;
    TMap<FString, TWeakPtr<IPropertyHandle>> Handles;
    TSharedPtr<IPropertyHandle> Definition;
    TFunction<void(const UClass *)> Add;
    TMap<FString, FSimpleDelegate> Restore;
    FName FallId, BurnId;
    TStrongObjectPtr<UInteractionPresentationPlayer> PreviewPlayer;
    TArray<FName> VisualIds;
    float Span=1,Elapsed=0,Power=30;
    bool Loop=false,Sound=false;
    FVector ContactOffset=FVector::ZeroVector;
    FGameplayTagContainer Simulated;
    FGameplayTag InputTag=GroveTags::Ice;
    void PreviewOne(FName Id);
    void PreviewPlan(TArray<FName> Plan);
    void Sample(float Time,bool Reset=false);
    int32 Direction = 0;
    bool Ranges = true, Arrows = true, Impact = true, Playing = false, Hidden = false;
    float Fraction = 0;
    FString Message;
    FTSTicker::FDelegateHandle Clock;

    FPreview(UInteractionComponent *C);
    ~FPreview();
    AActor *Resolve() const;
    FVector Input(AActor *Owner) const;
    UInteractionBehavior *Find(FName Id) const;
    void Scrub(float Value);
    void Play(FName Id);
    void Burn(FName Id);
    void Stop();
    void Changed();
    void Refresh();
    void EnsureTicker();
    bool Tick(float Delta);
    bool Active() const
    {
        return !Copies.IsEmpty() || Flame.IsValid();
    }
    static TSharedPtr<FPreview> For(const UInteractionComponent *Component);
    static void Install();
    static void Shutdown();
    static void Draw(const UInteractionComponent *Component, FPrimitiveDrawInterface *PDI);
    static TArray<TWeakPtr<FPreview>> Sessions;
};
TSharedRef<IDetailCustomization> CreateInteractionDetails();
} // namespace GrovePluginEditor
