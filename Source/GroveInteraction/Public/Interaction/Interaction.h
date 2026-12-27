#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "NativeGameplayTags.h"
#include "Subsystems/WorldSubsystem.h"
#include "Presentation.h"
#include "Interaction.generated.h"

class UCurveFloat;
class UStaticMeshComponent;
class UNiagaraSystem;

UENUM(BlueprintType)
enum class EGrovePivot : uint8
{
    Bottom,
    Actor,
    Socket,
    Custom
};
UENUM(BlueprintType)
enum class EGroveAnchor : uint8
{
    Crown,
    Bottom,
    Center,
    Height,
    Socket
};
class UNiagaraComponent;
class USoundBase;

class UInteractionComponent;
class UInteractionBehavior;

namespace GroveTags
{
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(FireImpact);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Water);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(WaterGround);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Ice);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Landed);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Heat);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Frozen);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Brittle);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Falling);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Zone);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Restoring);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Durability);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Temperature);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Fire);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Impact);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(BurnEnded);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Burning);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Broken);
GROVEINTERACTION_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Fallen);
} // namespace GroveTags

UENUM(BlueprintType)
enum class EInteractionRepeat : uint8
{
    Ignore,
    Refresh,
    Stack
};
UENUM(BlueprintType)
enum class EInteractionCompare : uint8
{
    AtLeast,
    Below,
    Equal,
    Above,
    AtMost
};
UENUM(BlueprintType)
enum class EInteractionGroup : uint8
{
    None = 0,
    Object = 1,
    Site = 2,
    Foe = 4,
    Scenery = 3,
    All = 7
};

USTRUCT(BlueprintType)
struct GROVEINTERACTION_API FInteractionAttribute
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTag Key;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Value = 100;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool ClampLow = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Low = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool ClampHigh = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float High = 100;
    void Set(float V)
    {
        Value = ClampLow ? FMath::Max(V, Low) : V;
        if (ClampHigh)
            Value = FMath::Min(Value, High);
    }
};

USTRUCT(BlueprintType)
struct GROVEINTERACTION_API FInteractionCondition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTag Key;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    EInteractionCompare Op = EInteractionCompare::AtLeast;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Value = 0;
    bool Pass(float Actual) const;
};

USTRUCT(BlueprintType)
struct GROVEINTERACTION_API FInteractionRule
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rule")
    FGameplayTag Trigger;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rule", meta = (ClampMin = "0"))
    float MinimumStrength = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rule")
    FName BehaviorId;

    // Legacy serialized single action. New rules use Actions.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") TArray<FName> Actions;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool StopAfterMatch = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Required;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Any;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Forbidden;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer ContextRequired;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer ContextAny;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer ContextForbidden;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") TArray<FInteractionCondition> Conditions;
    void Migrate();
    bool Matches(FGameplayTag Input, float Strength) const
    {
        return Trigger == Input && Strength >= MinimumStrength;
    }
};

// Handles are unique within a world, never array offsets or borrowed actor pointers.
USTRUCT(BlueprintType)
struct GROVEINTERACTION_API FInteractionEvent
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FVector Hit = FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Interaction") bool HasContact=false;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Interaction") FVector Normal=FVector::UpVector;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FVector Start = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Context;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") int64 EventId = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") int64 ParentId = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") int32 Pulse = 0;
    UPROPERTY(BlueprintReadOnly, Category = "Event") int32 Source = 0;
    UPROPERTY(BlueprintReadOnly, Category = "Event") int32 Target = 0;
    UPROPERTY(BlueprintReadOnly, Category = "Event") FGameplayTag Type;
    UPROPERTY(BlueprintReadOnly, Category = "Event") float Strength = 0;
    UPROPERTY(BlueprintReadOnly, Category = "Event") FVector Direction = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "Event") int64 ChainId = 0;
};

// Lives only as long as its events (including delayed ones). One visit per target/input.
struct FInteractionChain
{
    int64 Id = 0;
    struct FLimits
    {
        int32 Events = 0, Pulses = 0;
    };
    TSharedRef<FLimits> Limits = MakeShared<FLimits>();
    int32 Pulse = 0;
    FInteractionEvent Parent;
    TWeakObjectPtr<UWorld> World;
    TSet<TPair<int32, FGameplayTag>> Seen;
    // Optional one-shot locations for game adapters, scoped to this chain.
    TMap<FName, FVector> Markers;
};
using FInteractionPath = TSharedPtr<FInteractionChain>;
DECLARE_DELEGATE_TwoParams(FInteractionReceiver, const FInteractionEvent &, const FInteractionPath &);

struct FInteractionRecord
{
    FInteractionEvent Event;
    FVector TargetPoint;
    FString Name, Result;
    int32 Depth = 0;
};

UCLASS()
class GROVEINTERACTION_API UInteractionSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()
  public:
    TMap<EGroveModule,int32> VisualCounts;
    int32 ContactShades = 0;
    int32 BoughEmitters = 0;
    // Only explicitly opted-in, stationary contacts. The subject holds the decal.
    TArray<TSharedPtr<struct FGroveStaticShade>> RestingContacts;
    UPROPERTY(Transient) TObjectPtr<class UGroveFrostRenderer> FrostRenderer;
    TMap<TWeakObjectPtr<UStaticMeshComponent>, TWeakObjectPtr<class UInteractionPresentationPlayer>> SurfaceOwners;
    /** Local simulation seconds. Presentation never advances from wall time. */
    double PresentationClock() const { return Clock; }
    virtual TStatId GetStatId() const override;
    virtual void Tick(float Dt) override;
    virtual void Deinitialize() override;
    virtual bool DoesSupportWorldType(EWorldType::Type Type) const override;
    int32 Register(USceneComponent *Position, EInteractionGroup Group, FInteractionReceiver Receiver);
    /** Resync a handle after moving a component while its transform notifications were suppressed. */
    bool RefreshPosition(int32 Handle);
    void Unregister(int32 Handle);
    FInteractionPath NewChain();
    void Send(int32 Source, int32 Target, FGameplayTag Tag, float Strength, FVector Direction,
              FInteractionPath Path = {}, float Delay = 0, const FInteractionEvent *Geometry = nullptr);
    FInteractionPath NextPulse(const FInteractionPath &Path, const FInteractionEvent &Parent);
    void Watch(UInteractionComponent *Component);
    void Note(const FInteractionEvent &Event, const FString &Result);
    bool Tracing = false;
    int32 Peak = 0, Dropped = 0;
    TArray<FInteractionRecord> History;
    TMap<int32, TWeakObjectPtr<UInteractionComponent>> Components;
    AActor *ResolveActor(int32 Id) const;
    /** Game-thread snapshot for one debris plan. No receiver callbacks, event IDs or gameplay sweeps. */
    void NearbyFractures(const FVector &Point, double Radius, const AActor *Ignore,
                         TArray<UInteractionComponent *> &Out);
    void Sweep(int32 Source, EInteractionGroup Mask, FVector Start, FVector End, float Radius, FGameplayTag Tag,
               float Strength, FVector Direction, FInteractionPath Path = {},
               const FInteractionEvent *Geometry = nullptr);
    TDelegate<bool()> CanAdvance;
    int32 Pending() const
    {
        return Queue.Num() - Head + Timers.Num();
    }
    int32 MaxEventsPerFrame = 256;
    int64 Delivered = 0;

    // Per-world counters. The linear path is also the reference implementation for profiling.
    struct FSweepStats
    {
        int64 Indexed = 0, Linear = 0, Candidates = 0, Matches = 0;
    };
    FSweepStats SweepStats;

  private:
    struct FEndpoint
    {
        TWeakObjectPtr<USceneComponent> Position;
        EInteractionGroup Group;
        FInteractionReceiver Receiver;
        FIntPoint Cell = FIntPoint::ZeroValue;
        FDelegateHandle Moved;
    };
    struct FMessage
    {
        FInteractionEvent Event;
        FInteractionPath Path;
        double Due = 0;
    };
    void Drain();
    bool Running() const;
    TMap<int32, FEndpoint> Endpoints;
    using FCell = TArray<int32, TInlineAllocator<4>>;
    TMap<FIntPoint, FCell> Grid;
    FIntVector GridOrigin = FIntVector::ZeroValue;
    int32 Untracked = 0;
    void TrackPosition(int32 Handle, FEndpoint &Entry, USceneComponent *Body);
    void MoveEndpoint(int32 Handle, const USceneComponent *Position);
    void RemoveFromCell(FIntPoint Cell, int32 Handle);
    bool GatherCandidates(FVector Start, FVector End, float Radius,
                          TArray<FSetElementId, TInlineAllocator<64>> &Ids);
    TArray<FMessage> Queue, Timers;
    int32 LastHandle = 0, Head = 0, Remaining = 0;
    TArray<TWeakObjectPtr<UInteractionComponent>> Active;
    TSet<TWeakObjectPtr<UInteractionComponent>> Watching;
    int64 LastChain = 0, LastEvent = 0;
    uint64 BudgetFrame = MAX_uint64;
    double Clock = 0;
    bool bDispatching = false;
};

// Inline objects are templates. Only duplicates owned by the live component execute.
UCLASS(Abstract, BlueprintType, Blueprintable, EditInlineNew, DefaultToInstanced)
class GROVEINTERACTION_API UInteractionBehavior : public UObject
{
    GENERATED_BODY()
    friend class UInteractionComponent;
    // Derived on the live duplicate only. Never serialized or inherited as a Blueprint setting.
    bool bNativeTimerOnly = false;
  public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction")
    FName BehaviorId;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Grants;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer BlockedBy;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Cancels;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    EInteractionRepeat Repeat = EInteractionRepeat::Ignore;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") int32 MaxStacks = 3;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Lifetime = 0;
    UPROPERTY(BlueprintReadOnly, Transient, Category = "Interaction") int32 Stacks = 0;
    UPROPERTY(BlueprintReadOnly, Transient, Category = "Interaction") float Age = 0;
    UPROPERTY(BlueprintReadOnly, Transient, Category = "Interaction") FInteractionEvent Cause;
    FInteractionPath Path;
    // Flat keys are deliberate: the existing archetype patcher copies one reflected field at a time.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation") EGrovePresentation Presentation = EGrovePresentation::Auto;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation") TObjectPtr<UInteractionPresentationDefinition> Style;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation", meta=(ClampMin="-1")) float Thickness = -1;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation", meta=(ClampMin="-1")) float Density = -1;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation", meta=(ClampMin="-1")) float Growth = -1;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation") float VisualScale=1;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Presentation") TMap<FName,float> TrackScales;
    UPROPERTY(Transient) TObjectPtr<UInteractionPresentationDefinition> LoadedStyle;
    virtual void Serialize(FArchive& Ar) override;
    virtual float Seconds() const
    {
        return Lifetime;
    }
    UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
    bool CanStart(UInteractionComponent *Component, const FInteractionEvent &Event) const;
    UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
    void Update(UInteractionComponent *Component, float Delta);
    UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
    void Ended(UInteractionComponent *Component, bool Cancelled);
    UFUNCTION(BlueprintImplementableEvent, Category = "Interaction")
    void Cleanup(UInteractionComponent *Component);
    // Refresh/Stack renew one live instance. Do not replay Execute or duplicate its side effects.
    virtual void Renew(UInteractionComponent *, const FInteractionEvent &Event)
    {
        Cause = Event;
    }
    virtual void RestartClock()
    {
    }
    // Return true only if the input was consumed.
    UFUNCTION(BlueprintNativeEvent, Category = "Interaction")
    bool Execute(UInteractionComponent *Component, const FInteractionEvent &Event);

    virtual FString CheckTrigger(FGameplayTag Trigger) const
    {
        return {};
    }
    virtual void Stop()
    {
    }
    virtual UWorld *GetWorld() const override;
};

/** Visual response only. A fuel choice must never alter the spread, damage or duration of a burn. */
UENUM(BlueprintType)
enum class EGroveBurnSurface : uint8
{
    Mineral,
    Timber,
    Staves
};

UCLASS(DisplayName = "Burn")
class GROVEINTERACTION_API UBurnBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UBurnBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Surface")
    EGroveBurnSurface BurnSurface = EGroveBurnSurface::Mineral;
    /** Retain four local scorch samples on opt-in timber materials after quenching. Zero leaves no residue. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Surface",
              meta = (EditCondition = "BurnSurface == EGroveBurnSurface::Timber", ClampMin = 0, ClampMax = 60, Units = "s"))
    float ScorchSeconds = 0;
    /** Optional linear, non-virtual UV0 mask. Red is combustible, green is exposed seams, blue varies the heat. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Surface", meta = (EditCondition = "BurnSurface != EGroveBurnSurface::Mineral"))
    TObjectPtr<UTexture2D> FuelMask;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor") EGroveAnchor Anchor = EGroveAnchor::Crown;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor", meta = (ClampMin = 0, ClampMax = 100))
    float HeightPercent = 84;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor") FName FlameSocket;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor") FVector LocalOffset = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor") bool ScaleByHeight = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor", meta = (ClampMin = "0.01")) float FlameScale = 1;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anchor", meta = (ClampMin = "0.01", ClampMax = 20))
    float MaxScale = 4;
    TWeakObjectPtr<UStaticMeshComponent> FlameMesh;
    TWeakObjectPtr<UStaticMesh> FlameAsset;
    // A temporary missing mesh is different from a permanently meshless actor.
    bool WaitingForMesh = false;
    float RetryIn = 0;
    void Ignite(UInteractionComponent *C);
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Burn", meta = (ClampMin = "0.01", Units = "s"))
    float Duration = 1.1f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Burn", meta = (ClampMin = "0", Units = "cm"))
    float Radius = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Burn", meta = (ClampMin = "0.01"))
    float Strength = 2;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Burn")
    TObjectPtr<UNiagaraSystem> BurnFX;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Period = .5f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTag Attribute;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Loss = 1;
    int32 Beats = 0;
    virtual void RestartClock() override
    {
        Beats = 0;
    }
    virtual float Seconds() const override
    {
        return Duration;
    }
    virtual void Update_Implementation(UInteractionComponent *, float) override;
    virtual void Ended_Implementation(UInteractionComponent *, bool) override;

    virtual FString CheckTrigger(FGameplayTag Trigger) const override;
    virtual bool Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &Event) override;
    virtual void Stop() override;

  private:
    UPROPERTY(Transient)
    TObjectPtr<UNiagaraComponent> Flame;
};

UCLASS(DisplayName = "Explode")
class GROVEINTERACTION_API UExplodeBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UExplodeBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Explosion", meta = (ClampMin = "0.01", Units = "cm"))
    float Radius = 330;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Explosion", meta = (ClampMin = "0.01"))
    float Strength = 32;
    /** Substitute the component's matching Fracture for the first immediate burst on full detail. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Explosion")
    bool UseFracture = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Explosion",
              meta = (EditCondition = "UseFracture", ClampMin = ".25", ClampMax = "12", Units = "s"))
    float FragmentLifetime = 3.8f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Explosion")
    TObjectPtr<UNiagaraSystem> BlastFX;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Explosion")
    TObjectPtr<USoundBase> BlastSound;

    virtual FString CheckTrigger(FGameplayTag Trigger) const override;
    virtual bool Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &Event) override;
};

UCLASS(DisplayName = "Break")
class GROVEINTERACTION_API UBreakBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UBreakBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") TObjectPtr<UNiagaraSystem> ShatterFX;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool Hide = true;
    virtual bool Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &Event) override;
};

UCLASS(DisplayName = "Collapse")
class GROVEINTERACTION_API UCollapseBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UCollapseBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool UseForward = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool RequireBasePivot = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Exponent = 2;
    /** Final tilt from vertical. Leave room for the crown when a tree rests on its branches. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse", meta = (ClampMin = "1", ClampMax = "90", Units = "deg"))
    float RestAngle = 90;
    /** Optional damped settling in the last part of the fall. Explicit animation curves take priority. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse", meta = (ClampMin = "0", ClampMax = "10", Units = "deg"))
    float ReboundDegrees = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") TObjectPtr<UCurveFloat> Curve;
    FVector ResolveDirection(const FTransform &Base, FVector Input) const;
    FQuat ResolveRotation(const FQuat &Start, FVector Direction) const;
    float ContactFraction() const { return !Curve && ReboundDegrees > 0 ? .836f : 1.f; }
    float Progress(float Fraction) const;
    // False preserves authored 1.1 distances. New tree presets opt in.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse") bool AutoLength = false;
    /** Optional compressed crown radius, in world cm. For upright bottom-hinged meshes,
     * probe the ground once at launch. RestAngle remains an upper limit. Zero disables probes. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse",
              meta = (ClampMin = "0", Units = "cm", EditCondition = "AutoLength && Pivot == EGrovePivot::Bottom"))
    float TerrainRadius = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse") EGrovePivot Pivot = EGrovePivot::Bottom;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse") FName PivotSocket;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Collapse") FVector LocalPivot = FVector::ZeroVector;
    FTransform Origin;
    FVector Hinge;
    FQuat From, To;
    TWeakObjectPtr<UStaticMeshComponent> FallingMesh;
    TWeakObjectPtr<UStaticMesh> FallingAsset;
    FVector4f BranchFloor{0, 0, 0, 0};
    bool UsesMesh = false;
    virtual void Renew(UInteractionComponent *, const FInteractionEvent &) override;
    virtual void Update_Implementation(UInteractionComponent *, float) override;
    virtual void Ended_Implementation(UInteractionComponent *, bool) override;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collapse", meta = (ClampMin = "0.01", Units = "cm"))
    float Length = 400;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collapse", meta = (ClampMin = "0.01", Units = "cm"))
    float Radius = 55;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Collapse", meta = (ClampMin = "0.01"))
    float Strength = 2;
    virtual FString CheckTrigger(FGameplayTag Trigger) const override;
    virtual bool Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &Event) override;
};

UCLASS(DisplayName = "Freeze")
class GROVEINTERACTION_API UFreezeBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UFreezeBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool RestrictMovement = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    FLinearColor Tint = FLinearColor(0.08f, 0.65f, 1.f);
    virtual bool Execute_Implementation(UInteractionComponent *, const FInteractionEvent &) override;
    virtual void Stop() override;
    TWeakObjectPtr<class UPointLightComponent> Light;
};

UCLASS(DisplayName = "Impact")
class GROVEINTERACTION_API UImpactBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UImpactBehavior();
    /** Point feedback for a glancing hit. Does not query or send an event to other interactables. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    bool FeedbackOnly = false;
    /** Area radius in cm, or the visible fissure radius for feedback-only hits on a frozen shell. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Radius = 80;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Strength = 30;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool Segment = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    EInteractionGroup Targets = EInteractionGroup::All;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTag Output;
    virtual bool Execute_Implementation(UInteractionComponent *, const FInteractionEvent &) override;
    virtual FString CheckTrigger(FGameplayTag) const override;
};

UCLASS(DisplayName = "AreaEffect")
class GROVEINTERACTION_API UAreaEffectBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UAreaEffectBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Radius = 200;
    /** Optional cooling footprint after the last pulse. It can no longer propagate events. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Presentation",
              meta = (ClampMin = "0", ClampMax = "20", Units = "s"))
    float ResidualMarkSeconds = 0;
    /** The same horizontal radius used by the local area pulses. */
    UFUNCTION(BlueprintPure, Category = "Interaction")
    bool CoversPoint(FVector Point) const;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Period = .5f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Strength = 2;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    EInteractionGroup Targets = EInteractionGroup::All;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTag Output;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") TObjectPtr<UNiagaraSystem> Effect;
    virtual bool Execute_Implementation(UInteractionComponent *, const FInteractionEvent &) override;
    int32 Beats = 0;
    virtual void RestartClock() override
    {
        Beats = 0;
    }
    virtual void Update_Implementation(UInteractionComponent *, float) override;
    virtual FString CheckTrigger(FGameplayTag) const override;
    virtual void Stop() override;
    virtual void Renew(UInteractionComponent *, const FInteractionEvent &) override;
    TWeakObjectPtr<UNiagaraComponent> ZoneFX;
};

UCLASS(DisplayName = "Push")
class GROVEINTERACTION_API UPushBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UPushBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Force = 600;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") float Lift = 120;
    virtual bool Execute_Implementation(UInteractionComponent *, const FInteractionEvent &) override;
    virtual FString CheckTrigger(FGameplayTag) const override;
};

UCLASS(DisplayName = "Extinguish")
class GROVEINTERACTION_API UExtinguishBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    UExtinguishBehavior();
    /** If specified, require a contact within this active area and end only that behavior.
     * An empty name keeps the normal tag-based Clear behavior. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    FName AreaTarget = NAME_None;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer Clear;
    virtual bool CanStart_Implementation(UInteractionComponent *, const FInteractionEvent &) const override;
    virtual bool Execute_Implementation(UInteractionComponent *, const FInteractionEvent &) override;
    virtual FString CheckTrigger(FGameplayTag) const override;
};

UCLASS(DisplayName = "Regenerate")
class GROVEINTERACTION_API URegenerateBehavior : public UInteractionBehavior
{
    GENERATED_BODY()
  public:
    URegenerateBehavior();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool RequireBroken = true;
    virtual bool Execute_Implementation(UInteractionComponent *, const FInteractionEvent &) override;
    virtual void Ended_Implementation(UInteractionComponent *, bool) override;
};

UCLASS(BlueprintType)
class GROVEINTERACTION_API UInteractionDefinition : public UDataAsset
{
    GENERATED_BODY()
  public:
    UPROPERTY(EditAnywhere, Instanced, BlueprintReadOnly, Category = "Interaction")
    TArray<TObjectPtr<UInteractionBehavior>> Behaviors;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") TArray<FInteractionAttribute> Attributes;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer InitialTags;
    virtual void PostLoad() override;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction", meta = (TitleProperty = "Trigger"))
    TArray<FInteractionRule> Rules;

    FString CheckRules() const;
#if WITH_EDITOR
    virtual EDataValidationResult IsDataValid(FDataValidationContext &Context) const override;
#endif
};

// UE construction-script reconstruction filters even nested fields by CPF_Edit. Hide these in Details only.
// The stored value is an owned snapshot. Only named editable fields participate in inheritance.
// An addition owns the whole item. A removed item is a reversible tombstone by stable ID.
USTRUCT()
struct GROVEINTERACTION_API FInteractionPatch
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, Category = "Interaction") FName Id;
    UPROPERTY(EditAnywhere, Instanced, Category = "Interaction") TObjectPtr<UInteractionBehavior> Value;
    UPROPERTY(EditAnywhere, Category = "Interaction") TArray<FName> Fields;
    UPROPERTY(EditAnywhere, Category = "Interaction") bool Added = false;
    UPROPERTY(EditAnywhere, Category = "Interaction") bool Removed = false;
};

USTRUCT()
struct GROVEINTERACTION_API FInteractionAttributePatch
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, Category = "Interaction") FInteractionAttribute Value;
    UPROPERTY(EditAnywhere, Category = "Interaction") TArray<FName> Fields;
    UPROPERTY(EditAnywhere, Category = "Interaction") bool Removed = false;
};

USTRUCT()
struct GROVEINTERACTION_API FInteractionLayer
{
    GENERATED_BODY()
    // UE duplicates template properties onto instances. Never apply inherited copies twice.
    UPROPERTY(EditAnywhere, Category = "Interaction") int32 Scope = 0;
    UPROPERTY(EditAnywhere, Category = "Interaction") TArray<FInteractionPatch> Items;
    UPROPERTY(EditAnywhere, Category = "Interaction") TArray<FInteractionAttributePatch> Attributes;
    UPROPERTY(EditAnywhere, Category = "Interaction") FGameplayTagContainer AddTags;
    UPROPERTY(EditAnywhere, Category = "Interaction") FGameplayTagContainer RemoveTags;
    UPROPERTY(EditAnywhere, Category = "Interaction") bool OwnRules = false;
    UPROPERTY(EditAnywhere, Category = "Interaction") TArray<FInteractionRule> Rules;
    const FInteractionPatch *Find(FName Id) const
    {
        return Items.FindByPredicate([Id](const auto &P) { return P.Id == Id; });
    }
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FInteractionResponse, const FInteractionEvent &, Event, FName,
                                             BehaviorId);

UCLASS(BlueprintType, ClassGroup = (Grove), meta = (BlueprintSpawnableComponent))
class GROVEINTERACTION_API UInteractionComponent : public UActorComponent
{
    GENERATED_BODY()
  public:
    UPROPERTY(Transient) TObjectPtr<class UInteractionPresentationPlayer> Visuals;
    bool Shattering=false;
    UFUNCTION(BlueprintCallable,Category="Interaction") void InteractAt(FGameplayTag Input,float Strength,FVector Direction,FVector Point,FVector Normal);
    // Local component name only. Never copy resolved scene objects into a Definition.
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction") FName MeshComponent;
    /** Presentation only. All gameplay, tags and collision remain on the original actor. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Presentation") TObjectPtr<UGroveFracturePattern> Fracture;
    /** Optional footprint under a stationary, intact fracture model. Use M_GI_Seat. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Presentation")
    TObjectPtr<UMaterialInterface> GroundContactMaterial;
    /** Reproject after moving a prop or after its floor has finished registering. */
    UFUNCTION(BlueprintCallable, Category = "Interaction|Presentation") bool RefreshGroundContact();
    UPROPERTY(Transient, BlueprintReadOnly, Category = "Presentation")
    TObjectPtr<class UDecalComponent> GroundContactDecal;
    // Keep legacy local arrays dormant while using a preset.
    virtual void PostLoad() override;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction",
              meta = (EditCondition = "Definition == nullptr", EditConditionHides))
    TArray<FInteractionAttribute> Attributes;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Instanced, Category = "Overrides",
              meta = (EditCondition = "Definition != nullptr", EditConditionHides))
    TArray<TObjectPtr<UInteractionBehavior>> BehaviorOverrides;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction")
    TArray<FInteractionAttribute> AttributeOverrides;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer InitialTags;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") FGameplayTagContainer RemoveTags;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Interaction") bool OverrideRules = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Overrides",
              meta = (EditCondition = "OverrideRules && Definition != nullptr", EditConditionHides,
                      TitleProperty = "Trigger"))
    TArray<FInteractionRule> RuleOverrides;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction")
    TObjectPtr<UInteractionDefinition> Definition;
    UPROPERTY(EditAnywhere, Instanced, BlueprintReadOnly, Category = "Interaction",
              meta = (EditCondition = "Definition == nullptr", EditConditionHides))
    TArray<TObjectPtr<UInteractionBehavior>> Behaviors;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Interaction",
              meta = (TitleProperty = "Trigger", EditCondition = "Definition == nullptr", EditConditionHides))
    TArray<FInteractionRule> Rules;

    UPROPERTY(BlueprintAssignable, Category = "Interaction")
    FInteractionResponse OnResponse;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Interaction")
    FGameplayTag State;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Interaction")
    int32 Explosions = 0;
    UFUNCTION(BlueprintCallable, Category = "Interaction")
    void Interact(FGameplayTag Input, float Strength = 2.f, FVector Direction = FVector::ZeroVector);
    /** Only needed after moving an independently unregistered root or inside a deferred movement scope. */
    UFUNCTION(BlueprintCallable, Category = "Interaction")
    bool RefreshInteractionPosition();
    UFUNCTION(BlueprintCallable, Category = "Interaction")
    void ResetInteraction();
    /** Rebuild rules and cancel active effects without returning the actor to its spawn transform. */
    UFUNCTION(BlueprintCallable, Category = "Interaction")
    void ReloadInteraction();

    // Synchronous behavior calls retain the current chain, including delayed delivery.
    UFUNCTION(BlueprintCallable, Category = "Interaction")
    void EmitToSelf(FGameplayTag Input, float Strength, FVector Direction, float Delay = 0);
    UFUNCTION(BlueprintCallable, Category = "Interaction")
    void Propagate(FGameplayTag Input, float Strength, float Radius, FVector Offset);

    UPROPERTY(EditAnywhere, Category = "Interaction")
    FInteractionLayer Edits;
    int32 EditScope() const;
    const FInteractionLayer *OwnLayer() const;
    FInteractionLayer &EditLayer();
    TArray<const FInteractionLayer *> Layers(bool Upstream = false) const;
    TArray<TObjectPtr<UInteractionBehavior>> GetBehaviors(bool Upstream = false, FString *Warning = nullptr) const;
    TArray<FInteractionAttribute> GetAttributes(bool Upstream = false) const;
    FGameplayTagContainer GetInitialTags(bool Upstream = false) const;
    const TArray<FInteractionRule> &GetRules(bool Upstream = false) const;
    void CopyTo(UInteractionDefinition *Destination) const;
    FString CheckRules() const;
    int32 GetHandle() const
    {
        return Handle;
    }
    virtual TStructOnScope<FActorComponentInstanceData> GetComponentInstanceData() const override;
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnRegister() override;
    virtual void OnUnregister() override;

    UPROPERTY(VisibleInstanceOnly, Transient, BlueprintReadOnly, Category = "Interaction") FGameplayTagContainer Tags;
    UPROPERTY(VisibleInstanceOnly, Transient, BlueprintReadOnly, Category = "Interaction")
    TMap<FGameplayTag, FInteractionAttribute> Values;
    UPROPERTY(Transient, DuplicateTransient, BlueprintReadOnly, Category = "Interaction")
    TMap<FName, TObjectPtr<UInteractionBehavior>> Instances;
    UFUNCTION(BlueprintCallable, Category = "Interaction") bool Adjust(FGameplayTag Key, float Amount);
    UFUNCTION(BlueprintCallable, Category = "Interaction") void SendEvent(const FInteractionEvent &Event);
    UFUNCTION(BlueprintCallable, Category = "Interaction") void CancelEffects(const FGameplayTagContainer &Match);
    UFUNCTION(BlueprintPure, Category = "Interaction") float Remaining(FName Id) const;
    UFUNCTION(BlueprintCallable, Category = "Interaction") void SetStateTag(FGameplayTag Tag, bool Enabled);
    DECLARE_MULTICAST_DELEGATE_OneParam(FObserved, const FInteractionEvent &);
    FObserved Observed;
    bool Advance(float Dt);
    void Finish(FGameplayTag FinalState, bool bHide);
    void Report(const FString &Text);
    void Pulse(const UInteractionBehavior *Behavior, EInteractionGroup Group, float Radius, FGameplayTag Type,
               float Power);
    void SweepEvent(const FInteractionEvent &Event, bool Segment, EInteractionGroup Group, float Radius,
                    FGameplayTag Type, float Power);
    void TrackFX(UActorComponent *FX);
    void LockMovement();
    void UnlockMovement();

  private:
    void Receive(const FInteractionEvent &Event, const FInteractionPath &Path);
    friend class UCollapseBehavior;
    friend class UExtinguishBehavior;
    void ApplyTilt(const FTransform &Pose);
    void RestoreTilt();
    void InitializeInteraction(bool RestoreScene, bool Reconnecting = false);
    void Disconnect();
    void RebuildTags();
    void StartAction(FName Id, const FInteractionEvent &Event);
    void EndAction(UInteractionBehavior *B, bool Cancelled);
    bool Live(int32 Id) const;
    int32 Handle = 0, Locks = 0;
    bool bInitiallyHidden = false, bInitiallyColliding = false, Resetting = false, Ending = false;
    float WalkSpeed = 0;
    FTransform Original;
    bool ChangedHidden = false, ChangedCollision = false, ChangedTilt = false;
    FTransform BeforeTilt, LastTilt;
#if WITH_EDITORONLY_DATA
    // Component edits can force an unregister/register pair inside a PIE property transaction.
    UPROPERTY(Transient, DuplicateTransient)
    TObjectPtr<UInteractionDefinition> AppliedPIE;
#endif
    FGameplayTagContainer Base;
    FInteractionPath ActivePath;
    FInteractionEvent Current;
    TArray<TWeakObjectPtr<UActorComponent>> Effects;
    UPROPERTY(Transient, DuplicateTransient)
    TArray<FInteractionRule> ActiveRules;
};
