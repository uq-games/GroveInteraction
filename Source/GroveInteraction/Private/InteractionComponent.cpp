#include "Interaction/Interaction.h"
#include "Interaction/InteractionRuleCheck.h"
#include "Interaction/PresentationPlayer.h"
#include "GroveContactShade.h"
#include "Components/DecalComponent.h"
#include "RHI.h"
#include "NiagaraSystem.h"
#include "Sound/SoundBase.h"
#include "Components/SceneComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/StrongObjectPtr.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "HAL/IConsoleManager.h"
#include <type_traits>

namespace
{
TAutoConsoleVariable<int32> NativeTimers(TEXT("gis.NativeTimers"), 1,
    TEXT("Elide empty native Update callbacks without skipping expiry. 0 dispatches every update."));

// An exact class test is intentional. Third-party C++ and Blueprint subclasses always
// receive Update even when their parent is timer-only. Adding a native override to a
// built-in below also disables the shortcut at compile time.
template <typename... Classes>
bool IsNativeTimer(const UClass *Type)
{
    return ((Type == Classes::StaticClass() &&
             std::is_same_v<decltype(&Classes::Update_Implementation),
                            decltype(&UInteractionBehavior::Update_Implementation)>) || ...);
}
}

bool UInteractionComponent::RefreshInteractionPosition()
{
    if (Handle && GetWorld())
        if (auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>())
            return Bus->RefreshPosition(Handle);
    return false;
}

void UInteractionComponent::BeginPlay()
{
    Super::BeginPlay();
    Ending = false;
    bInitiallyHidden = GetOwner()->IsHidden();
    bInitiallyColliding = GetOwner()->GetActorEnableCollision();
    Original = GetOwner()->GetActorTransform();
    ReloadInteraction();
}

void UInteractionComponent::OnRegister()
{
    // A constructed instance reads template layers through GetArchetype(). UE may have
    // duplicated a previous template's inline objects while reinstancing a Blueprint.
    // Never keep those redundant copies as map references to obsolete archetypes.
    if (!IsTemplate() && Edits.Scope > 0)
        Edits = {};
    Super::OnRegister();
    // The initial registration precedes BeginPlay. Re-registering a live component skips BeginPlay.
    if (HasBegunPlay() && !Handle && !Ending && !Resetting)
        InitializeInteraction(false, true);
}

void UInteractionComponent::Disconnect()
{
    if (Handle && GetWorld())
        if (auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>())
        {
            if (GroundContactDecal)
                FGroveContactShade::Remove(*this, *Bus);
            Bus->Unregister(Handle);
        }
    Handle = 0;
    if(Visuals){Visuals->Clear();Visuals=nullptr;}
    ActivePath.Reset();
    for (const auto &Pair : Instances)
    {
        auto *B = Pair.Value.Get();
        if (B && B->Stacks)
        {
            B->Stacks = 0;
            B->Ended(this, true);
            B->Stop();
            B->Cleanup(this);
        }
        if (B)
            B->Path.Reset();
    }
    while (Locks)
        UnlockMovement();
    for (auto &Weak : Effects)
        if (auto *FX = Weak.Get())
            FX->DestroyComponent();
    Effects.Reset();
    Instances.Reset();
    ActiveRules.Reset();
    Values.Reset();
    Base.Reset();
    Tags.Reset();
    State = {};
}
void UInteractionComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    Ending = true;
#if WITH_EDITORONLY_DATA
    AppliedPIE = nullptr;
#endif
    if (!Resetting)
        Disconnect();
    Super::EndPlay(Reason);
}
void UInteractionComponent::OnUnregister()
{
    if (Handle && !Resetting)
    {
        TGuardValue<bool> Guard(Resetting, true);
        Disconnect();
    }
    Super::OnUnregister();
}
bool UInteractionComponent::Live(int32 Id) const
{
    return Id && Id == Handle && IsValid(this) && IsRegistered() && HasBegunPlay() && IsValid(GetOwner()) && !Ending;
}

void UInteractionComponent::ResetInteraction()
{
    InitializeInteraction(true);
}

void UInteractionComponent::ReloadInteraction()
{
    InitializeInteraction(false);
}

void UInteractionComponent::InitializeInteraction(bool RestoreScene, bool Reconnecting)
{
    if (Ending || Resetting || IsTemplate() || !HasBegunPlay() || !IsRegistered() || !IsValid(GetOwner()))
        return;
    auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>();
    if (!Bus)
        return;
    TGuardValue<bool> Guard(Resetting, true);
    Disconnect();
    AActor *Owner = GetOwner();
    if (!IsValid(Owner) || Ending || !IsRegistered())
        return;
    if (RestoreScene)
    {
        if (Owner->GetRootComponent() && Owner->GetRootComponent()->Mobility == EComponentMobility::Movable)
            Owner->SetActorTransform(Original, false, nullptr, ETeleportType::ResetPhysics);
        Owner->SetActorHiddenInGame(bInitiallyHidden);
        Owner->SetActorEnableCollision(bInitiallyColliding);
    }
    else
    {
        // Only roll back our own presentation. Preserve external movement and physics.
        RestoreTilt();
        if (ChangedHidden)
            Owner->SetActorHiddenInGame(false);
        if (ChangedCollision)
            Owner->SetActorEnableCollision(true);
    }
    ChangedTilt = ChangedHidden = ChangedCollision = false;
    if (!IsValid(Owner) || Ending || !IsRegistered())
        return;
    Explosions = 0;
    const UInteractionDefinition *Snapshot = nullptr;
#if WITH_EDITORONLY_DATA
    if (Reconnecting)
        Snapshot = AppliedPIE;
    else
        AppliedPIE = nullptr;
#endif
    const FString Error = Snapshot ? Snapshot->CheckRules() : CheckRules();
    if (!Error.IsEmpty() || !Owner->GetRootComponent())
    {
        UE_LOG(LogTemp, Warning, TEXT("Interaction disabled on %s: %s"), *Owner->GetName(),
               !Owner->GetRootComponent() ? TEXT("missing root") : *Error);
        return;
    }
#if WITH_EDITORONLY_DATA
    // Keep edits staged until the user explicitly reloads or resets the PIE instance.
    if (!Snapshot && GetWorld()->WorldType == EWorldType::PIE)
    {
        AppliedPIE = NewObject<UInteractionDefinition>(this, NAME_None, RF_Transient);
        CopyTo(AppliedPIE);
        Snapshot = AppliedPIE;
    }
#endif
    ActiveRules = Snapshot ? Snapshot->Rules : GetRules();
    for (auto &R : ActiveRules)
        R.Migrate();
    ActiveRules.StableSort([](const auto &A, const auto &B) { return A.Priority > B.Priority; });
    for (auto A : Snapshot ? Snapshot->Attributes : GetAttributes())
    {
        A.Set(A.Value);
        Values.Add(A.Key, A);
    }
    for (const auto &Template : Snapshot ? Snapshot->Behaviors : GetBehaviors())
    {
        auto *B =
            DuplicateObject<UInteractionBehavior>(Template, this, MakeUniqueObjectName(this, Template->GetClass()));
        B->SetFlags(RF_Transient);
        B->bNativeTimerOnly = IsNativeTimer<UFreezeBehavior, URegenerateBehavior, UBreakBehavior,
            UImpactBehavior, UExtinguishBehavior, UExplodeBehavior, UPushBehavior>(B->GetClass());
        // Preserve callers that supply old FX fields explicitly on dynamically created templates.
        if(B->Presentation==EGrovePresentation::Auto&&!B->Style){
            if(const auto* Fire=Cast<UBurnBehavior>(B); Fire&&Fire->BurnFX)B->Presentation=EGrovePresentation::Legacy;
            if(const auto* X=Cast<UExplodeBehavior>(B); X&&(X->BlastFX||X->BlastSound))B->Presentation=EGrovePresentation::Legacy;
            if(const auto* Rock=Cast<UBreakBehavior>(B); Rock&&Rock->ShatterFX)B->Presentation=EGrovePresentation::Legacy;
            if(const auto* Area=Cast<UAreaEffectBehavior>(B); Area&&Area->Effect)B->Presentation=EGrovePresentation::Legacy;
        }
        if(FApp::CanEverRender()&&!GUsingNullRHI){
            B->LoadedStyle=GroveLook::Profile(B);
            if(B->LoadedStyle&&!B->LoadedStyle->Diagnose().IsEmpty())B->LoadedStyle=nullptr;
            if(!B->LoadedStyle&&B->Presentation==EGrovePresentation::Custom){
                static TSet<FName> Warned;
                if(Warned.Num()<32&&!Warned.Contains(B->BehaviorId)){
                    Warned.Add(B->BehaviorId);
                    UE_LOG(LogTemp,Warning,TEXT("GroveInteraction: invalid or missing custom presentation for %s"),*B->BehaviorId.ToString());
                }
            }
        }
        Instances.Add(B->BehaviorId, B);
    }
    Base = Snapshot ? Snapshot->InitialTags : GetInitialTags();
    RebuildTags();
    Handle = Bus->Register(Owner->GetRootComponent(), EInteractionGroup::Object,
                           FInteractionReceiver::CreateUObject(this, &UInteractionComponent::Receive));
    if (Handle)
    {
        Bus->Components.Add(Handle, this);
        if (GroundContactMaterial)
            FGroveContactShade::Place(*this, *Bus);
    }
}

bool UInteractionComponent::RefreshGroundContact()
{
    if (Handle && !Ending && !Resetting && IsRegistered() && GetWorld())
        if (auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>())
        {
            FGroveContactShade::Remove(*this, *Bus);
            return FGroveContactShade::Place(*this, *Bus);
        }
    return false;
}

void UInteractionComponent::TrackFX(UActorComponent *FX)
{
    Effects.RemoveAll([](const auto &W) { return !W.IsValid(); });
    if (FX)
        Effects.Add(FX);
}
void UInteractionComponent::LockMovement()
{
    if (++Locks == 1)
        if (auto *M = GetOwner()->FindComponentByClass<UCharacterMovementComponent>())
        {
            WalkSpeed = M->MaxWalkSpeed;
            M->MaxWalkSpeed = 0;
            M->StopMovementImmediately();
        }
}
void UInteractionComponent::UnlockMovement()
{
    if (Locks && --Locks == 0 && IsValid(GetOwner()))
        if (auto *M = GetOwner()->FindComponentByClass<UCharacterMovementComponent>())
            M->MaxWalkSpeed = WalkSpeed;
}
void UInteractionComponent::RebuildTags()
{
    Tags = Base;
    for (const auto &Pair : Instances)
        if (Pair.Value->Stacks)
            Tags.AppendTags(Pair.Value->Grants);
    State = Tags.IsEmpty() ? FGameplayTag() : Tags.First();
    if (Tags.HasTagExact(GroveTags::Broken))
        State = GroveTags::Broken;
}
void UInteractionComponent::SetStateTag(FGameplayTag Tag, bool Enabled)
{
    if (!Handle || !Tag.IsValid())
        return;
    if (Enabled)
        Base.AddTag(Tag);
    else
        Base.RemoveTag(Tag);
    RebuildTags();
}
bool UInteractionComponent::Adjust(FGameplayTag Key, float Amount)
{
    auto *A = Values.Find(Key);
    if (!A || !FMath::IsFinite(A->Value + Amount))
        return false;
    A->Set(A->Value + Amount);
    return true;
}
float UInteractionComponent::Remaining(FName Id) const
{
    auto *B = Instances.FindRef(Id).Get();
    return B && B->Stacks ? FMath::Max(0.f, B->Seconds() - B->Age) : 0;
}

void UInteractionComponent::Interact(FGameplayTag Input, float Strength, FVector Direction)
{
    if (!Live(Handle) || Input == GroveTags::BurnEnded || Input == GroveTags::Landed)
        return;
    GetWorld()->GetSubsystem<UInteractionSubsystem>()->Send(0, Handle, Input, Strength, Direction, ActivePath);
}
void UInteractionComponent::InteractAt(FGameplayTag Input,float Strength,FVector Direction,FVector Point,FVector Normal)
{
 if(!Live(Handle)||Input==GroveTags::BurnEnded||Input==GroveTags::Landed||Point.ContainsNaN()||Normal.ContainsNaN())return;
 FInteractionEvent E; E.Start=GetOwner()->GetActorLocation(); E.Hit=Point;E.HasContact=true;E.Normal=Normal.GetSafeNormal(UE_SMALL_NUMBER,FVector::UpVector);
 GetWorld()->GetSubsystem<UInteractionSubsystem>()->Send(0,Handle,Input,Strength,Direction,ActivePath,0,&E);
}
void UInteractionComponent::SendEvent(const FInteractionEvent &E)
{
    if (!Live(Handle) || E.Start.ContainsNaN() || E.Hit.ContainsNaN())
        return;
    GetWorld()->GetSubsystem<UInteractionSubsystem>()->Send(Handle, Handle, E.Type, E.Strength, E.Direction,
                                                            ActivePath, 0, &E);
}
void UInteractionComponent::EmitToSelf(FGameplayTag Input, float Strength, FVector Direction, float Delay)
{
    if (Handle && ActivePath)
        GetWorld()->GetSubsystem<UInteractionSubsystem>()->Send(Handle, Handle, Input, Strength, Direction,
                                                                ActivePath, Delay);
}
void UInteractionComponent::Propagate(FGameplayTag Input, float Strength, float Radius, FVector Offset)
{
    if (!ActivePath || !Handle || Offset.ContainsNaN())
        return;
    const FVector P = GetOwner()->GetActorLocation();
    GetWorld()->GetSubsystem<UInteractionSubsystem>()->Sweep(Handle, EInteractionGroup::All, P, P + Offset, Radius,
                                                             Input, Strength, {}, ActivePath);
}
void UInteractionComponent::SweepEvent(const FInteractionEvent &E, bool Segment, EInteractionGroup Group,
                                       float Radius, FGameplayTag Type, float Power)
{
    if (Handle && ActivePath)
        GetWorld()->GetSubsystem<UInteractionSubsystem>()->Sweep(Handle, Group, Segment ? E.Start : E.Hit, E.Hit,
                                                                 Radius, Type, Power, E.Direction, ActivePath, &E);
}
void UInteractionComponent::Pulse(const UInteractionBehavior *B, EInteractionGroup Group, float Radius,
                                  FGameplayTag Type, float Power)
{
    if (!Handle || !B->Path)
        return;
    auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>();
    if(Visuals)Visuals->Pulse(B);
    const auto &E = B->Cause;
    Bus->Sweep(Handle, Group, E.Hit, E.Hit, Radius, Type, Power, E.Direction, Bus->NextPulse(B->Path, E), &E);
}
void UInteractionComponent::Report(const FString &Text)
{
    if (Handle)
        GetWorld()->GetSubsystem<UInteractionSubsystem>()->Note(Current, Text);
}

void UInteractionComponent::EndAction(UInteractionBehavior *B, bool Cancelled)
{
    if (!B->Stacks || !B->Path)
        return;
    const int32 Id = Handle;
    auto Path = B->Path;
    TGuardValue<FInteractionPath> G(ActivePath, Path);
    TGuardValue<FInteractionEvent> EventScope(Current, B->Cause);
    TGuardValue<FInteractionEvent> Scope(Path->Parent, B->Cause);
    if(Visuals)Visuals->End(B,Cancelled,Shattering);
    B->Stacks = 0;
    RebuildTags();
    B->Stop();
    B->Path.Reset();
    B->Ended(this, Cancelled);
    if (Live(Id))
        B->Cleanup(this);
}
void UInteractionComponent::CancelEffects(const FGameplayTagContainer &Match)
{
    const int32 Id = Handle;
    TArray<UInteractionBehavior *> Stop;
    for (const auto &Pair : Instances)
        if (Pair.Value->Stacks && Pair.Value->Grants.HasAny(Match))
            Stop.Add(Pair.Value);
    for (auto *B : Stop)
        if (Live(Id))
            EndAction(B, true);
}
void UInteractionComponent::RestoreTilt()
{
    auto *A = GetOwner();
    if (!ChangedTilt || !IsValid(A) || !A->GetRootComponent())
        return;
    ChangedTilt = false;
    const auto ExistingPose = A->GetActorTransform();
    // Treat position and orientation independently so a teleport survives reload.
    const auto P = ExistingPose.GetLocation().Equals(LastTilt.GetLocation(), .001) ? BeforeTilt.GetLocation()
                                                                                   : ExistingPose.GetLocation();
    const auto Q = ExistingPose.GetRotation().Equals(LastTilt.GetRotation()) ? BeforeTilt.GetRotation()
                                                                             : ExistingPose.GetRotation();
    A->SetActorLocationAndRotation(P, Q, false, nullptr, ETeleportType::TeleportPhysics);
}
void UInteractionComponent::ApplyTilt(const FTransform &Pose)
{
    auto *Owner = GetOwner();
    if (!ChangedTilt)
        BeforeTilt = Owner->GetActorTransform();
    ChangedTilt = true;
    LastTilt = Pose;
    Owner->SetActorLocationAndRotation(Pose.GetLocation(), Pose.GetRotation(), false, nullptr,
                                       ETeleportType::TeleportPhysics);
}

void UInteractionComponent::Finish(FGameplayTag FinalState, bool bHide)
{
    SetStateTag(FinalState, true);
    if (bHide && !GetOwner()->IsHidden())
    {
        if (GroundContactDecal && GetWorld())
            if (auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>())
                FGroveContactShade::Remove(*this, *Bus);
        ChangedHidden = true;
        GetOwner()->SetActorHiddenInGame(true);
    }
    if (FinalState == GroveTags::Broken && GetOwner()->GetActorEnableCollision())
    {
        ChangedCollision = true;
        GetOwner()->SetActorEnableCollision(false);
    }
}

void UInteractionComponent::StartAction(FName Id, const FInteractionEvent &E)
{
    auto *B = Instances.FindRef(Id).Get();
    if (!B)
        return;
    auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>();
    if (Tags.HasAny(B->BlockedBy) || !B->CanStart(this, E))
    {
        if (Bus->Tracing)
            Report(Id.ToString() + TEXT(" blocked"));
        return;
    }
    if (!Live(E.Target))
        return;
    if (B->Stacks && B->Repeat == EInteractionRepeat::Ignore)
    {
        if (Bus->Tracing)
            Report(Id.ToString() + TEXT(" ignored"));
        return;
    }
    const auto Before=Tags;
    // Hold the private overlay only across the synchronous cancel/execute boundary. A failed action,
    // a callback destroying the actor, or an incompatible fracture never leaves a pending reference.
    TStrongObjectPtr<UMaterialInstanceDynamic> SplitCoat;
    const auto *Blast = Cast<UExplodeBehavior>(B);
    if (Fracture && Visuals && (B->IsA<UBreakBehavior>() || (Blast && Blast->UseFracture)) && Visuals->HasPreviewSurface())
        SplitCoat.Reset(Visuals->SurfaceForTransfer());
    if (!B->Cancels.IsEmpty()){
        TGuardValue<bool> Flag(Shattering,B->IsA<UBreakBehavior>()||B->IsA<UExplodeBehavior>());
        CancelEffects(B->Cancels);
    }
    if (!Live(E.Target))
        return;
    const bool Again = B->Stacks > 0;
    if (Again)
        B->Renew(this, E);
    else
        B->Cause = E;
    if (!Live(E.Target))
        return;
    B->Path = ActivePath;
    B->Age = 0;
    B->RestartClock();
    if (!Again && !B->Execute(this, E))
    {
        if (Live(E.Target))
        {
            B->Stop();
            B->Path.Reset();
            B->Cleanup(this);
        }
        if (Bus->Tracing)
            Bus->Note(E, Id.ToString() + TEXT(" failed"));
        return;
    }
    if (!Live(E.Target))
        return;
    auto Play=[&]{
        if(!B->LoadedStyle)return;
        if(!Visuals){Visuals=NewObject<UInteractionPresentationPlayer>(this);Visuals->Bind(GetOwner(),MeshComponent);}
        Visuals->Play(B,B->Cause,Before,Tags,Again,SplitCoat.Get());
        if(Visuals->Active())Bus->Watch(this);
    };
    if (B->Seconds() > 0)
    {
        B->Stacks = B->Repeat == EInteractionRepeat::Stack ? FMath::Min(B->MaxStacks, B->Stacks + 1) : 1;
        RebuildTags();
        Bus->Watch(this);
        Play();
    }
    else
    {
        Play();
        B->Path.Reset();
        B->Stop();
        B->Ended(this, false);
        if (Live(E.Target))
            B->Cleanup(this);
    }
    if (Bus->Tracing)
        Bus->Note(E, Id.ToString() + TEXT(" OK"));
    if (Live(E.Target))
        OnResponse.Broadcast(E, Id);
}

bool UInteractionComponent::Advance(float Dt)
{
    const int32 Id = Handle;
    if (!Live(Id))
        return false;
    TArray<UInteractionBehavior *, TInlineAllocator<8>> Work;
    for (auto &P : Instances)
        if (P.Value->Stacks)
            Work.Add(P.Value);
    for (auto *B : Work)
    {
        if (!Live(Id))
            break;
        if (!B->Stacks || !B->Path)
            continue;
        if (B->bNativeTimerOnly && NativeTimers.GetValueOnGameThread() != 0)
        {
            const float Span = B->Seconds();
            B->Age = FMath::Min(Span, B->Age + Dt);
            if (Span - B->Age < .00001f)
            {
                B->Age = Span;
                // EndAction establishes the original chain and event guards for Ended and Cleanup.
                EndAction(B, false);
            }
            continue;
        }
        auto Path = B->Path;
        TGuardValue<FInteractionPath> G(ActivePath, Path);
        TGuardValue<FInteractionEvent> E(Current, B->Cause);
        TGuardValue<FInteractionEvent> Scope(Path->Parent, B->Cause);
        float Before = B->Age;
        B->Age = FMath::Min(B->Seconds(), Before + Dt);
        if (B->Seconds() - B->Age < .00001f)
            B->Age = B->Seconds();
        B->Update(this, B->Age - Before);
        if (Live(Id) && B->Stacks && B->Age >= B->Seconds())
            EndAction(B, false);
    }
    // Read the final pose after a collapse or push. A callback can unregister or reload the actor.
    if (!Live(Id))
        return false;
    if (Visuals && Visuals->Active())
    {
        Visuals->Advance(Dt);
        if (Visuals && Visuals->Active())
            return true;
    }
    for (auto &P : Instances)
        if (P.Value->Stacks)
            return true;
    return false;
}

void UInteractionComponent::Receive(const FInteractionEvent &E, const FInteractionPath &Path)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_Rules);
    if (!Live(E.Target) || (E.Type == GroveTags::BurnEnded && E.Source != Handle))
        return;
    TGuardValue<FInteractionPath> Guard(ActivePath, Path);
    TGuardValue<FInteractionEvent> Input(Current, E);
    auto *Bus = GetWorld()->GetSubsystem<UInteractionSubsystem>();
    TArray<FName, TInlineAllocator<8>> Plan;
    // No callbacks while matching: Tags and Values are a stable snapshot until Plan is complete.
    int32 Index = 0;
    for (const auto &R : ActiveRules)
    {
        ++Index;
        const auto Decision = GroveRules::Evaluate(R, E.Type, E.Strength, Tags, E.Context, Values);
        if (Bus->Tracing)
        {
            if (Decision.Reason == GroveRules::EReason::MissingAttribute || Decision.Reason == GroveRules::EReason::Comparison)
                Report(Decision.Attribute.ToString());
            FString Detail;
            for (auto T : R.Required)
                if (!Tags.HasTag(T))
                    Detail += T.ToString();
            Report(FString::Printf(TEXT("R%d %s %s"), Index, Decision.TraceLabel(), *Detail));
        }
        if (Decision.Reason != GroveRules::EReason::Match)
            continue;
        Plan.Append(R.Actions);
        if (R.StopAfterMatch)
            break;
    }
    Observed.Broadcast(E);
    for (auto Id : Plan)
    {
        if (!Live(E.Target))
            return;
        StartAction(Id, E);
    }
}
