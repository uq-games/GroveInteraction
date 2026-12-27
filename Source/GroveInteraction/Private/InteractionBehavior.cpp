#include "Interaction/Interaction.h"
#include "Engine/World.h"
#include "Interaction/InteractionGeometry.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Character.h"
#include "Components/PrimitiveComponent.h"
#include "Components/PointLightComponent.h"
#include "Curves/CurveFloat.h"
#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "Kismet/GameplayStatics.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "Sound/SoundBase.h"

UWorld *UInteractionBehavior::GetWorld() const
{
    const auto *Component = Cast<UInteractionComponent>(GetOuter());
    return Component && !Component->IsTemplate() ? Component->GetWorld() : nullptr;
}

bool UInteractionBehavior::Execute_Implementation(UInteractionComponent *, const FInteractionEvent &)
{
    return false;
}

UBurnBehavior::UBurnBehavior()
{
    BehaviorId = TEXT("Burn");
    Grants.AddTag(GroveTags::Burning);
    BlockedBy.AddTag(GroveTags::Broken);
}
UExplodeBehavior::UExplodeBehavior()
{
    BehaviorId = TEXT("Explode");
}
UBreakBehavior::UBreakBehavior()
{
    BehaviorId = TEXT("Break");
}
UCollapseBehavior::UCollapseBehavior()
{
    BehaviorId = TEXT("Collapse");
    Grants.AddTag(GroveTags::Falling);
    BlockedBy.AddTag(GroveTags::Fallen);
}

static bool PositiveInteractionValue(float Value)
{
    return FMath::IsFinite(Value) && Value > 0;
}

FString UBurnBehavior::CheckTrigger(FGameplayTag Trigger) const
{
    if (Trigger == GroveTags::BurnEnded || !PositiveInteractionValue(Duration) || !PositiveInteractionValue(Period) ||
        Duration / Period > 4096 || !FMath::IsFinite(Loss) || Loss < 0 || !PositiveInteractionValue(Strength) ||
        !FMath::IsFinite(Radius) || Radius < 0)
        return TEXT("Burn needs an external trigger, positive duration and strength, and nonnegative radius.");
    return {};
}

bool UBurnBehavior::Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &Event)
{
    if (Component->Tags.HasTag(GroveTags::Broken))
        return false;
    if (Presentation==EGrovePresentation::Legacy && BurnFX)
        Ignite(Component);

    if (Radius > 0)
        Component->Propagate(GroveTags::Fire, Strength, Radius, FVector::ZeroVector);
    return true;
}

void UBurnBehavior::Ignite(UInteractionComponent *C)
{
    const auto G = FInteractionGeometry::Resolve(C->GetOwner(), C->MeshComponent, nullptr, this);
    USceneComponent *Parent = G.Mesh.Get();
    if (!G.Error.IsEmpty())
    {
        if (!WaitingForMesh)
            C->Report(G.Error);
        if (WaitingForMesh || !C->MeshComponent.IsNone() || G.Choices.Num())
        {
            WaitingForMesh = true;
            RetryIn = .1f;
            return;
        }
        Parent = C->GetOwner()->GetRootComponent();
    }
    if (!Parent)
        return;
    WaitingForMesh = false;
    FlameMesh = G.Mesh;
    if (FlameMesh.IsValid())
        FlameAsset = FlameMesh->GetStaticMesh();
    Flame = UNiagaraFunctionLibrary::SpawnSystemAttached(BurnFX, Parent, NAME_None, G.Flame, FRotator::ZeroRotator,
                                                         EAttachLocation::KeepWorldPosition, false, true,
                                                         ENCPoolMethod::None, false);
    if (Flame)
    {
        Flame->SetAbsolute(false, true, true);
        Flame->SetWorldRotation(FRotator::ZeroRotator);
        Flame->SetWorldScale3D(FVector(G.Scale));
    }
}
void UBurnBehavior::Stop()
{
    if (IsValid(Flame))
        Flame->DestroyComponent();
    Flame = nullptr;
    FlameMesh.Reset();
    FlameAsset.Reset();
    WaitingForMesh = false;
    RetryIn = 0;
}

FString UExplodeBehavior::CheckTrigger(FGameplayTag) const
{
    if (!PositiveInteractionValue(Radius) || !PositiveInteractionValue(Strength))
        return TEXT("Explosion needs positive radius and strength.");
    if (UseFracture && (!FMath::IsFinite(FragmentLifetime) || FragmentLifetime < .25f || FragmentLifetime > 12.f))
        return TEXT("Explosion fragment lifetime must be in the range 0.25 to 12 s.");
    return {};
}

bool UExplodeBehavior::Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &)
{
    const FVector P = Component->GetOwner()->GetActorLocation();
    if (Component->Explosions || Component->Tags.HasTag(GroveTags::Broken))
        return false;
    ++Component->Explosions;
    if (Presentation==EGrovePresentation::Legacy && BlastFX)
        Component->TrackFX(UNiagaraFunctionLibrary::SpawnSystemAtLocation(Component, BlastFX, P + FVector(0, 0, 40)));
    if (Presentation==EGrovePresentation::Legacy && BlastSound)
        UGameplayStatics::PlaySoundAtLocation(Component, BlastSound, P);
    Component->Propagate(GroveTags::Impact, Strength, Radius, FVector::ZeroVector);
    Component->Finish(GroveTags::Broken, true);
    return true;
}

bool UBreakBehavior::Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &)
{
    if (Component->Tags.HasTag(GroveTags::Broken))
        return false;
    if (Presentation==EGrovePresentation::Legacy && ShatterFX)
        Component->TrackFX(UNiagaraFunctionLibrary::SpawnSystemAtLocation(Component, ShatterFX,
                                                                          Component->GetOwner()->GetActorLocation()));
    Component->Finish(GroveTags::Broken, Hide);
    return true;
}

FString UCollapseBehavior::CheckTrigger(FGameplayTag) const
{
    if (!FMath::IsFinite(TerrainRadius) || TerrainRadius < 0)
        return TEXT("The compressed crown radius must be finite and non-negative.");
    if (!FMath::IsFinite(RestAngle) || RestAngle < 1 || RestAngle > 90 ||
        !FMath::IsFinite(ReboundDegrees) || ReboundDegrees < 0 || ReboundDegrees > 10)
        return TEXT("Check the rest angle (1..90 degrees) and rebound (0..10 degrees).");
    if (!PositiveInteractionValue(Exponent) || (!AutoLength && !PositiveInteractionValue(Length)) ||
        !PositiveInteractionValue(Radius) || !PositiveInteractionValue(Strength))
        return TEXT("Collapse needs positive length, radius and strength.");
    return {};
}

bool UCollapseBehavior::Execute_Implementation(UInteractionComponent *Component, const FInteractionEvent &Event)
{
    auto *Owner = Component->GetOwner();
    auto G = FInteractionGeometry::Resolve(Owner, Component->MeshComponent, this);
    UsesMesh = G.Mesh.IsValid();
    // Legacy manual collapses also run on non-visual actors (e.g. character capsules).
    if (!UsesMesh && !AutoLength && Component->MeshComponent.IsNone() && G.Choices.IsEmpty() &&
        Owner->GetRootComponent())
        G.Error.Reset();
    if (auto Problem = G.Problem(); !Problem.IsEmpty())
    {
        Component->Report(Problem);
        return false;
    }
    FallingMesh = G.Mesh;
    if (UsesMesh)
        FallingAsset = G.Mesh->GetStaticMesh();
    Origin = G.Initial;
    Hinge = G.Pivot;
    From = Origin.GetRotation();
    Cause.Direction = ResolveDirection(Origin, Event.Direction);
    const auto Landing = G.SolveFall(*this, Cause.Direction);
    BranchFloor = Landing.BranchFloor;
    To = Landing.Rotation;
    Cause.Start = G.Start(*this);
    Cause.Hit = Landing.Tip;
    return true;
}

void UCollapseBehavior::Renew(UInteractionComponent *C, const FInteractionEvent &Event)
{
    // Keep the original trajectory, but attribute the new deadline to the accepted input.
    const auto Previous = Cause;
    Cause = Event;
    Cause.Start = Previous.Start;
    Cause.Hit = Previous.Hit;
    Cause.Direction = Previous.Direction;
    From = C->GetOwner()->GetActorQuat();
}

FVector UCollapseBehavior::ResolveDirection(const FTransform &Base, FVector Input) const
{
    FVector Dir = UseForward ? FVector::ZeroVector : Input.GetSafeNormal2D();
    if (Dir.IsNearlyZero())
        Dir = Base.GetUnitAxis(EAxis::X).GetSafeNormal2D();
    return Dir.IsNearlyZero() ? FVector::ForwardVector : Dir;
}

FQuat UCollapseBehavior::ResolveRotation(const FQuat &Start, FVector Direction) const
{
    const FQuat Delta = FQuat::FindBetweenNormals(Start.GetUpVector(), Direction);
    return (RestAngle >= 90 ? Delta : FQuat::Slerp(FQuat::Identity, Delta, RestAngle / 90.)) * Start;
}

float UCollapseBehavior::Progress(float Fraction) const
{
    const float T = FMath::Clamp(Fraction, 0.f, 1.f);
    if (T >= 1)
        return 1;
    if (Curve)
        return FMath::Clamp(Curve->GetFloatValue(T), 0.f, 1.f);
    if (ReboundDegrees <= 0)
        return FMath::Pow(T, Exponent);
    // Keep the authored lifetime and a single Landed event, after settling. The editor uses this same curve.
    const float Contact = ContactFraction();
    if (T <= Contact)
        return FMath::Pow(T / Contact, Exponent);
    const float Phase = (T - Contact) / (1.f - Contact);
    const float Amplitude = FMath::Min(.18f, ReboundDegrees / FMath::Max(RestAngle, 1.f));
    return 1.f - Amplitude * FMath::Abs(FMath::Sin(2.f * UE_PI * Phase)) * FMath::Exp(-3.6f * Phase) * 1.94f;
}

void UCollapseBehavior::Update_Implementation(UInteractionComponent *C, float)
{
    const float Alpha = Progress(Age / Lifetime);
    if (UsesMesh && (!FallingMesh.IsValid() || !FallingMesh->IsRegistered() || !FallingAsset.IsValid() ||
                     FallingMesh->GetStaticMesh() != FallingAsset.Get() || FallingMesh->IsSimulatingPhysics() ||
                     !C->GetOwner()->GetRootComponent() || C->GetOwner()->GetRootComponent()->GetAttachParent() ||
                     C->GetOwner()->GetRootComponent()->Mobility != EComponentMobility::Movable))
    {
        C->Report(TEXT("Collapse binding changed. Reload after editing the mesh."));
        C->EndAction(this, true);
        return;
    }
    C->ApplyTilt(FInteractionGeometry::Pose(Origin, Hinge, FQuat::Slerp(From, To, Alpha)));
}
void UCollapseBehavior::Ended_Implementation(UInteractionComponent *C, bool Cancelled)
{
    if (!C->GetHandle())
        return;
    const int32 Id = C->GetHandle();
    if (Cancelled)
        C->RestoreTilt();
    else if (Lifetime <= 0)
        C->ApplyTilt(FInteractionGeometry::Pose(Origin, Hinge, To));
    if (Cancelled || C->GetHandle() != Id)
        return;
    C->SetStateTag(GroveTags::Fallen, true);
    FInteractionEvent Landing = Cause;
    Landing.HasContact=true;
    Landing.Type = GroveTags::Landed;
    Landing.Strength = Strength;
    C->SendEvent(Landing);
}

bool UInteractionBehavior::CanStart_Implementation(UInteractionComponent *, const FInteractionEvent &) const
{
    return true;
}
void UInteractionBehavior::Update_Implementation(UInteractionComponent *, float)
{
}
void UInteractionBehavior::Ended_Implementation(UInteractionComponent *, bool)
{
}

void UBurnBehavior::Update_Implementation(UInteractionComponent *C, float Delta)
{
    if (BurnFX && !FlameMesh.IsExplicitlyNull() &&
        (!FlameMesh.IsValid() || !FlameMesh->IsRegistered() || !FlameAsset.IsValid() ||
         FlameMesh->GetStaticMesh() != FlameAsset.Get()))
    {
        Stop();
        WaitingForMesh = true;
    }
    // Retry only the presentation, without replaying Execute, contagion or the burn clock.
    if (BurnFX && WaitingForMesh && Age < Duration)
    {
        RetryIn -= Delta;
        if (RetryIn <= 0)
            Ignite(C);
    }
    while ((Beats + 1) * Period <= Age + .00001f && Beats < 4096)
    {
        ++Beats;
        if (Attribute.IsValid() && !C->Adjust(Attribute, -Loss * Stacks))
            C->Report(TEXT("Missing burn attribute"));
    }
}
void UBurnBehavior::Ended_Implementation(UInteractionComponent *C, bool Cancelled)
{
    if (!Cancelled)
        C->EmitToSelf(GroveTags::BurnEnded, Strength, Cause.Direction);
}

UFreezeBehavior::UFreezeBehavior()
{
    BehaviorId = "Freeze";
    Lifetime = 4;
    Grants.AddTag(GroveTags::Frozen);
    BlockedBy.AddTag(GroveTags::Broken);
    Cancels.AddTag(GroveTags::Burning);
}
bool UFreezeBehavior::Execute_Implementation(UInteractionComponent *C, const FInteractionEvent &)
{
    if (RestrictMovement)
        C->LockMovement();
    if(Presentation!=EGrovePresentation::Legacy)return true;
    auto *Glow = NewObject<UPointLightComponent>(C->GetOwner());
    Glow->SetMobility(EComponentMobility::Movable);
    Glow->SetCastShadows(false);
    Glow->SetLightColor(Tint);
    Glow->SetIntensity(8500);
    Glow->SetAttenuationRadius(270);
    Glow->SetupAttachment(C->GetOwner()->GetRootComponent());
    Glow->RegisterComponent();
    Glow->SetWorldLocation(C->GetOwner()->GetActorLocation() + FVector(0, -55, 95));
    Light = Glow;
    return true;
}
void UFreezeBehavior::Stop()
{
    if (Light.IsValid())
        Light->DestroyComponent();
    Light.Reset();
    if (RestrictMovement)
        if (auto *C = Cast<UInteractionComponent>(GetOuter()))
            C->UnlockMovement();
}

UImpactBehavior::UImpactBehavior()
{
    BehaviorId = "Impact";
    Output = GroveTags::Impact;
}
FString UImpactBehavior::CheckTrigger(FGameplayTag) const
{
    if (FeedbackOnly)
        return {};
    if (!PositiveInteractionValue(Radius) || !PositiveInteractionValue(Strength) || !Output.IsValid() ||
        Targets == EInteractionGroup::None)
        return TEXT("Invalid impact geometry, filter, tag or strength");
    return {};
}
bool UImpactBehavior::Execute_Implementation(UInteractionComponent *C, const FInteractionEvent &E)
{
    if (!FeedbackOnly)
        C->SweepEvent(E, Segment, Targets, Radius, Output, Strength);
    return true;
}

UAreaEffectBehavior::UAreaEffectBehavior()
{
    BehaviorId = "AreaEffect";
    Output = GroveTags::Heat;
    Lifetime = 5;
    Grants.AddTag(GroveTags::Zone);
}
FString UAreaEffectBehavior::CheckTrigger(FGameplayTag) const
{
    if (!FMath::IsFinite(ResidualMarkSeconds) || ResidualMarkSeconds < 0 || ResidualMarkSeconds > 20)
        return TEXT("Residual mark duration must be in the range 0 to 20 s.");
    if (!PositiveInteractionValue(Radius) || !PositiveInteractionValue(Strength) || !Output.IsValid() ||
        Targets == EInteractionGroup::None || !PositiveInteractionValue(Period) || Period > Lifetime ||
        Lifetime / Period > 4096)
        return TEXT("Invalid area radius, filter, output or period");
    return {};
}
bool UAreaEffectBehavior::CoversPoint(FVector Point) const
{
    return Stacks > 0 && Path && !Point.ContainsNaN() && !Cause.Hit.ContainsNaN() &&
        PositiveInteractionValue(Radius) && FVector::DistSquaredXY(Cause.Hit, Point) <= FMath::Square(double(Radius));
}
bool UAreaEffectBehavior::Execute_Implementation(UInteractionComponent *C, const FInteractionEvent &E)
{
    if (Presentation==EGrovePresentation::Legacy && Effect)
        ZoneFX = UNiagaraFunctionLibrary::SpawnSystemAtLocation(C, Effect, E.Hit, FRotator::ZeroRotator,
                                                                FVector(Radius / 100), false);
    return true;
}
void UAreaEffectBehavior::Renew(UInteractionComponent *C, const FInteractionEvent &Event)
{
    Super::Renew(C, Event);
    if (auto *FX = ZoneFX.Get())
        FX->SetWorldLocation(Cause.Hit);
    else if (Presentation==EGrovePresentation::Legacy && Effect)
        Execute_Implementation(C, Event);
}
void UAreaEffectBehavior::Update_Implementation(UInteractionComponent *C, float)
{
    while ((Beats + 1) * Period <= Age + .00001f && Beats < 4096)
    {
        ++Beats;
        C->Pulse(this, Targets, Radius, Output, Strength * Stacks);
    }
}
void UAreaEffectBehavior::Stop()
{
    if (ZoneFX.IsValid())
        ZoneFX->DestroyComponent();
    ZoneFX.Reset();
}

UPushBehavior::UPushBehavior()
{
    BehaviorId = "Push";
}
FString UPushBehavior::CheckTrigger(FGameplayTag) const
{
    if (!PositiveInteractionValue(Force) || !FMath::IsFinite(Lift))
        return TEXT("Invalid impulse");
    return {};
}
bool UPushBehavior::Execute_Implementation(UInteractionComponent *C, const FInteractionEvent &E)
{
    auto *A = C->GetOwner();
    auto D = E.Direction.GetSafeNormal2D();
    if (D.IsNearlyZero())
        D = FVector::ForwardVector;
    const FVector V = D * Force + FVector::UpVector * Lift;
    if (auto *Character = Cast<ACharacter>(A))
    {
        auto *Move = Character->GetCharacterMovement();
        if (!Move || !Move->IsActive() || Move->MovementMode == MOVE_None)
        {
            C->Report(TEXT("Push needs an active CharacterMovement mode (MOVE_None)"));
            return false;
        }
        Character->LaunchCharacter(V, false, false);
    }
    else if (auto *Body = Cast<UPrimitiveComponent>(A->GetRootComponent()); Body && Body->IsSimulatingPhysics())
        Body->AddImpulse(V, NAME_None, true);
    else
    {
        C->Report(TEXT("Push needs Character or simulated body"));
        return false;
    }
    return true;
}

UExtinguishBehavior::UExtinguishBehavior()
{
    BehaviorId = "Extinguish";
    Clear.AddTag(GroveTags::Burning);
}
FString UExtinguishBehavior::CheckTrigger(FGameplayTag) const
{
    if (!AreaTarget.IsNone())
        return Seconds() > 0 || !Cancels.IsEmpty()
            ? TEXT("A contact-based area extinguish must be instant and have no extra cancellations.") : FString();
    if (Clear.IsEmpty())
        return TEXT("Choose an effect tag to cancel");
    return {};
}
bool UExtinguishBehavior::CanStart_Implementation(UInteractionComponent *C, const FInteractionEvent &E) const
{
    if (AreaTarget.IsNone())
        return true;
    if (!E.HasContact || !IsValid(C))
        return false;
    const auto *Area = Cast<UAreaEffectBehavior>(C->Instances.FindRef(AreaTarget).Get());
    return IsValid(Area) && Area->CoversPoint(E.Hit);
}
bool UExtinguishBehavior::Execute_Implementation(UInteractionComponent *C, const FInteractionEvent &E)
{
    if (!AreaTarget.IsNone())
    {
        // Revalidate after CanStart and any blueprint callbacks. Ending a specific zone
        // cannot clear a second overlapping area or the independent fire on its owner.
        auto *Area = Cast<UAreaEffectBehavior>(C->Instances.FindRef(AreaTarget).Get());
        if (!E.HasContact || !IsValid(Area) || !Area->CoversPoint(E.Hit))
            return false;
        C->EndAction(Area, true);
        return true;
    }
    C->CancelEffects(Clear);
    return true;
}

URegenerateBehavior::URegenerateBehavior()
{
    BehaviorId = "Regenerate";
    Lifetime = 3;
    Grants.AddTag(GroveTags::Restoring);
}
bool URegenerateBehavior::Execute_Implementation(UInteractionComponent *C, const FInteractionEvent &)
{
    return !RequireBroken || C->Tags.HasTag(GroveTags::Broken);
}
void URegenerateBehavior::Ended_Implementation(UInteractionComponent *C, bool Cancelled)
{
    if (!Cancelled)
        C->ReloadInteraction();
}
