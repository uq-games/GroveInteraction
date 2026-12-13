#include "Interaction/PresentationPlayer.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/AudioComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "Curves/CurveFloat.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundAttenuation.h"
#include "Engine/Engine.h"

namespace
{
using Mod = EGroveModule;
using Phase = EGroveVisualPhase;
using Point = EGrovePoint;
using Motion = EGroveMotion;
TAutoConsoleVariable<int32> Quality(TEXT("gis.VisualQuality"), 2, TEXT("0 silent, 1 low, 2 full"));
TAutoConsoleVariable<int32> Lights(TEXT("gis.LightLimit"), 6, TEXT("Per-world limit"));
FLinearColor Vec(FVector P)
{
    return FLinearColor(P.X, P.Y, P.Z, 1);
}
float Value(float Local, float Base)
{
    return Local < 0 ? Base : Local;
}
bool Follows(const FGroveTrack &T)
{
    return T.Phase == Phase::Active && T.Anchor != Point::Area;
}
int Limit(Mod M)
{
    if (M == Mod::Light)
        return Lights.GetValueOnGameThread();
    if (M == Mod::Audio)
        return 18;
    if (M == Mod::Ground || M == Mod::Reveal)
        return 1024;
    if (M == Mod::Niagara)
        return Quality.GetValueOnGameThread() == 1 ? 32 : 128;
    return Quality.GetValueOnGameThread() == 1 ? 72 : 340;
}
} // namespace
void UInteractionPresentationPlayer::Bind(AActor *Owner, FName Part, bool Preview, UStaticMeshComponent *Proxy)
{
    Clear();
    Subject = Owner;
    Selection = Part;
    EditorPreview = Preview;
    ProxyMesh = Proxy;
    Audible = !Preview;
    if (!SkipMaterial)
        SkipMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/GroveInteraction/Presentation/Materials/M_GI_Skip"), nullptr, LOAD_NoWarn);
    Budget = Owner->GetWorld()->GetSubsystem<UInteractionSubsystem>();
    Rebind();
}
void UInteractionPresentationPlayer::Rebind()
{
    Uncoat();
    for (auto &Clip : Clips)
        Clip.ContactBound = false;
    Geometry = FInteractionGeometry::Resolve(Subject.Get(), Selection);
    Mesh = ProxyMesh.IsValid() ? ProxyMesh : Geometry.Mesh;
    BoundAsset = Mesh.IsValid() ? Mesh->GetStaticMesh() : nullptr;
    Retry = .1f;
}
bool UInteractionPresentationPlayer::IsCoatedSlot(int32 Index) const
{
    return Surface && IsValid(PreviewCoat) && PreviewCoat->IsRegistered() && PreviewCoat->IsVisible() &&
           PreviewCoat->GetMaterial(Index) == Surface;
}
bool UInteractionPresentationPlayer::HasPreviewSurface() const
{
    for (int32 I = 0; IsValid(PreviewCoat) && I < PreviewCoat->GetNumMaterials(); ++I)
        if (IsCoatedSlot(I))
            return true;
    return false;
}

static bool IsOpaqueSlot(const UStaticMeshComponent *Target, int32 Slot)
{
    const UMaterialInterface *Mat = Target->GetMaterial(Slot);
    return Mat && Mat->GetBlendMode() == BLEND_Opaque;
}

bool UInteractionPresentationPlayer::CanCoat(const UStaticMeshComponent *Target, int32 Slot)
{
    if (!Target || Target->GetOverlayMaterial() || !IsOpaqueSlot(Target, Slot))
        return false;
    TArray<TObjectPtr<UMaterialInterface>> Overlays;
    Target->GetMaterialSlotsOverlayMaterial(Overlays);
    return !Overlays.IsValidIndex(Slot) || !Overlays[Slot];
}

// Keep the source (including asset and per-slot overlays) untouched in every world.
// A zero-opacity material hides leaf cards on the private render copy.
bool UInteractionPresentationPlayer::UpdateCoat(UStaticMeshComponent *Target, UMaterialInterface *Material)
{
    if (!Target || !Target->GetStaticMesh() || Target->GetOverlayMaterial() || !Material)
        return false;
    auto *Bus = Budget.Get();
    if (Bus)
    {
        auto *Other = Bus->SurfaceOwners.FindRef(Target).Get();
        if (Other && Other != this)
            return false;
    }
    SlotOverlays.Reset();
    Target->GetMaterialSlotsOverlayMaterial(SlotOverlays);
    auto Eligible = [&](int32 I) {
        return IsOpaqueSlot(Target, I) && (!SlotOverlays.IsValidIndex(I) || !SlotOverlays[I]);
    };
    const int32 Slots = Target->GetNumMaterials();
    int32 Allowed = 0;
    for (int32 I = 0; I < Slots; ++I)
        Allowed += Eligible(I) ? 1 : 0;
    if (!Allowed || (Allowed != Slots && !SkipMaterial))
        return false;
    if (!Surface)
    {
        Surface = UMaterialInstanceDynamic::Create(Material, this);
        if (!Surface)
            return false;
        PreviewCoat = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
        PreviewCoat->bDisallowNanite = true;
        PreviewCoat->SetCanEverAffectNavigation(false);
        PreviewCoat->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        PreviewCoat->SetGenerateOverlapEvents(false);
        PreviewCoat->SetMobility(EComponentMobility::Movable);
        PreviewCoat->SetCastShadow(false);
        PreviewCoat->SetStaticMesh(Target->GetStaticMesh());
        if (Bus)
            Bus->SurfaceOwners.Add(Target, this);
    }
    for (int32 I = 0; I < Slots; ++I)
    {
        UMaterialInterface *Desired = Eligible(I) ? Surface.Get() : SkipMaterial.Get();
        if (PreviewCoat->GetMaterial(I) != Desired)
            PreviewCoat->SetMaterial(I, Desired);
    }
    FTransform Space = Target->GetComponentTransform();
    Space.SetScale3D(Space.GetScale3D() * 1.001);
    PreviewCoat->SetWorldTransform(Space);
    PreviewCoat->SetVisibility(Target->IsVisible() && !Target->bHiddenInGame);
    if (!PreviewCoat->IsRegistered())
        PreviewCoat->RegisterComponentWithWorld(Target->GetWorld());
    return true;
}

void UInteractionPresentationPlayer::Uncoat()
{
    if (auto *Bus = Budget.Get(); Bus && Bus->SurfaceOwners.FindRef(Mesh).Get() == this)
        Bus->SurfaceOwners.Remove(Mesh);
    if (IsValid(PreviewCoat))
        PreviewCoat->DestroyComponent();
    PreviewCoat = nullptr;
    Surface = nullptr;
}
void UInteractionPresentationPlayer::Remove(FGroveClip &C)
{
    if (C.Started && C.Track.Module != Mod::Surface)
    {
        if (auto *Bus = Budget.Get())
            --Bus->VisualCounts.FindOrAdd(C.Track.Module);
        if (auto *Node = C.Node.Get())
        {
            if (auto *Audio = Cast<UAudioComponent>(Node))
                Audio->Stop();
            if (auto *FX = Cast<UNiagaraComponent>(Node))
                FX->DeactivateImmediate();
            Owned.RemoveSingleSwap(Node);
            Node->DestroyComponent();
        }
        ++Releases;
    }
    C.Node.Reset();
    C.Started = false;
}
void UInteractionPresentationPlayer::Clear()
{
    Uncoat();
    for (auto &C : Clips)
        Remove(C);
    Clips.Reset();
    Owned.Reset();
    if (IsValid(Carrier))
        Carrier->Destroy();
    Carrier = nullptr;
    Beat = 0;
    Mesh.Reset();
    BoundAsset.Reset();
    Subject.Reset();
    ProxyMesh.Reset();
    Budget.Reset();
}
void UInteractionPresentationPlayer::Schedule(UInteractionBehavior *B, const FInteractionEvent &E,
                                              const FGameplayTagContainer &Before, const FGameplayTagContainer &After,
                                              Phase Stage)
{
    auto *Style = B->LoadedStyle.Get();
    if (!Style)
        return;
    for (auto &T : Style->Tracks)
    {
        if (T.Phase != Stage || (T.RequiredBefore.IsValid() && !Before.HasTag(T.RequiredBefore)) ||
            (T.ExcludeBefore.IsValid() && Before.HasTag(T.ExcludeBefore)) ||
            (T.Detail && Quality.GetValueOnGameThread() < 2) || (T.Module == Mod::Audio && !Audible))
            continue;
        float Scale = T.Scale * B->VisualScale;
        if (auto *Override = B->TrackScales.Find(T.TrackId))
            Scale *= *Override;
        if (!FMath::IsFinite(Scale) || Scale <= 0)
            continue;
        float Density = T.Module == Mod::Cluster || T.Module == Mod::Debris
                            ? FMath::Clamp(Value(B->Density, Style->Density), 0.f, 3.f)
                            : 1.f;
        int Num = FMath::Clamp(FMath::RoundToInt(T.Count * Density), 0, 48);
        if (Quality.GetValueOnGameThread() == 1 && Num > 1)
            Num = FMath::Max(1, Num / 3);
        if (auto *Impact = Cast<UImpactBehavior>(B))
        {
            if (T.Anchor == Point::Segment && (!Impact->Segment || E.Start.Equals(E.Hit)))
                continue;
            if (T.Motion != Motion::Sweep && Impact->Segment && !E.Start.Equals(E.Hit))
                continue;
        }
        for (int I = 0; I < Num && Clips.Num() < 128; ++I)
        {
            auto &C = Clips.AddDefaulted_GetRef();
            C.Behavior = B;
            C.Style = Style;
            C.Track = T;
            C.Input = E;
            C.Before = Before;
            C.After = After;
            C.Generation = E.Target;
            C.Serial = Serial;
            C.Index = I;
            C.Stacks = FMath::Max(1, B->Stacks);
            C.Scale = FMath::Clamp(Scale, .01f, 12.f);
            C.Duration = Stage == Phase::Active ? FMath::Max(.01f, B->Seconds()) : FMath::Clamp(T.Duration, .01f, 12.f);
            float Fraction = (I + .5f) / Num;
            C.Age = -T.Start - (T.Anchor == Point::Segment ? Fraction * .19f : 0);
            C.Origin = T.Anchor == Point::Segment ? FMath::Lerp(E.Start, E.Hit, Fraction) : E.Hit;
            C.Normal = E.Normal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
            if (auto *Area = Cast<UAreaEffectBehavior>(B))
                C.Radius = Area->Radius;
            if (auto *Blast = Cast<UExplodeBehavior>(B))
            {
                C.Radius = Blast->Radius;
                C.Origin = Geometry.Bottom;
            }
            if (auto *Hit = Cast<UImpactBehavior>(B))
                C.Radius = Hit->Radius;
            FRandomStream Random(13013 + I * 181 + GetTypeHash(T.TrackId.ToString()));
            C.Scatter = Random.VRand();
            C.Scatter.Z = FMath::Abs(C.Scatter.Z);
            if (T.Module == Mod::Cluster)
            {
                float Z = .09f + .9f * Fraction;
                C.Scatter = FVector(FMath::Cos(I * 2.39996), FMath::Sin(I * 2.39996), Z);
                C.Scatter.Z = Z / FMath::Sqrt(1 - Z * Z);
                C.Scatter.Normalize();
            }
        }
    }
}
void UInteractionPresentationPlayer::Play(UInteractionBehavior *B, const FInteractionEvent &E,
                                          const FGameplayTagContainer &Before, const FGameplayTagContainer &After,
                                          bool Refresh)
{
    if (!Subject.IsValid() || !B->LoadedStyle || Quality.GetValueOnGameThread() <= 0)
        return;
    if (auto *Clear = Cast<UExtinguishBehavior>(B); Clear && (!Before.HasAny(Clear->Clear) || Before == After))
        return;
    if (Refresh)
    {
        for (auto &C : Clips)
            if (C.Behavior == B && C.Track.Phase == Phase::Active && C.Fade == 0)
            {
                C.Age = -C.Track.Start;
                C.Input = E;
                C.ContactBound = false;
                C.Stacks = B->Stacks;
                C.Origin = E.Hit;
                C.Finished = false;
                if (C.Track.Module == Mod::Ground)
                {
                    Remove(C);
                }
            }
        ++Updates;
    }
    else
    {
        ++Begins;
        ++Serial;
        Schedule(B, E, Before, After, Phase::Start);
        if (B->Seconds() > 0)
            Schedule(B, E, Before, After, Phase::Active);
    }
    Advance(0);
}
void UInteractionPresentationPlayer::Pulse(const UInteractionBehavior *B)
{
    if (!B->LoadedStyle)
        return;
    Beat = .16f;
    for (auto &C : Clips)
        if (C.Behavior == B && C.Track.Phase == Phase::Pulse && !C.Finished)
            return;
    Schedule(const_cast<UInteractionBehavior *>(B), B->Cause, {}, {}, Phase::Pulse);
}
void UInteractionPresentationPlayer::End(UInteractionBehavior *B, bool Cancel, bool Shatter)
{
    if (!B->LoadedStyle)
        return;
    bool Melt = B->IsA<UFreezeBehavior>() && !Shatter;
    for (auto &C : Clips)
        if (C.Behavior == B && C.Track.Phase == Phase::Active && C.Fade <= 0)
        {
            if ((Melt && (C.Track.Module == Mod::Surface || C.Track.Module == Mod::Cluster)) ||
                (!Cancel && C.Track.Module == Mod::Ground))
            {
                C.Track.Phase = Phase::End;
                C.Peak = C.Age;
                C.Fade = .35f;
                C.Age = 0;
                C.Duration = C.Fade;
            }
            else
                C.Finished = true;
        }
    if (!Shatter && (!Cancel || Melt))
        Schedule(B, B->Cause, {}, {}, Melt ? Phase::Thaw : Phase::End);
    Advance(0);
}
void UInteractionPresentationPlayer::Start(FGroveClip &C)
{
    auto &T = C.Track;
    auto *Owner = Subject.Get();
    UWorld *W = Owner->GetWorld();
    if (T.Module == Mod::Surface)
    {
        C.Started = true;
        return;
    }
    if (auto *Bus = Budget.Get(); Bus && Bus->VisualCounts.FindRef(T.Module) >= Limit(T.Module))
    {
        ++Dropped;
        C.Finished = true;
        return;
    }
    auto *Target = Mesh.Get();
    if (T.Module == Mod::Cluster)
    {
        if (!Target)
        {
            C.Finished = true;
            return;
        }
        FVector Mid = Target->Bounds.Origin;
        FHitResult H;
        FCollisionQueryParams Q(SCENE_QUERY_STAT(GroveCluster), true);
        auto Ray = C.Scatter * Target->Bounds.SphereRadius * 1.4;
        UStaticMeshComponent *Trace = Geometry.Mesh.Get();
        if (!Trace || !Trace->LineTraceComponent(H, Mid + Ray, Mid, Q))
        {
            // No UVs or CPU vertex buffer needed. Without a hit, keep the conforming surface only.
            C.Finished = true;
            return;
        }
        C.Origin = Target->GetComponentTransform().InverseTransformPosition(H.ImpactPoint);
        C.Normal = Target->GetComponentTransform().InverseTransformVectorNoScale(H.Normal);
    }
    if (T.Module == Mod::Ground || T.Motion == Motion::Drift)
    {
        auto P = T.Motion == Motion::Drift ? Geometry.Bottom : C.Origin;
        FCollisionQueryParams Q(SCENE_QUERY_STAT(GroveGround), false, Owner);
        FHitResult H;
        if (!W->LineTraceSingleByChannel(H, P + FVector(0, 0, 36), P - FVector(0, 0, 130), ECC_Visibility, Q) ||
            H.Normal.Z < .65)
        {
            if (!EditorPreview)
            {
                C.Finished = true;
                return;
            }
            C.Origin = P;
        }
        else
            C.Origin = H.ImpactPoint + FVector(0, 0, 1.2);
    }
    if (!IsValid(Carrier))
    {
        FActorSpawnParameters Args;
        Args.ObjectFlags = RF_Transient | RF_DuplicateTransient | RF_TextExportTransient;
        Args.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
#if WITH_EDITOR
        Args.bTemporaryEditorActor = EditorPreview;
        Args.bHideFromSceneOutliner = true;
#endif
        Carrier = W->SpawnActor<AActor>(Args);
        if (!Carrier)
        {
            C.Finished = true;
            return;
        }
    }
    USceneComponent *Node = nullptr;
    if (T.Module == Mod::Niagara && T.System)
    {
        auto *FX = NewObject<UNiagaraComponent>(Carrier, NAME_None, RF_Transient);
        FX->SetAsset(T.System);
        FX->SetAutoDestroy(false);
        FX->bAutoActivate = false;
        Node = FX;
    }
    else if (T.Module == Mod::Light)
    {
        auto *Light = NewObject<UPointLightComponent>(Carrier, NAME_None, RF_Transient);
        Light->SetCastShadows(false);
        Light->SetLightColor(T.Color);
        Light->SetAttenuationRadius(325);
        Node = Light;
    }
    else if (T.Module == Mod::Audio && T.Sound)
    {
        auto *Audio = NewObject<UAudioComponent>(Carrier, NAME_None, RF_Transient);
        Audio->SetSound(T.Sound);
        Audio->bAutoActivate = false;
        Audio->bAutoDestroy = false;
        Audio->bOverrideAttenuation = true;
        Audio->AttenuationOverrides.AttenuationShapeExtents.X = 190;
        Audio->AttenuationOverrides.FalloffDistance = 1600;
        Audio->SetVolumeMultiplier(.72f);
        Node = Audio;
    }
    else if (T.Module == Mod::Reveal ? BoundAsset.IsValid() : IsValid(T.Mesh.Get()))
    {
        auto *Part = NewObject<UStaticMeshComponent>(Carrier, NAME_None, RF_Transient);
        if (T.Module == Mod::Reveal)
            Part->bDisallowNanite = true;
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetGenerateOverlapEvents(false);
        Part->SetCanEverAffectNavigation(false);
        Part->SetCastShadow(false);
        Part->ComponentTags.Add("InteractionIgnore");
        Part->SetMobility(EComponentMobility::Movable);
        UStaticMesh *Shape = T.Module == Mod::Reveal ? BoundAsset.Get() : T.Mesh.Get();
        if (!IsValid(Shape) || !Part->SetStaticMesh(Shape))
        {
            C.Finished = true;
            return;
        }
        if (T.Material)
        {
            UMaterialInterface *Mat = T.Material;
            if (T.Module == Mod::Ground || T.Module == Mod::Reveal)
            {
                auto *MID = UMaterialInstanceDynamic::Create(Mat, Part);
                MID->SetVectorParameterValue("Hue", T.Color);
                auto Bounds = Shape->GetBoundingBox();
                MID->SetScalarParameterValue("Low", Bounds.Min.Z);
                MID->SetScalarParameterValue("Span", Bounds.GetSize().Z);
                Mat = MID;
            }
            for (int I = 0; I < Part->GetNumMaterials(); ++I)
            {
                if (T.Module != Mod::Reveal || (Target && IsOpaqueSlot(Target, I)))
                    Part->SetMaterial(I, Mat);
                else if (SkipMaterial)
                    Part->SetMaterial(I, SkipMaterial);
            }
        }
        Node = Part;
    }
    if (!Node)
    {
        C.Finished = true;
        return;
    }
    C.Started = true;
    C.Node = Node;
    Owned.Add(Node);
    ++Created;
    if (auto *Bus = Budget.Get())
        ++Bus->VisualCounts.FindOrAdd(T.Module);
    Node->SetMobility(EComponentMobility::Movable);
    Node->SetWorldLocation(Owner->GetActorLocation());
    Node->RegisterComponent();
    Render(C);
    if (auto *FX = Cast<UNiagaraComponent>(Node))
    {
        FX->Activate(true);
        if (EditorPreview)
        {
            FX->SetAgeUpdateMode(ENiagaraAgeUpdateMode::DesiredAge);
            FX->SetSeekDelta(1.f / 30);
            FX->SetMaxSimTime(.012f);
        }
    }
    if (auto *Audio = Cast<UAudioComponent>(Node))
        Audio->Play();
}
void UInteractionPresentationPlayer::Render(FGroveClip &C)
{
    auto *Owner = Subject.Get();
    auto *B = C.Behavior.Get();
    auto *D = C.Style.Get();
    auto *Target = Mesh.Get();
    auto &T = C.Track;
    const float t = FMath::Clamp(C.Age / C.Duration, 0.f, 1.f);
    const float curve = T.Curve ? T.Curve->GetFloatValue(t) : 1;
    const float growth = FMath::Max(.001f, Value(B->Growth, D->Growth));
    const float frost = FMath::Clamp((C.Fade > 0 ? C.Peak : C.Age) / growth, 0.f, 1.f) * (C.Fade > 0 ? 1 - t : 1);
    float scale = C.Scale * curve * FMath::Min(1.85f, 1 + .2f * (C.Stacks - 1));
    const FVector Center = Target ? Target->Bounds.Origin : Owner->GetActorLocation();
    const FTransform Space = Target ? Target->GetComponentTransform() : Owner->GetActorTransform();
    FBox Box = BoundAsset.IsValid() ? BoundAsset->GetBoundingBox() : FBox(FVector(-40), FVector(40));
    FVector Foot = Box.GetCenter();
    Foot.Z = Box.Min.Z;
    FVector Top = Foot;
    Top.Z = Box.Max.Z;
    FVector Contact = C.Input.HasContact ? C.Input.Hit : Center;
    if (T.Module == Mod::Surface)
    {
        if (!Coated && !UpdateCoat(Target, T.Material))
            return;
        Coated = true;
        auto *MID = Surface.Get();
        MID->SetVectorParameterValue("Dimensions", Vec(Space.GetScale3D()));
        if (T.Motion == Motion::Frost)
        {
            if (!C.ContactBound)
            {
                C.LocalContact = Space.InverseTransformPosition(Contact);
                C.ContactBound = true;
            }
            Contact = Space.TransformPosition(C.LocalContact);
            MID->SetVectorParameterValue("Origin", Vec(C.LocalContact));
            MID->SetScalarParameterValue("Reach", Target->Bounds.SphereRadius + FVector::Dist(Contact, Center));
            MID->SetVectorParameterValue("Hue", D->Tint);
            if (D->Pattern)
                MID->SetTextureParameterValue("FrostMap", D->Pattern);
            MID->SetScalarParameterValue("Coat", Value(B->Thickness, D->Thickness) * scale);
            MID->SetScalarParameterValue("Frost", frost);
        }
        if (T.Motion == Motion::Burn)
            MID->SetScalarParameterValue("Char", FMath::Min(1.f, .2f + C.Age));
        if (T.Motion == Motion::Wet)
            MID->SetScalarParameterValue("Wet", 1 - t);
        if (T.Motion == Motion::Crack)
            MID->SetScalarParameterValue("Crack", 1 - t);
        return;
    }
    auto *Node = C.Node.Get();
    if (!Node)
        return;
    FVector P = Center;
    switch (T.Anchor)
    {
    case Point::Actor:
        P = Owner->GetActorLocation();
        break;
    case Point::Base:
        P = Space.TransformPosition(Foot);
        break;
    case Point::Socket:
        if (Target && Target->DoesSocketExist(T.Socket))
            P = Target->GetSocketLocation(T.Socket);
        break;
    case Point::Height:
    case Point::Crown: {
        float Ratio = T.Height;
        auto *Fire = Cast<UBurnBehavior>(B);
        if (Fire)
        {
            if (Fire->Anchor == EGroveAnchor::Bottom)
                Ratio = 0;
            if (Fire->Anchor == EGroveAnchor::Center)
                Ratio = .5f;
            if (Fire->Anchor == EGroveAnchor::Height)
                Ratio = Fire->HeightPercent * .01f;
        }
        P = Space.TransformPosition(FMath::Lerp(Foot, Top, FMath::Clamp(Ratio, 0.f, 1.f)));
        if (Fire)
        {
            if (Target && Fire->Anchor == EGroveAnchor::Socket && Target->DoesSocketExist(Fire->FlameSocket))
                P = Target->GetSocketLocation(Fire->FlameSocket);
            P += Space.TransformVector(Fire->LocalOffset);
            scale *= FMath::Clamp(Fire->FlameScale *
                                      (Fire->ScaleByHeight ? float(Space.TransformVector(Top - Foot).Size() / 500) : 1),
                                  .23f, Fire->MaxScale);
        }
        break;
    }
    case Point::Area:
    case Point::Segment:
        P = C.Origin;
        break;
    case Point::Hit:
        P = Contact;
        break;
    default:
        break;
    }
    FQuat Rot = FQuat::Identity;
    if (T.Module == Mod::Cluster)
    {
        float g = FMath::Clamp((frost - .36f - .15f * C.Scatter.Z) * 2.05f, 0.f, 1.f);
        P = Space.TransformPosition(C.Origin) - FVector(0, 0, C.Fade > 0 ? t * t * 45 : 0);
        Rot = FQuat::FindBetweenNormals(FVector::UpVector, Space.TransformVectorNoScale(C.Normal).GetSafeNormal());
        scale *= g * (.46f + C.Scatter.Z * .43f) * FMath::Clamp(float(Geometry.Size.GetMax() / 240), .35f, 1.9f);
    }
    if (T.Module == Mod::Debris)
    {
        float q = T.Motion == Motion::Gather ? 1 - t : t;
        FVector Dn = C.Input.Direction.GetSafeNormal2D();
        FVector Path = C.Scatter * (125 + 18 * (C.Index % 6)) + Dn * 95;
        P += Path * q + FVector(0, 0, 135 * q - 420 * q * q);
        Rot = FQuat(C.Scatter, q * 6) * FQuat(FVector::RightVector, C.Index * 1.8);
        scale *= (.32f + .19f * (C.Index % 5)) * FMath::Min(1.f, 4 * (1 - t));
    }
    if (T.Module == Mod::Reveal && Target)
    {
        Node->SetWorldTransform(Space);
        auto *Part = CastChecked<UStaticMeshComponent>(Node);
        for (int32 I = 0; I < Part->GetNumMaterials(); ++I)
            if (auto *MID = Cast<UMaterialInstanceDynamic>(Part->GetMaterial(I)))
            {
                MID->SetScalarParameterValue("Phase", T.Motion == Motion::Crack ? 1 - t : t);
                break;
            }
        return;
    }
    if (T.Module == Mod::Ground)
    {
        float g = T.Motion == Motion::Expand ? FMath::Min(1.f, C.Age / .35f) : 1;
        scale *= C.Radius / 50 * g;
        if (auto *MID = Cast<UMaterialInstanceDynamic>(CastChecked<UStaticMeshComponent>(Node)->GetMaterial(0)))
        {
            float energy = C.Fade > 0 ? 1 - t : T.Motion == Motion::Expand ? FMath::Max(0.f, 1 - 2 * t) : 1;
            MID->SetScalarParameterValue("Beat", Beat * 6);
            MID->SetScalarParameterValue("Glow", energy);
            MID->SetScalarParameterValue("OpacityScale", C.Fade > 0 || T.Motion == Motion::Expand ? 1 - t : 1);
        }
    }
    if (T.Module == Mod::Niagara)
    {
        if (T.Motion == Motion::Wake)
        {
            auto Dir = C.Input.Direction.GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
            Rot = FQuat::FindBetweenNormals(FVector::UpVector, -Dir);
            P -= Dir * (24 + 80 * t);
        }
        if (T.Motion == Motion::Drift)
            P = C.Origin;
        if (T.Anchor == Point::Area)
            scale *= C.Radius / 100;
        if (T.Anchor == Point::Segment)
            scale *= FMath::Clamp(C.Radius / 65, .42f, 2.f);
        if (T.Motion == Motion::Gather)
            P = Space.TransformPosition(FMath::Lerp(Foot, Top, t));
        if (EditorPreview)
            CastChecked<UNiagaraComponent>(Node)->SetDesiredAge(FMath::Min(C.Age, 2.f));
    }
    if (auto *L = Cast<UPointLightComponent>(Node))
        L->SetIntensity(FMath::Min(32000.f, 17000 * scale * (1 - t) * (1 - t)));
    if (auto *Audio = Cast<UAudioComponent>(Node))
        Audio->SetVolumeMultiplier(FMath::Min(.8f, scale * FMath::Min(1.f, (C.Duration - C.Age) * 12)));
    FVector Axis(FMath::Max(.0001f, scale));
    if (T.Module == Mod::Debris && !C.Before.HasTag(GroveTags::Frozen))
        Axis *= FVector(1.54 + .12 * (C.Index % 3), 1.27, .53 + .15 * (C.Index % 5));
    Node->SetWorldTransform(FTransform(Rot, P + Space.TransformVector(T.Offset), Axis));
}
void UInteractionPresentationPlayer::Advance(float Seconds)
{
    if (!Subject.IsValid())
    {
        Clear();
        return;
    }
    if (Quality.GetValueOnGameThread() <= 0)
    {
        Bind(Subject.Get(), Selection, EditorPreview, ProxyMesh.Get());
        return;
    }
    Beat = FMath::Max(0.f, Beat - Seconds);
    auto *Comp = Cast<UInteractionComponent>(GetOuter());
    Retry -= Seconds;
    if ((Mesh.IsValid() && (!Mesh->IsRegistered() || Mesh->GetStaticMesh() != BoundAsset.Get())) ||
        (!Mesh.IsValid() && Retry <= 0) || (Comp && Comp->MeshComponent != Selection))
    {
        if (Comp)
            Selection = Comp->MeshComponent;
        for (auto &C : Clips)
        {
            if (C.Finished)
                continue;
            // A one-shot outline is a copy of the old mesh, not free-flying debris.
            // Retire it on replacement. Only active scans may bind to the new shape.
            if (C.Track.Module == Mod::Reveal && !Follows(C.Track))
                C.Finished = true;
            else if (Follows(C.Track) && C.Track.Module != Mod::Audio)
                Remove(C);
        }
        Rebind();
    }
    Coated = false;
    if (Surface)
    {
        for (FName Key : {FName("Char"), FName("Wet"), FName("Frost"), FName("Crack")})
            Surface->SetScalarParameterValue(Key, 0);
    }
    for (auto &C : Clips)
    {
        if (!C.Behavior.IsValid() || !C.Style.IsValid())
            C.Finished = true;
        if (!EditorPreview && Subject->IsHidden() && Follows(C.Track) && C.Track.Motion != Motion::Gather)
            C.Finished = true;
        C.Age += Seconds;
        if (C.Track.Phase != Phase::Active && C.Age >= C.Duration)
            C.Finished = true;
        if (C.Finished || C.Age < 0)
            continue;
        if (!Mesh.IsValid() && Follows(C.Track) && C.Track.Motion != Motion::Gather && !Subject->IsA<APawn>())
            continue;
        // A missing target is recoverable. Keep the original clock while waiting for a rebind.
        if (C.Track.Module == Mod::Reveal && !BoundAsset.IsValid())
            continue;
        if (!C.Started)
            Start(C);
        if (C.Started)
            Render(C);
    }
    if (!Coated)
        Uncoat();
    Clips.RemoveAll([&](FGroveClip &C) {
        if (!C.Finished)
            return false;
        Remove(C);
        return true;
    });
    if (Clips.IsEmpty() && IsValid(Carrier))
    {
        Carrier->Destroy();
        Carrier = nullptr;
    }
}
