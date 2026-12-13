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
    Thaw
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
    Frost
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
    UPROPERTY(EditAnywhere, Category = "Track") float Scale = 1;
    UPROPERTY(EditAnywhere, Category = "Track") int32 Count = 1;
    UPROPERTY(EditAnywhere, Category = "Track") bool Detail = false;
    UPROPERTY(EditAnywhere, Category = "Track") FGameplayTag RequiredBefore;
    UPROPERTY(EditAnywhere, Category = "Track") FGameplayTag ExcludeBefore;
    UPROPERTY(EditAnywhere, Category = "Track") FLinearColor Color = FLinearColor::White;
    UPROPERTY(EditAnywhere, Category = "Track") TObjectPtr<UCurveFloat> Curve;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<UNiagaraSystem> System;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<UMaterialInterface> Material;
    UPROPERTY(EditAnywhere, Category = "Resources") TObjectPtr<USoundBase> Sound;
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
