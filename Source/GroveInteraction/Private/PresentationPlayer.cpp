#include "Interaction/PresentationPlayer.h"
#include "MaterialDomain.h"
#include "GroveFragmentMotion.h"
#include "GroveBranchSway.h"
#include "GroveBranchFloor.h"
#include "GroveFuelPath.h"
#include "GroveScorch.h"
#include "GroveIceMarks.h"
#include "GroveInstanceGroup.h"
#include "GroveGround.h"
#include "GroveRunoff.h"
#include "GroveFrostRenderer.h"
#include "GroveContactShade.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/AudioComponent.h"
#include "Components/DecalComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "Curves/CurveFloat.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundAttenuation.h"
#include "Engine/Engine.h"
#include "Engine/VolumeTexture.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Misc/ScopeExit.h"

namespace
{
using Mod = EGroveModule;
using Phase = EGroveVisualPhase;
using Point = EGrovePoint;
using Motion = EGroveMotion;
TAutoConsoleVariable<int32> Quality(TEXT("gis.VisualQuality"), 2, TEXT("0 silent, 1 low, 2 full"));
TAutoConsoleVariable<int32> Lights(TEXT("gis.LightLimit"), 6, TEXT("Per-world limit"));
TAutoConsoleVariable<int32> SoftFlash(TEXT("gis.SoftFlash"), 1,
    TEXT("Apply authored source radius and pulse envelope to new contact flashes; zero restores the point source."));
TAutoConsoleVariable<int32> StemHeat(TEXT("gis.StemHeat"), 1,
    TEXT("Allow detailed timber to leave a local light and ground mark as the lower trunk catches."));
TAutoConsoleVariable<int32> BranchFireEnabled(TEXT("gis.BoughFire"), 1,
    TEXT("Ignite optional GroveFuel01..12 sockets on detailed timber. Zero leaves the main stem track alone."));
TAutoConsoleVariable<int32> BoughLimit(TEXT("gis.BoughLimit"), 24,
    TEXT("Maximum detailed branch fires per world, including cooling tails. Clamped to 0..48."));
TAutoConsoleVariable<int32> BoughContact(TEXT("gis.BoughContact"), 1,
    TEXT("Use collapse terrain samples to bend supported branches. Evaluated on a new collapse."));
TAutoConsoleVariable<int32> WaterSpray(TEXT("gis.WaterSpray"), 1,
    TEXT("Use one instanced droplet burst and its linked terrain patch on detailed water hits."));
TAutoConsoleVariable<int32> ContactThaw(TEXT("gis.ContactThaw"), 1,
    TEXT("Dissolve the existing ice from the water hit outwards on compatible full-detail surfaces."));
TAutoConsoleVariable<int32> SeamFieldEnabled(TEXT("gis.SeamField"), 1,
    TEXT("Bind baked exposed cut edges during thermal stress on full detail. Zero restores procedural stress."));
TAutoConsoleVariable<int32> UseInstances(TEXT("gis.InstanceCopies"), 1,
    TEXT("Group compatible opaque crystal and debris copies in new effects. 0 uses individual components."));
TAutoConsoleVariable<int32> ScreenDetail(TEXT("gis.ScreenDetail"), 1,
    TEXT("Adapt the number of small frost clusters at application time to the largest local view. 0 = fixed."));
TAutoConsoleVariable<int32> InstanceFrost(TEXT("gis.InstanceFrost"), 1,
    TEXT("Share compatible opaque ice surfaces across nearby subjects. Zero forces standalone render copies."));
TAutoConsoleVariable<int32> ContactShadeLimit(TEXT("gis.ContactShade"), 6,
    TEXT("Maximum new ground contact projections for simultaneous breakups per world. 0 disables, capped at 12."));

// Sample once at application, never pop crystals in or out as the orbit camera moves.
// Keep the silhouette and material, including on objects with no local view (previews, commandlets).
float ClusterFraction(const UStaticMeshComponent *Mesh)
{
    if (!Mesh || !Mesh->GetWorld() || ScreenDetail.GetValueOnGameThread() == 0)
        return 1.f;
    double Pixels = -1.;
    for (auto It = Mesh->GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        const auto *PC = It->Get();
        if (!PC || !PC->IsLocalController() || !PC->PlayerCameraManager)
            continue;
        const auto &View = PC->PlayerCameraManager->GetCameraCacheView();
        int32 Width = 0, Height = 0;
        PC->GetViewportSize(Width, Height);
        if (!Width || !Height || View.FOV < 1 || View.FOV >= 179)
            continue;
        const double Span = View.ProjectionMode == ECameraProjectionMode::Orthographic ? .5 * View.OrthoWidth :
            FVector::Distance(Mesh->Bounds.Origin, View.Location) * FMath::Tan(FMath::DegreesToRadians(View.FOV * .5));
        if (Span < 1)
            return 1.f;
        Pixels = FMath::Max(Pixels, Mesh->Bounds.SphereRadius * Width / Span);
    }
    return Pixels < 0 ? 1.f : float(.14 + .86 * FMath::SmoothStep(24., 162., Pixels));
}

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
float AlignedLength(const FGroveTrack &T)
{
    if (!T.AlignSoundToEnd || T.Phase != Phase::Active || T.Module != Mod::Audio || !T.Sound || T.Sound->IsLooping())
        return 0;
    const float Length = T.Sound->GetDuration();
    return FMath::IsFinite(Length) && Length > 0 ? Length : 0.f;
}
float CueDelay(const FGroveTrack &T, float Lifetime)
{
    const float Length = AlignedLength(T);
    return Length > 0 ? FMath::Max(T.Start, Lifetime - Length) : T.Start;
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
    ReleaseBranches();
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
    if (FrostSlot)
        return SurfaceSource && FrostSlot->Index() != INDEX_NONE && Index >= 0 && Index < FrostSlot->Mesh->GetNumMaterials();
    return Surface && IsValid(PreviewCoat) && PreviewCoat->IsRegistered() && PreviewCoat->IsVisible() &&
           PreviewCoat->GetMaterial(Index) == Surface;
}
bool UInteractionPresentationPlayer::HasPreviewSurface() const
{
    if (FrostSlot)
        return IsCoatedSlot(0);
    for (int32 I = 0; IsValid(PreviewCoat) && I < PreviewCoat->GetNumMaterials(); ++I)
        if (IsCoatedSlot(I))
            return true;
    return false;
}
UInstancedStaticMeshComponent *UInteractionPresentationPlayer::SharedFrostMesh() const
{
    return FrostSlot ? FrostSlot->Mesh.Get() : nullptr;
}
int32 UInteractionPresentationPlayer::SharedFrostIndex() const
{
    return FrostSlot ? FrostSlot->Index() : INDEX_NONE;
}
void UInteractionPresentationPlayer::ReleaseFrostSlot()
{
    if (FrostSlot)
    {
        FrostSlot->Release();
        FrostSlot.Reset();
    }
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
bool UInteractionPresentationPlayer::UpdateCoat(UStaticMeshComponent *Target, const FGroveClip &Clip)
{
    auto *Material = Clip.Track.Material.Get();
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
    ON_SCOPE_EXIT { SlotOverlays.Reset(); };
    auto Eligible = [&](int32 I) {
        return IsOpaqueSlot(Target, I) && (!SlotOverlays.IsValidIndex(I) || !SlotOverlays[I]);
    };
    const int32 Slots = Target->GetNumMaterials();
    int32 Allowed = 0;
    uint64 OpaqueMask = 0;
    for (int32 I = 0; I < Slots; ++I)
        if (Eligible(I))
        {
            ++Allowed;
            if (I < 64)
                OpaqueMask |= uint64(1) << I;
        }
    if (!Allowed || (Allowed != Slots && !SkipMaterial))
        return false;
    if (SurfaceSource && SurfaceSource != Material)
        Uncoat();
    if (!SurfaceSource)
    {
        SurfaceSource = Material;
        float Bias = 0;
        HasViewBias = Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ShellViewBias")), Bias) && Bias > 0;
        if (Bus)
            Bus->SurfaceOwners.Add(Target, this);
    }
    // Keep only the resolved parameters during a shared freeze. A fracture
    // materializes the last visible state synchronously before cancelling it.
    auto *Batch = Clip.Track.FrostBatch.Get();
    if (Batch && Bus && !EditorPreview && Allowed == Slots && Slots <= 16 && InstanceFrost.GetValueOnGameThread() &&
        !IceMarks && !Clip.Rinsing && Clip.Track.Motion == Motion::Frost && Clip.Style.IsValid() &&
        Target->IsVisible() && !Target->bHiddenInGame && Target->GetComponentTransform().GetScale3D().GetMin() > .0001 &&
        !Clips.ContainsByPredicate([&](const FGroveClip &Other) {
            return &Other != &Clip && !Other.Finished && Other.Track.Module == Mod::Surface;
        }))
    {
        if (!Bus->FrostRenderer)
            Bus->FrostRenderer = NewObject<UGroveFrostRenderer>(Bus);
        if (Bus->FrostRenderer->Bind(FrostSlot, *Target, Batch, Clip.Style->Pattern))
        {
            if (IsValid(PreviewCoat))
                PreviewCoat->DestroyComponent();
            PreviewCoat = nullptr;
            return true;
        }
    }
    ReleaseFrostSlot();
    if (!Surface)
    {
        Surface = UMaterialInstanceDynamic::Create(Material, this);
        if (!Surface)
            return false;
        HasAppliedSurface = false;
    }
    if (!IsValid(PreviewCoat))
    {
        PreviewCoat = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
        PreviewCoat->bDisallowNanite = true;
        PreviewCoat->SetCanEverAffectNavigation(false);
        PreviewCoat->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        PreviewCoat->SetGenerateOverlapEvents(false);
        PreviewCoat->SetMobility(EComponentMobility::Movable);
        PreviewCoat->SetCastShadow(false);
        PreviewCoat->SetStaticMesh(Target->GetStaticMesh());
    }
    for (int32 I = 0; I < Slots; ++I)
    {
        const bool Draw = I < 64 ? (OpaqueMask & (uint64(1) << I)) != 0 : Eligible(I);
        UMaterialInterface *Desired = Draw ? Surface.Get() : SkipMaterial.Get();
        if (PreviewCoat->GetMaterial(I) != Desired)
            PreviewCoat->SetMaterial(I, Desired);
    }
    FTransform Space = Target->GetComponentTransform();
    if (!HasViewBias)
        Space.SetScale3D(Space.GetScale3D() * 1.001);
    if (!PreviewCoat->GetComponentTransform().Equals(Space))
        PreviewCoat->SetWorldTransform(Space);
    const bool Visible = Target->IsVisible() && !Target->bHiddenInGame;
    if (Visible != PreviewCoat->IsVisible())
        PreviewCoat->SetVisibility(Visible);
    if (!PreviewCoat->IsRegistered())
        PreviewCoat->RegisterComponentWithWorld(Target->GetWorld());
    return true;
}

void UInteractionPresentationPlayer::Uncoat()
{
    ReleaseFrostSlot();
    IceMarks.Reset();
    if (auto *Bus = Budget.Get(); Bus && Bus->SurfaceOwners.FindRef(Mesh).Get() == this)
        Bus->SurfaceOwners.Remove(Mesh);
    if (IsValid(PreviewCoat))
        PreviewCoat->DestroyComponent();
    PreviewCoat = nullptr;
    Surface = nullptr;
    SurfaceSource = nullptr;
    HasAppliedSurface = false;
}

UMaterialInstanceDynamic *UInteractionPresentationPlayer::SurfaceForTransfer()
{
    if (!Surface && FrostSlot && SurfaceSource && HasAppliedSurface)
    {
        Surface = UMaterialInstanceDynamic::Create(SurfaceSource, this);
        if (Surface)
        {
            const FCoating Visible = AppliedSurface;
            HasAppliedSurface = false;
            ApplyPrivateSurface(Visible);
        }
    }
    return Surface.Get();
}

void UInteractionPresentationPlayer::CommitSurface()
{
    const auto &Next = PendingSurface;
    if (FrostSlot)
    {
        float Data[FGroveFrostSlot::Width] = {
            Next.Dimensions.R, Next.Dimensions.G, Next.Dimensions.B,
            Next.Origin.R, Next.Origin.G, Next.Origin.B,
            Next.HeightPlane.R, Next.HeightPlane.G, Next.HeightPlane.B, Next.HeightPlane.A,
            Next.Reach, Next.Coat, Next.Hue.R, Next.Hue.G, Next.Hue.B, Next.Frost, Next.FrostRate, 0.f
        };
        InstanceWrites += FrostSlot->Write(Data, Budget.IsValid() ? Budget->PresentationClock() : 0., ClockWrites);
        if (!Surface)
        {
            AppliedSurface = Next;
            HasAppliedSurface = true;
            return;
        }
    }
    ApplyPrivateSurface(Next);
}

void UInteractionPresentationPlayer::ApplyPrivateSurface(const FCoating &Next)
{
    const auto &Prev = AppliedSurface;
    auto Scalar = [this](const TCHAR *Key, float Value, float Old) {
        if (!HasAppliedSurface || Value != Old)
        {
            Surface->SetScalarParameterValue(Key, Value);
            ++SurfaceWrites;
        }
    };
    auto Vector = [this](const TCHAR *Key, const FLinearColor &Value, const FLinearColor &Old) {
        if (!HasAppliedSurface || Value != Old)
        {
            Surface->SetVectorParameterValue(Key, Value);
            ++SurfaceWrites;
        }
    };
    Vector(TEXT("Dimensions"), Next.Dimensions, Prev.Dimensions);
    Vector(TEXT("Origin"), Next.Origin, Prev.Origin);
    Scalar(TEXT("Reach"), Next.Reach, Prev.Reach);
    Vector(TEXT("Hue"), Next.Hue, Prev.Hue);
    Scalar(TEXT("Coat"), Next.Coat, Prev.Coat);
    if (Next.Pattern != Prev.Pattern || !HasAppliedSurface)
    {
        if (Next.Pattern.IsValid() || (HasAppliedSurface && Prev.Pattern.IsValid()))
        {
            Surface->SetTextureParameterValue(TEXT("FrostMap"), Next.Pattern.Get());
            ++SurfaceWrites;
        }
    }
    Scalar(TEXT("Char"), Next.Char, Prev.Char);
    if (Next.Fuel > 0 || Prev.Fuel > 0)
    {
        Scalar(TEXT("Fuel"), Next.Fuel, Prev.Fuel);
        if (Next.Fuel == 2)
            Vector(TEXT("WoodAxis"), Next.WoodAxis, Prev.WoodAxis);
        if (Next.FuelMask != Prev.FuelMask || (!HasAppliedSurface && Next.FuelMask.IsValid()))
        {
            Surface->SetTextureParameterValue(TEXT("FuelMap"), Next.FuelMask.Get());
            ++SurfaceWrites;
        }
    }
    if (Next.Wet > 0 || Prev.Wet > 0)
        Vector(TEXT("WetSite"), Next.WetSite, Prev.WetSite);
    if (Next.HasFrost || Prev.HasFrost || Next.Wet > 0 || Prev.Wet > 0)
        Vector(TEXT("HeightPlane"), Next.HeightPlane, Prev.HeightPlane);
    Scalar(TEXT("Wet"), Next.Wet, Prev.Wet);
    if (Next.Rinse > 0 || Prev.Rinse > 0)
        Scalar(TEXT("Rinse"), Next.Rinse, Prev.Rinse);
    if (Next.Crack > 0 || Prev.Crack > 0)
    {
        Vector(TEXT("ShockContact"), Next.ShockContact, Prev.ShockContact);
        if (Next.Seams.IsValid() || Prev.Seams.IsValid() || Prev.SeamOrigin.A > 0)
        {
            Vector(TEXT("SeamOrigin"), Next.SeamOrigin, Prev.SeamOrigin);
            Vector(TEXT("SeamScale"), Next.SeamScale, Prev.SeamScale);
            if (Next.Seams != Prev.Seams || !HasAppliedSurface)
            {
                Surface->SetTextureParameterValue(TEXT("SeamMap"), Next.Seams.Get());
                ++SurfaceWrites;
            }
        }
    }
    Scalar(TEXT("Crack"), Next.Crack, Prev.Crack);
    Scalar(TEXT("Frost"), Next.Frost, Prev.Frost);
    AppliedSurface = Next;
    HasAppliedSurface = true;
}
void UInteractionPresentationPlayer::Remove(FGroveClip &C)
{
    if (C.Started && C.Track.Module != Mod::Surface)
    {
        if (auto *Bus = Budget.Get())
        {
            Bus->VisualCounts.FindOrAdd(C.Track.Module) -= C.Runoff && C.Track.Module == Mod::Debris ? C.Copies : 1;
            if (C.Track.Motion == Motion::ContactShade)
                Bus->ContactShades = FMath::Max(0, Bus->ContactShades - 1);
            if (C.Fuel)
                Bus->BoughEmitters = FMath::Max(0, Bus->BoughEmitters - 1);
        }
        bool Last = true;
        if (C.Group && C.Instance != INDEX_NONE)
        {
            Last = C.Group->Leave(C.Instance);
            if (!Last && C.Node.IsValid() && C.Group->Write(C.Instance,
                FTransform(FQuat::Identity, C.Node->GetComponentLocation(), FVector::ZeroVector)))
                DirtyGroups.Add(C.Group);
            C.Instance = INDEX_NONE;
        }
        if (auto *Node = C.Node.Get(); Last && Node)
        {
            if (auto *Audio = Cast<UAudioComponent>(Node))
                Audio->Stop();
            if (auto *FX = Cast<UNiagaraComponent>(Node))
                FX->DeactivateImmediate();
            Owned.RemoveSingleSwap(Node);
            Node->DestroyComponent();
        }
        if (Last)
            ++Releases;
    }
    C.Node.Reset();
    C.Started = false;
    C.GrowthComplete = false;
    if (C.Track.Module == Mod::Cluster)
        C.ContactBound = false;
}
void UInteractionPresentationPlayer::ReleaseBranches()
{
    if (BranchFloor)
        BranchFloor->Release(Mesh.Get());
    BranchFloor.Reset();
    if (Branches)
        Branches->Release(Mesh.Get());
    Branches.Reset();
    if (Scorch)
        Scorch->Release(Mesh.Get());
    Scorch.Reset();
}
void UInteractionPresentationPlayer::Clear()
{
    ReleaseBranches();
    Uncoat();
    for (auto &C : Clips)
        Remove(C);
    Clips.Reset();
    DirtyGroups.Reset();
    Owned.Reset();
    SlotOverlays.Reset();
    if (IsValid(Carrier))
        Carrier->Destroy();
    Carrier = nullptr;
    Beat = 0;
    Mesh.Reset();
    BoundAsset.Reset();
    Subject.Reset();
    ProxyMesh.Reset();
    PreviewFracture.Reset();
    Budget.Reset();
}
void UInteractionPresentationPlayer::Schedule(UInteractionBehavior *B, const FInteractionEvent &E,
                                              const FGameplayTagContainer &Before, const FGameplayTagContainer &After,
                                              Phase Stage, UMaterialInstanceDynamic *SplitCoat)
{
    auto *Style = B->LoadedStyle.Get();
    if (!Style)
        return;
    auto *Object = Cast<UInteractionComponent>(GetOuter());
    auto *Pattern = Object ? Object->Fracture.Get() : PreviewFracture.Get();
    const bool Detailed = Quality.GetValueOnGameThread() >= 2;
    auto Enabled = [&](const FGroveTrack &T) {
        if (T.Phase != Stage || (T.RequiredBefore.IsValid() && !Before.HasTag(T.RequiredBefore)) ||
            (T.ExcludeBefore.IsValid() && Before.HasTag(T.ExcludeBefore)) ||
            (T.Detail && !Detailed) || (T.Module == Mod::Audio && !Audible))
            return 0.f;
        float Scale = T.Scale * B->VisualScale;
        if (auto *Override = B->TrackScales.Find(T.TrackId))
            Scale *= *Override;
        return FMath::IsFinite(Scale) && Scale > 0 ? Scale : 0.f;
    };
    const float Density = FMath::Clamp(Value(B->Density, Style->Density), 0.f, 3.f);
    auto DebrisTrack = [&](Motion Move) {
        return Style->Tracks.FindByPredicate([&](const FGroveTrack &T) {
            return T.Module == Mod::Debris && T.Motion == Move &&
                   (Move == Motion::Gather || (T.Start <= 0 && T.Anchor != Point::Segment)) &&
                   Enabled(T) > 0 && FMath::RoundToInt(T.Count * Density) > 0;
        });
    };
    bool Assembled = false;
    // A Break and Regenerate in the same rule share one set of pieces and one trajectory.
    // This also keeps the fragment count independent of the restore track's fallback density.
    if (Stage == Phase::Active && B->IsA<URegenerateBehavior>() && DebrisTrack(Motion::Gather))
    {
        for (auto &C : Clips)
            if (C.Piece && C.Started && !C.Finished && C.Input.EventId == E.EventId && C.Input.Target == E.Target &&
                C.Track.Phase == Phase::Start && C.Behavior.IsValid() && C.Behavior->IsA<UBreakBehavior>())
            {
                C.Track.Phase = Phase::Active;
                C.Track.Motion = Motion::Gather;
                C.Behavior = B;
                C.Style = Style;
                C.Duration = FMath::Max(.01f, B->Seconds());
                C.Age = 0;
                Assembled = true;
            }
    }
    // Start the complete mesh before optional ornament. An earlier track can consume up to 48
    // clips and/or debris slots. Counting tracks cannot reserve the cells of a closed solid.
    const FGroveTrack *Authored = nullptr;
    const auto *Explosion = Cast<UExplodeBehavior>(B);
    const bool Splits = B->IsA<UBreakBehavior>() || (Explosion && Explosion->UseFracture);
    if (Stage == Phase::Start && Detailed && Splits &&
        IsValid(Pattern) && Pattern->Fits(BoundAsset.Get()) && Clips.Num() + Pattern->Fragments.Num() <= 128 &&
        (!Budget.IsValid() || Budget->VisualCounts.FindRef(Mod::Debris) + Pattern->Fragments.Num() <= Limit(Mod::Debris)))
        Authored = DebrisTrack(Motion::Burst);
    float Alpha = 0;
    const bool Carry = Authored && IsValid(SplitCoat) && SplitCoat != Surface &&
        SplitCoat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("FragmentFade")), Alpha) && Alpha > 0;
    TSharedPtr<FGroveRunoff> Water;
    FGroveFuelSites Sites;
    for (int32 TrackIndex = Authored ? -1 : 0; TrackIndex < Style->Tracks.Num(); ++TrackIndex)
    {
        const bool Pieces = TrackIndex < 0;
        const auto &T = Pieces ? *Authored : Style->Tracks[TrackIndex];
        if (!Pieces && &T == Authored)
            continue;
        const float Scale = Enabled(T);
        if (Scale == 0)
            continue;
        if ((Assembled && T.Motion == Motion::Gather && (T.Module == Mod::Debris || T.Module == Mod::Reveal)) ||
            (Authored && T.Module == Mod::Reveal && T.Motion == Motion::Crack))
            continue;
        const float Multiplier = T.Module == Mod::Cluster || T.Module == Mod::Debris ? Density : 1.f;
        int Num = FMath::Clamp(FMath::RoundToInt(T.Count * Multiplier), 0, 48);
        if (T.Motion == Motion::ContactShade && (!Authored || !Detailed || EditorPreview || !Budget.IsValid() ||
            T.Module != Mod::Ground || Stage != Phase::Start || !T.GroundProjection || !T.GroundProjection->GetMaterial() ||
            T.GroundProjection->GetMaterial()->MaterialDomain != MD_DeferredDecal ||
            Budget->ContactShades >= FMath::Clamp(ContactShadeLimit.GetValueOnGameThread(), 0, 12)))
            continue;
        if (T.Motion == Motion::Runoff)
        {
            if (!Detailed || !WaterSpray.GetValueOnGameThread() || Stage != Phase::Start || T.Start != 0 ||
                !E.HasContact || (E.Type != GroveTags::Water && E.Type != GroveTags::WaterGround) ||
                !Subject.IsValid() || !Subject->GetWorld() || !Num || Clips.Num() >= 128)
                continue;
            if (T.Module == Mod::Debris)
            {
                if (Water || !T.Mesh || !T.Material || !T.Material->GetMaterial() ||
                    !T.Material->GetMaterial()->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes))
                    continue;
                if (!EditorPreview && Budget.IsValid())
                    Num = FMath::Min(Num, Limit(Mod::Debris) - Budget->VisualCounts.FindRef(Mod::Debris));
                if (Num <= 0)
                    continue;
                Water = MakeShared<FGroveRunoff>();
                Water->Launch(*Subject->GetWorld(), *Subject.Get(), E.Hit, E.Normal, E.Strength, Num, T.Duration);
            }
            else if (T.Module != Mod::Ground || !Water || !Water->HasFloor || !T.GroundProjection ||
                     !T.GroundProjection->GetMaterial() || T.GroundProjection->GetMaterial()->MaterialDomain != MD_DeferredDecal)
                continue;
            Num = 1;
        }
        if (T.Motion == Motion::BoughFire)
        {
            const auto *Fire = Cast<UBurnBehavior>(B);
            if (!Detailed || !BranchFireEnabled.GetValueOnGameThread() || !Fire || Stage != Phase::Active ||
                !Mesh.IsValid() || !BoundAsset.IsValid() || Fire->BurnSurface != EGroveBurnSurface::Timber ||
                Fire->Anchor != EGroveAnchor::Crown || T.Module != Mod::Niagara || T.Anchor != Point::Crown)
                continue;
            if (Sites.Tips.IsEmpty())
                Sites.Gather(*BoundAsset.Get());
            const float Fraction = EditorPreview ? 1.f : ClusterFraction(Mesh.Get());
            Num = FMath::Min(Num, Sites.Tips.Num());
            int32 Visible = Fraction < .19f ? 0 : FMath::RoundToInt(Num * Fraction);
            if (!EditorPreview && Budget.IsValid())
                Visible = FMath::Min(Visible, FMath::Max(0, FMath::Clamp(BoughLimit.GetValueOnGameThread(), 0, 48) -
                                                        Budget->BoughEmitters));
            DetailReduced += Num - Visible;
            Num = Visible;
            if (!Num)
                continue;
        }
        if (T.Motion == Motion::StemHeat)
        {
            auto *Fire = Cast<UBurnBehavior>(B);
            if (!Detailed || !StemHeat.GetValueOnGameThread() || !Fire || Stage != Phase::Active ||
                !Mesh.IsValid() || !BoundAsset.IsValid() || Fire->BurnSurface != EGroveBurnSurface::Timber ||
                Fire->Anchor != EGroveAnchor::Crown || Geometry.Size.Z < 135. ||
                Geometry.Size.Z < FMath::Max(Geometry.Size.X, Geometry.Size.Y) * 1.45 ||
                T.Anchor != Point::Area || (T.Module != Mod::Light && T.Module != Mod::Ground))
                continue;
            Num = 1;
        }
        if (T.Motion == Motion::FragmentContact)
        {
            if (Stage != Phase::Start || !Splits || (Explosion && !Authored) ||
                (T.Module != Mod::Niagara && T.Module != Mod::Audio) || (!Authored && T.Module != Mod::Audio))
                continue;
            Num = FMath::Min(Num, T.Module == Mod::Audio ? 1 : 4);
        }
        const float DelayFromStart = T.Motion == Motion::FragmentContact && Authored ? 0.f : CueDelay(T, B->Seconds());
        if (!Detailed && Num > 1)
            Num = FMath::Max(1, Num / 3);
        if (!EditorPreview && Num > 1 && T.Module == Mod::Cluster && T.Motion == Motion::Frost)
        {
            const int32 Reduced = FMath::Max(1, FMath::RoundToInt(Num * ClusterFraction(Mesh.Get())));
            DetailReduced += Num - Reduced;
            Num = Reduced;
        }
        // Reject saturated immediate tracks before allocating clips, copying tags or tracing the mesh.
        // Delayed emissions check the live budget when their individual cue starts.
        if (!EditorPreview && Budget.IsValid() && Stage != Phase::Touchdown && T.Motion != Motion::FragmentContact &&
            DelayFromStart == 0 && T.Anchor != Point::Segment &&
            (T.Module == Mod::Cluster || T.Module == Mod::Debris || T.Module == Mod::Audio || T.Module == Mod::Light ||
             (T.Module == Mod::Niagara && T.Motion != Motion::Burn)) &&
            Budget->VisualCounts.FindRef(T.Module) >= Limit(T.Module))
        {
            Dropped += Num;
            continue;
        }
        if (Pieces)
            Num = Pattern->Fragments.Num();
        if (auto *Impact = Cast<UImpactBehavior>(B))
        {
            const bool AlongSegment = Impact->Segment && !Impact->FeedbackOnly && !E.Start.Equals(E.Hit);
            if (T.Anchor == Point::Segment && !AlongSegment)
                continue;
            if (T.Module != Mod::Audio && T.Motion != Motion::Sweep && AlongSegment)
                continue;
        }
        if (T.Motion == Motion::Burn && T.Module == Mod::Niagara)
        {
            const auto *Fire = Cast<UBurnBehavior>(B);
            if (Fire && (Fire->Anchor != EGroveAnchor::Crown ||
                         FMath::Min(Geometry.Size.X, Geometry.Size.Y) < 55))
                Num = FMath::Min(Num, 1);
            else if (Geometry.Size.Z < FMath::Max(Geometry.Size.X, Geometry.Size.Y) * 1.45)
                Num = FMath::Min(Num, 3);
        }
        if (T.Motion == Motion::Vent && Geometry.Size.Z < FMath::Max(Geometry.Size.X, Geometry.Size.Y) * 1.45)
            Num = FMath::Min(Num, 1);
        TSharedPtr<FGroveInstanceGroup> Group;
        if (!Pieces && T.InstanceCopies && Num >= 3 && !EditorPreview && T.Anchor != Point::Segment &&
            (T.Module == Mod::Cluster || T.Module == Mod::Debris) && UseInstances.GetValueOnGameThread() &&
            T.Material && T.Material->GetBlendMode() == BLEND_Opaque && T.Material->GetMaterial() &&
            T.Material->GetMaterial()->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes))
            Group = MakeShared<FGroveInstanceGroup>();
        uint32 Seed = 13013u + GetTypeHash(T.TrackId.ToString());
        if (T.Motion == Motion::Burn || T.Motion == Motion::BoughFire || T.Motion == Motion::Vent || (Pieces && Explosion))
            Seed = HashCombineFast(Seed, GetTypeHash(Geometry.Initial.GetLocation()));
        // Capture the contact in component space once, even on a trunk already in mid-fall.
        // Keep each burst in its own band. The band struck by the water vents first, at the hit.
        FVector WetContact = FVector::ZeroVector;
        float WetHeight = .27f;
        bool HasWetContact = false;
        if (T.Motion == Motion::Vent && E.HasContact && Mesh.IsValid() && BoundAsset.IsValid())
        {
            const FBox Bounds = BoundAsset->GetBoundingBox();
            WetContact = Mesh->GetComponentTransform().InverseTransformPosition(E.Hit);
            HasWetContact = Bounds.ExpandBy(2.).IsInsideOrOn(WetContact);
            if (HasWetContact)
                WetHeight = FMath::Clamp(float((WetContact.Z - Bounds.Min.Z) / FMath::Max(1., Bounds.GetSize().Z)),
                                         0.f, 1.f);
        }
        const int32 First = Clips.Num();
        for (int I = 0; I < Num && Clips.Num() < 128; ++I)
        {
            auto &C = Clips.AddDefaulted_GetRef();
            C.Behavior = B;
            C.Style = Style;
            C.Track = T;
            if (T.FlashRadius > 0 && (T.Module != Mod::Light || T.Phase != Phase::Start ||
                T.Anchor != Point::Hit || !SoftFlash.GetValueOnGameThread() || !FMath::IsFinite(T.FlashRadius)))
                C.Track.FlashRadius = 0;
            if (!Authored && T.Motion == Motion::FragmentContact)
                C.Track.Motion = Motion::Still;
            C.Group = Group;
            if (Pieces)
            {
                C.Piece = MakeShared<FGrovePiecePath>(Pattern, I, Explosion ? Explosion->Strength : 0.f);
                if (Carry)
                    C.Piece->Coating = SplitCoat;
            }
            C.Input = E;
            C.Before = Before;
            C.After = After;
            C.Generation = E.Target;
            C.Serial = Serial;
            C.Index = I;
            C.Copies = Num;
            if (T.Motion == Motion::Runoff)
            {
                C.Runoff = Water;
                if (T.Module == Mod::Debris)
                    C.Copies = Water->Drops.Num();
            }
            C.Stacks = FMath::Max(1, B->Stacks);
            C.Scale = FMath::Clamp(Scale, .01f, 12.f);
            C.Duration = Stage == Phase::Active ? FMath::Max(.01f, B->Seconds() - DelayFromStart)
                                                 : FMath::Clamp(T.Duration, .01f, 12.f);
            if (Pieces && Explosion && FMath::IsFinite(Explosion->FragmentLifetime))
                C.Duration = FMath::Clamp(Explosion->FragmentLifetime, .25f, 12.f);
            float Fraction = (I + .5f) / Num;
            C.Age = -DelayFromStart - (T.Anchor == Point::Segment ? Fraction * .19f : 0);
            if (Stage == Phase::Touchdown)
                C.Age -= B->Seconds() * CastChecked<UCollapseBehavior>(B)->ContactFraction();
            C.Origin = T.Anchor == Point::Segment ? FMath::Lerp(E.Start, E.Hit, Fraction) : E.Hit;
            C.Normal = E.Normal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
            if (auto *Area = Cast<UAreaEffectBehavior>(B))
                C.Radius = Area->Radius;
            if (T.Motion == Motion::StemHeat)
            {
                const FBox Box = BoundAsset->GetBoundingBox();
                const auto Local = Mesh->GetComponentTransform().InverseTransformPosition(E.Hit);
                const double Height = E.HasContact && Box.ExpandBy(2).IsInsideOrOn(Local)
                    ? (Local.Z - Box.Min.Z) / FMath::Max(1., Box.GetSize().Z) : .24;
                const float Delay = FMath::Clamp(float(.08 + (Height - .082) * 2.41), .06f, 1.54f);
                C.Origin = Geometry.Bottom;
                C.Radius = FMath::Clamp(float(Geometry.Size.Z * .145), 36.f, 105.f);
                C.Age -= Delay;
                C.Duration = FMath::Max(.01f, C.Duration - Delay);
            }
            if (auto *Blast = Cast<UExplodeBehavior>(B))
            {
                C.Radius = Blast->Radius;
                C.Origin = Geometry.Bottom;
            }
            if (auto *Hit = Cast<UImpactBehavior>(B); Hit && !Hit->FeedbackOnly)
                C.Radius = Hit->Radius;
            FRandomStream Random(int32(Seed + uint32(I) * 181u));
            C.Scatter = Random.VRand();
            C.Scatter.Z = FMath::Abs(C.Scatter.Z);
            if (T.Motion == Motion::BoughFire)
            {
                // Reduced detail still samples the full vertical distribution.
                const int32 Site = ((2 * I + 1) * Sites.Tips.Num()) / (2 * Num);
                Sites.Start(C, *BoundAsset.Get(), Mesh->GetComponentTransform(), Site);
            }
            if (T.Motion == Motion::Vent)
            {
                const bool Direct = I == FMath::Min(Num - 1, int32(WetHeight * Num));
                C.Arrival = Direct ? WetHeight : (I + Random.FRandRange(.19f, .81f)) / Num;
                if (Direct && HasWetContact)
                {
                    C.LocalContact = WetContact;
                    C.ContactBound = true;
                }
                if (Num > 1)
                {
                    if (!Direct)
                        C.Age -= .57f * FMath::Abs(C.Arrival - WetHeight) + .075f * C.Scatter.Z;
                    C.Scale *= Direct ? .91f : .52f + .29f * C.Scatter.Z;
                }
                else if (!HasWetContact)
                    C.Arrival = .48f;
            }
            if (T.Motion == Motion::Burn && T.Module == Mod::Niagara && Num > 1 && Mesh.IsValid() &&
                BoundAsset.IsValid())
            {
                // Bind the ignition in mesh space before the trunk moves. Additional fuel catches progressively
                // along the stem, with a slower response downhill. A later rotation cannot shift the first hit.
                const FBox Box = BoundAsset->GetBoundingBox();
                const bool Tall = Geometry.Size.Z > FMath::Max(Geometry.Size.X, Geometry.Size.Y) * 1.45;
                const FVector Local = Mesh->GetComponentTransform().InverseTransformPosition(E.Hit);
                const bool ValidHit = E.HasContact && Box.ExpandBy(2).IsInsideOrOn(Local);
                const float Height = ValidHit ? FMath::Clamp(float((Local.Z - Box.Min.Z) /
                                                      FMath::Max(1., Box.GetSize().Z)), 0.f, 1.f) : (Tall ? .24f : .42f);
                if (I == 1 && ValidHit)
                {
                    C.LocalContact = Local;
                    C.ContactBound = true;
                }
                const float Band = (I - 2 + Random.FRandRange(.22f, .75f)) / FMath::Max(1, Num - 2);
                C.Arrival = I == 1 ? Height : I == 0 ? T.Height : Tall ? .041f + Band * .76f : .29f + Band * .49f;
                const float Separation = C.Arrival - Height;
                const float Lag = I == 1 ? 0.f : .081f + .11f * C.Scatter.Z +
                    FMath::Abs(Separation) * (Separation < 0 ? 2.41f : 1.77f) * (Tall ? 1.f : .48f);
                const float Delay = FMath::Min3(1.54f, C.Duration * .36f, Lag);
                C.Age -= Delay;
                C.Duration = FMath::Max(.01f, C.Duration - Delay);
            }
            if (T.Module == Mod::Cluster)
            {
                const float Z = -.26f + 1.25f * Fraction;
                const float Angle = I * 2.39996f + Random.FRandRange(-.28f, .28f);
                C.Scatter = FVector(FMath::Cos(Angle), FMath::Sin(Angle), Z);
                C.Scatter.Z = Z / FMath::Sqrt(1 - Z * Z);
                C.Scatter.Normalize();
            }
        }
        if (Pieces)
            FGrovePiecePath::Plan(MakeArrayView(Clips).RightChop(First), Mesh.Get());
    }
}
void UInteractionPresentationPlayer::Play(UInteractionBehavior *B, const FInteractionEvent &E,
                                          const FGameplayTagContainer &Before, const FGameplayTagContainer &After,
                                          bool Refresh, UMaterialInstanceDynamic *SplitCoat)
{
    if (!Subject.IsValid() || !B->LoadedStyle || Quality.GetValueOnGameThread() <= 0)
        return;
    if (auto *Clear = Cast<UExtinguishBehavior>(B); Clear && (!Before.HasAny(Clear->Clear) || Before == After))
        return;
    if (B->IsA<UFreezeBehavior>() || B->IsA<UBurnBehavior>() || B->IsA<UBreakBehavior>() || B->IsA<UExplodeBehavior>())
        for (auto &C : Clips)
            if (C.Rinsing)
                C.Finished = true;
    if (const auto *Tap = Cast<UImpactBehavior>(B); Tap && Tap->FeedbackOnly && E.HasContact &&
        Tap->Radius > 0 && FMath::IsFinite(Tap->Radius) && Quality.GetValueOnGameThread() >= 2 &&
        SurfaceSource && HasAppliedSurface && AppliedSurface.HasFrost && Before.HasTag(GroveTags::Frozen) &&
        Mesh.IsValid() && BoundAsset.IsValid() && Mesh->GetStaticMesh() == BoundAsset.Get())
    {
        const auto &Space = Mesh->GetComponentTransform();
        if (BoundAsset->GetBoundingBox().ExpandBy(2.).IsInsideOrOn(Space.InverseTransformPosition(E.Hit)))
        {
            if (!IceMarks)
                IceMarks = MakeShared<FGroveIceMarks>();
            const float Radius = FMath::Clamp(Tap->Radius, .1f, FMath::Max(.1f, .56f * float(Mesh->Bounds.SphereRadius)));
            IceMarks->Strike(Space, E.Hit, E.Normal, Radius);
        }
    }
    if (!Branches && Quality.GetValueOnGameThread() >= 2 && (B->IsA<UCollapseBehavior>() || B->IsA<UBurnBehavior>()))
        Branches = FGroveBranchSway::Begin(Mesh.Get());
    if (const auto *Fall = Cast<UCollapseBehavior>(B); Fall && !Refresh && !EditorPreview)
    {
        if (BranchFloor)
            BranchFloor->Release(Mesh.Get());
        BranchFloor.Reset();
        if (Quality.GetValueOnGameThread() >= 2 && BoughContact.GetValueOnGameThread() &&
            Fall->FallingMesh == Mesh && Fall->FallingAsset == BoundAsset)
            BranchFloor = FGroveBranchFloor::Begin(Mesh.Get(), Fall->BranchFloor);
    }
    if (auto *Burn = Cast<UBurnBehavior>(B); Burn && Burn->BurnSurface == EGroveBurnSurface::Timber &&
        FMath::IsFinite(Burn->ScorchSeconds) && Burn->ScorchSeconds > 0 && Mesh.IsValid() &&
        Mesh->GetStaticMesh() == BoundAsset.Get() && BoundAsset.IsValid() && Quality.GetValueOnGameThread() >= 2)
    {
        if (!Scorch)
            Scorch = FGroveScorch::Begin(Mesh.Get());
        if (Scorch)
            Scorch->Ignite(Mesh.Get(), E.HasContact, E.Hit, Burn->ScorchSeconds);
    }
    if (Refresh)
    {
        for (auto &C : Clips)
            if (C.Behavior == B && C.Track.Phase == Phase::Active && C.Fade == 0)
            {
                // A refresh extends the existing source. Never move a stationary ground mark to the next hit.
                if (C.Track.Motion == Motion::StemHeat || C.Track.Motion == Motion::BoughFire)
                {
                    C.Duration = FMath::Max(.01f, B->Seconds() + C.Age);
                    C.Stacks = B->Stacks;
                    continue;
                }
                C.Age = -CueDelay(C.Track, B->Seconds());
                if (C.Track.Module == Mod::Audio && C.Track.AlignSoundToEnd)
                {
                    Remove(C);
                    C.Duration = FMath::Max(.01f, B->Seconds() + C.Age);
                }
                C.Input = E;
                if (C.Track.Module != Mod::Niagara)
                    C.ContactBound = false;
                C.GrowthComplete = false;
                C.Stacks = B->Stacks;
                if (C.Track.Module != Mod::Cluster)
                    C.Origin = E.Hit;
                C.Finished = false;
                if (C.Track.Module == Mod::Ground || (C.Track.Module == Mod::Niagara && C.Track.Anchor == Point::Area))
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
        Schedule(B, E, Before, After, Phase::Start, SplitCoat);
        if (B->Seconds() > 0)
            Schedule(B, E, Before, After, Phase::Active);
    }
    // The gameplay tag has already been removed. Only the visual tail of this
    // exact cancellation can be prolonged. Preserve the original freeze radius
    // so pouring water on partly formed ice can never grow more ice.
    if (B->IsA<UExtinguishBehavior>() && E.Type == GroveTags::Water && E.HasContact &&
        Before.HasTag(GroveTags::Frozen) && !After.HasTag(GroveTags::Frozen) && Mesh.IsValid() && SurfaceSource &&
        ContactThaw.GetValueOnGameThread() && Quality.GetValueOnGameThread() >= 2)
    {
        float ValueInMaterial = 0;
        const auto *Film = Clips.FindByPredicate([&](const FGroveClip &C) {
            return C.Behavior == B && C.Serial == Serial && C.Track.Motion == Motion::Wet &&
                   C.Track.Module == Mod::Surface && !C.Finished && C.Age == 0.f;
        });
        if (Film && SurfaceSource->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Rinse")), ValueInMaterial))
        {
            const auto &Space = Mesh->GetComponentTransform();
            const auto &Bounds = Mesh->Bounds;
            const double Reach = FMath::Max(1., Bounds.SphereRadius + FVector::Dist(Bounds.Origin, E.Hit));
            for (auto &C : Clips)
            {
                if (C.Track.Motion != Motion::Frost || !C.Started || C.Finished || C.Fade <= 0 || C.Age != 0.f ||
                    (C.Track.Module != Mod::Surface && C.Track.Module != Mod::Cluster))
                    continue;
                C.Rinsing = true;
                C.Fade = C.Duration = FMath::Min(.94f, Film->Duration * .58f);
                if (C.Track.Module == Mod::Cluster)
                    C.Radius = FMath::Clamp(float(FVector::Dist(Space.TransformPosition(C.Origin), E.Hit) / Reach), 0.f, 1.f);
            }
        }
    }
    if (B->IsA<UCollapseBehavior>())
    {
        // The receiver still emits exactly one Landed event, at the end of settling.
        if (Refresh)
            for (auto &C : Clips)
                if (C.Behavior == B && C.Track.Phase == Phase::Touchdown && !C.Started)
                    C.Finished = true;
        Schedule(B, E, Before, After, Phase::Touchdown);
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
    const auto *Zone = Cast<UAreaEffectBehavior>(B);
    const auto *Fire = Cast<UBurnBehavior>(B);
    const bool Retain = Zone && Zone->ResidualMarkSeconds > 0 && FMath::IsFinite(Zone->ResidualMarkSeconds) &&
        !Shatter && Quality.GetValueOnGameThread() >= 2;
    for (auto &C : Clips)
        if (C.Behavior == B && C.Residual)
            C.Finished = true; // At most one generation of residual marks per area.
        else if (Cancel && C.Behavior == B && C.Track.Phase == Phase::Touchdown && !C.Started)
            C.Finished = true;
        else if (C.Behavior == B && C.Track.Phase == Phase::Active && C.Fade <= 0)
        {
            if (C.Track.Module == Mod::Audio && C.Started && C.Node.IsValid() && !EditorPreview)
            {
                C.Track.Phase = Phase::End;
                C.Duration = C.Fade = .115f;
                C.Age = 0;
            }
            else if ((C.Track.Motion == Motion::Burn || C.Track.Motion == Motion::BoughFire || C.Track.Anchor == Point::Area) &&
                C.Track.Module == Mod::Niagara && C.Started &&
                C.Node.IsValid() && !Shatter && !EditorPreview)
            {
                // Stop emission now, retain only the particles already in the world. Clear still tears down immediately.
                CastChecked<UNiagaraComponent>(C.Node.Get())->Deactivate();
                C.Track.Phase = Phase::End;
                C.Peak = C.Age;
                C.Duration = C.Fade = Cancel ? .44f : C.Fuel ? .8f : 1.35f;
                C.Age = 0;
            }
            else if (C.Track.Motion == Motion::StemHeat && !Shatter && Fire && C.Started && C.Node.IsValid() &&
                Quality.GetValueOnGameThread() >= 2 && !EditorPreview)
            {
                C.Track.Phase = Phase::End;
                C.Peak = C.Age;
                C.Residual = true;
                const float After = FMath::IsFinite(Fire->ScorchSeconds) ? Fire->ScorchSeconds : 0.f;
                C.Duration = C.Fade = C.Track.Module == Mod::Light ? (Cancel ? .43f : .8f) :
                    FMath::Clamp(After, .38f, 18.f);
                C.Age = 0;
            }
            else if (Retain && C.Track.Module == Mod::Ground && C.Started && C.Node.IsValid())
            {
                C.Track.Phase = Phase::End;
                C.Peak = C.Age;
                C.Residual = true;
                C.Duration = C.Fade = FMath::Clamp(Zone->ResidualMarkSeconds, .01f, 20.f);
                C.Age = 0;
            }
            else if ((Melt && (C.Track.Module == Mod::Surface || C.Track.Module == Mod::Cluster)) ||
                (!Cancel && C.Track.Module == Mod::Ground && C.Started && !Shatter))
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
    const int32 Cost = C.Runoff && T.Module == Mod::Debris ? C.Copies : 1;
    if (auto *Bus = Budget.Get(); Bus && (Bus->VisualCounts.FindRef(T.Module) + Cost > Limit(T.Module) ||
        (C.Fuel && Bus->BoughEmitters >= FMath::Clamp(BoughLimit.GetValueOnGameThread(), 0, 48))))
    {
        ++Dropped;
        C.Finished = true;
        return;
    }
    auto *Target = Mesh.Get();
    if (T.Module == Mod::Niagara && T.Motion == Motion::Burn && C.Index > 0 && !C.ContactBound && Target &&
        BoundAsset.IsValid())
    {
        const auto Box = BoundAsset->GetBoundingBox();
        const auto &Space = Target->GetComponentTransform();
        const auto Extent = Box.GetExtent();
        const bool Tall = Geometry.Size.Z > FMath::Max(Geometry.Size.X, Geometry.Size.Y) * 1.45;
        const double Height = FMath::Clamp(C.Arrival, .04f, .96f);
        const double Angle = -1.22 + (C.Index - 1) * 2.39996 + C.Scatter.Y * .67;
        const FVector Outward(FMath::Cos(Angle), FMath::Sin(Angle), 0);
        const FVector Axis = Geometry.UsesStemSockets ? FMath::Lerp(Geometry.LocalRoot, Geometry.LocalCrown, Height)
            : Box.GetCenter() + FVector::UpVector * ((Height * 2. - 1.) * Extent.Z);
        const double Branch = FMath::SmoothStep(.10, .35, Height);
        C.LocalContact = Axis + Outward * Extent * (Geometry.UsesStemSockets ? .015 + .087 * Branch : Tall ? .19 : .76);
        FHitResult H;
        FCollisionQueryParams Q(SCENE_QUERY_STAT(GroveIgnition), true);
        auto *Body = Geometry.Mesh.Get();
        if (Body && Body->LineTraceComponent(H, Space.TransformPosition(Axis + Outward * Extent * 1.6),
                                                  Space.TransformPosition(Axis), Q))
        {
            const FVector Edge = Space.InverseTransformPosition(H.ImpactPoint) - Axis;
            C.LocalContact = Axis + (Geometry.UsesStemSockets ?
                Edge.GetClampedToMaxSize(FMath::Min(Extent.X, Extent.Y) * (.028 + .24 * Branch)) : Edge * (Tall ? .63 : 1.));
        }
        C.ContactBound = true;
    }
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
        const FTransform &Local = Target->GetComponentTransform();
        C.Normal = (Local.InverseTransformVectorNoScale(H.Normal) * Local.GetScale3D()).GetSafeNormal();
    }
    UStaticMesh *Fragment = nullptr;
    if (C.Piece)
    {
        Fragment = C.Piece->Prepare(C, Target);
        if (!Fragment)
        {
            C.Finished = true;
            return;
        }
    }
    else if (T.Module == Mod::Debris && !C.Runoff)
    {
        // Art-directed arcs never create a physics body or affect gameplay.
        C.Origin = Target ? Target->Bounds.Origin : Owner->GetActorLocation();
        const double Size = Target ? FMath::Clamp(Target->Bounds.SphereRadius / 150., .34, 2.5) : 1.;
        const FVector Horizontal = C.Scatter.GetSafeNormal2D();
        const FVector Impulse = C.Input.Direction.GetSafeNormal2D();
        C.Landing = C.Origin + Size * (Horizontal * (88 + 17 * (C.Index % 8)) + Impulse * 54);
        const double FloorZ = Target ? C.Origin.Z - Target->Bounds.BoxExtent.Z : Geometry.Bottom.Z;
        FHitResult Hit;
        const FVector Floor(C.Landing.X, C.Landing.Y, FloorZ);
        if (GroveGround::Probe(W, Owner, Hit, Floor + FVector(0, 0, 70), Floor - FVector(0, 0, 180), .5))
            C.Landing.Z = Hit.ImpactPoint.Z;
        else
            C.Landing.Z = FloorZ;
        C.Landing.Z += Size * (3.5 + (C.Index % 4));
        C.Arrival = .51f + .28f * C.Scatter.Z;
    }
    if ((T.Module == Mod::Ground && !C.Runoff && T.Motion != Motion::ContactShade) ||
        T.Motion == Motion::Drift || T.Motion == Motion::StemHeat ||
        (T.Module == Mod::Niagara && (T.Anchor == Point::Area || T.Phase == Phase::Touchdown)))
    {
        auto P = T.Motion == Motion::Drift ? Geometry.Bottom : C.Origin;
        FHitResult H;
        const double Depth = FMath::Clamp(P.Z - C.Input.Start.Z + 94., 210., 650.);
        if (!GroveGround::Probe(W, Owner, H, P + FVector(0, 0, 36), P - FVector(0, 0, Depth), .65))
        {
            if (!EditorPreview && (T.Module == Mod::Ground || T.Motion == Motion::StemHeat))
            {
                C.Finished = true;
                return;
            }
            C.Origin = P;
            C.Normal = FVector::UpVector;
        }
        else
        {
            C.Normal = H.ImpactNormal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
            C.Origin = H.ImpactPoint + C.Normal * 1.2;
        }
        if (T.Motion == Motion::StemHeat)
        {
            if (!EditorPreview && FMath::Abs(C.Origin.Z - P.Z) > C.Radius * .58)
            {
                C.Finished = true;
                return;
            }
            // The delayed cue may replace a cooling mark from a previous ignition.
            for (auto &Old : Clips)
                if (Old.Residual && Old.Behavior == C.Behavior && Old.Track.Motion == T.Motion &&
                    Old.Track.Module == T.Module)
                    Old.Finished = true;
        }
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
    const bool Reuse = C.Group && C.Group->Node.IsValid();
    if (Reuse)
        Node = C.Group->Node.Get();
    else if (T.Module == Mod::Niagara && T.System)
    {
        auto *FX = NewObject<UNiagaraComponent>(Carrier, NAME_None, RF_Transient);
        FX->SetAsset(T.System);
        FX->SetAutoDestroy(false);
        FX->bAutoActivate = false;
        Node = FX;
    }
    else if (T.Module == Mod::Ground && Quality.GetValueOnGameThread() >= 2 && T.GroundProjection &&
             T.GroundProjection->GetMaterial() && T.GroundProjection->GetMaterial()->MaterialDomain == MD_DeferredDecal)
    {
        auto *Decal = NewObject<UDecalComponent>(Carrier, NAME_None, RF_Transient);
        Decal->DecalSize = FVector::OneVector;
        Decal->SetFadeScreenSize(.002f);
        auto *MID = UMaterialInstanceDynamic::Create(T.GroundProjection, Decal);
        if (!C.Runoff && T.Motion != Motion::ContactShade)
            MID->SetVectorParameterValue(TEXT("Hue"), T.Color);
        Decal->SetDecalMaterial(MID);
        if (T.Motion == Motion::ContactShade && !FGroveContactShade::Prepare(C, Clips, *Decal, *MID))
        {
            Decal->DestroyComponent();
            C.Finished = true;
            return;
        }
        Node = Decal;
    }
    else if (T.Module == Mod::Light)
    {
        auto *Light = NewObject<UPointLightComponent>(Carrier, NAME_None, RF_Transient);
        Light->SetCastShadows(false);
        Light->SetLightColor(T.Color);
        if (T.FlashRadius > 0)
        {
            const float Radius = FMath::Clamp(T.FlashRadius, 1.f, 64.f);
            Light->SetSourceRadius(Radius);
            Light->SetSoftSourceRadius(Radius * .65f);
            Light->SetSpecularScale(.38f);
            Light->SetAttenuationRadius(FMath::Clamp(11.f * Radius, 72.f, 325.f));
            Light->SetIntensity(0.f);
        }
        else
            Light->SetAttenuationRadius(T.Motion == Motion::StemHeat ? C.Radius * 2.7f : 325.f);
        Node = Light;
    }
    else if (T.Module == Mod::Audio && T.Sound)
    {
        auto *Audio = NewObject<UAudioComponent>(Carrier, NAME_None, RF_Transient);
        Audio->SetSound(T.Sound);
        Audio->bAutoActivate = false;
        Audio->bAutoDestroy = false;
        Audio->bOverrideAttenuation = true;
        Audio->AttenuationOverrides.AttenuationShapeExtents.X = 280;
        Audio->AttenuationOverrides.FalloffDistance = 2200;
        Audio->SetVolumeMultiplier(.72f);
        Node = Audio;
    }
    else if (T.Module == Mod::Reveal ? BoundAsset.IsValid() : Fragment || IsValid(T.Mesh.Get()))
    {
        UStaticMeshComponent *Part = (C.Group || C.Runoff) ? NewObject<UInstancedStaticMeshComponent>(Carrier, NAME_None, RF_Transient)
                                            : NewObject<UStaticMeshComponent>(Carrier, NAME_None, RF_Transient);
        if (T.Module == Mod::Reveal)
            Part->bDisallowNanite = true;
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetGenerateOverlapEvents(false);
        Part->SetCanEverAffectNavigation(false);
        Part->SetCastShadow(Fragment != nullptr);
        Part->ComponentTags.Add("InteractionIgnore");
        Part->SetMobility(EComponentMobility::Movable);
        UStaticMesh *Shape = T.Module == Mod::Reveal ? BoundAsset.Get() : Fragment ? Fragment : T.Mesh.Get();
        if (!IsValid(Shape) || !Part->SetStaticMesh(Shape))
        {
            C.Finished = true;
            return;
        }
        if (Fragment && Target && !C.Piece->BindSurface(*Part))
        {
            if (auto *Film = C.Piece->Coating.Get())
                Part->SetOverlayMaterial(Film);
            const int32 SlotCount = FMath::Min3(C.Piece->ExteriorSlots(), Target->GetNumMaterials(),
                                                Part->GetNumMaterials());
            for (int32 Index = 0; Index < SlotCount; ++Index)
                if (auto *Material = Target->GetMaterial(Index); Material && Material != Part->GetMaterial(Index))
                    Part->SetMaterial(Index, Material);
        }
        if (T.Material && !Fragment)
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
    if (auto *Bus = Budget.Get())
    {
        Bus->VisualCounts.FindOrAdd(T.Module) += Cost;
        Bus->ContactShades += T.Motion == Motion::ContactShade;
        Bus->BoughEmitters += int32(C.Fuel.IsValid());
    }
    if (!Reuse)
    {
        Owned.Add(Node);
        ++Created;
        Node->SetMobility(EComponentMobility::Movable);
        Node->SetWorldLocation(Owner->GetActorLocation());
        Node->RegisterComponent();
    }
    if (C.Group)
        C.Instance = C.Group->Join(CastChecked<UInstancedStaticMeshComponent>(Node));
    if (C.Runoff && T.Module == Mod::Ground)
    {
        auto *Patch = CastChecked<UDecalComponent>(Node);
        C.Runoff->Bind(*Patch, *CastChecked<UMaterialInstanceDynamic>(Patch->GetDecalMaterial()));
    }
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
    {
        const float Length = AlignedLength(T);
        // Shorter lifetimes retain the final impact. A late frame seeks into the cue, never past the end.
        const float Offset = Length > 0 ? FMath::Clamp(Length - C.Duration + C.Age, 0.f,
                                                        FMath::Max(0.f, Length - .01f)) : 0.f;
        Audio->Play(Offset);
    }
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
    const float frost = FMath::Clamp((C.Fade > 0 ? C.Peak : C.Age) / growth, 0.f, 1.f) *
                        (C.Fade > 0 && !C.Rinsing ? 1 - t : 1);
    float scale = C.Scale * curve * FMath::Min(1.85f, 1 + .2f * (C.Stacks - 1));
    if (T.Motion == Motion::ContactShade)
    {
        if (auto *Patch = Cast<UDecalComponent>(C.Node.Get()))
            FGroveContactShade::Animate(C, *Patch);
        else
            C.Finished = true;
        return;
    }
    if (C.Runoff)
    {
        if (auto *Spray = Cast<UInstancedStaticMeshComponent>(C.Node.Get()))
        {
            if (C.Age > C.Runoff->LastFlight)
                C.Finished = true;
            else
                C.Runoff->Animate(*Spray, C.Age, scale);
        }
        else if (auto *Patch = Cast<UDecalComponent>(C.Node.Get()))
        {
            if (auto *Wet = Cast<UMaterialInstanceDynamic>(Patch->GetDecalMaterial()))
            {
                const float Age = FMath::Min(C.Age, float(C.Runoff->LastFlight) + .46f);
                const float Film = FMath::Min(1.f, scale) * (1.f - FMath::SmoothStep(.35f, 1.f, t));
                if (Age != C.GroundParameters.X)
                    Wet->SetScalarParameterValue(TEXT("WetTime"), Age);
                if (Film != C.GroundParameters.Y)
                    Wet->SetScalarParameterValue(TEXT("Drying"), Film);
                C.GroundParameters = FVector3f(Age, Film, 0);
            }
        }
        return;
    }
    const FVector Center = Target ? Target->Bounds.Origin : Owner->GetActorLocation();
    const FTransform Space = Target ? Target->GetComponentTransform() : Owner->GetActorTransform();
    FBox Box = BoundAsset.IsValid() ? BoundAsset->GetBoundingBox() : FBox(FVector(-40), FVector(40));
    FVector Foot = Box.GetCenter();
    Foot.Z = Box.Min.Z;
    FVector Top = Foot;
    Top.Z = Box.Max.Z;
    if (Geometry.UsesStemSockets && (T.Motion == Motion::Burn || T.Motion == Motion::Vent || T.Motion == Motion::BoughFire))
    {
        Foot = Geometry.LocalRoot;
        Top = Geometry.LocalCrown;
    }
    FVector Contact = C.Input.HasContact ? C.Input.Hit : Center;
    if (T.Module == Mod::Surface)
    {
        if (!Coated && !UpdateCoat(Target, C))
            return;
        Coated = true;
        PendingSurface.Dimensions = Vec(Space.GetScale3D());
        if (T.Motion == Motion::Wet || T.Motion == Motion::Frost)
        {
            // LP * Dimensions is in signed local centimetres. A world-height plane keeps
            // gravity vertical on a tilted, non-uniformly scaled or mirrored mesh.
            const FVector Up = Space.GetRotation().UnrotateVector(FVector::UpVector);
            const double Span = FMath::Max(1., 2. * Target->Bounds.BoxExtent.Z);
            PendingSurface.HeightPlane = Vec(Up / Span);
            PendingSurface.HeightPlane.A = float(.5 + (Space.GetLocation().Z - Center.Z) / Span);
        }
        if (T.Motion == Motion::Frost || (T.Motion == Motion::Burn && !PendingSurface.HasFrost))
        {
            if (!C.ContactBound)
            {
                C.LocalContact = Space.InverseTransformPosition(Contact);
                C.ContactBound = true;
            }
            Contact = Space.TransformPosition(C.LocalContact);
            PendingSurface.Origin = Vec(C.LocalContact);
            PendingSurface.Reach = Target->Bounds.SphereRadius + FVector::Dist(Contact, Center);
        }
        if (T.Motion == Motion::Frost)
        {
            PendingSurface.HasFrost = true;
            PendingSurface.Hue = D->Tint;
            PendingSurface.Pattern = D->Pattern;
            PendingSurface.Coat = Value(B->Thickness, D->Thickness) * scale;
            PendingSurface.Frost = frost;
            PendingSurface.FrostRate = C.Fade > 0 ?
                (C.Rinsing || t >= 1.f ? 0.f : -FMath::Clamp(C.Peak / growth, 0.f, 1.f) / C.Duration) :
                (C.Age < growth ? 1.f / growth : 0.f);
            PendingSurface.Rinse = C.Rinsing ? t : 0.f;
        }
        if (T.Motion == Motion::Burn)
        {
            PendingSurface.Char = FMath::Min(1.f, .15f + C.Age * 1.3f);
            if (const auto *Burn = Cast<UBurnBehavior>(B); Burn && Burn->BurnSurface != EGroveBurnSurface::Mineral)
            {
                // Keep the optional UV mask out of generic hosts. No runtime asset loading or parameter discovery.
                const bool Staves = Burn->BurnSurface == EGroveBurnSurface::Staves;
                PendingSurface.Fuel = Staves ? 2.f : 1.f;
                PendingSurface.WoodAxis = Vec(Foot);
                PendingSurface.WoodAxis.A = FMath::Max(1.f, float(Top.Z - Foot.Z));
                if (auto *Map = Burn->FuelMask.Get(); IsValid(Map) && !Map->SRGB && !Map->VirtualTextureStreaming)
                {
                    PendingSurface.Fuel = 3.f;
                    PendingSurface.FuelMask = Map;
                }
                const float Span = Staves ? .86f : FMath::Clamp(C.Duration * .44f, .88f, 2.17f);
                PendingSurface.Char = FMath::Min(1.f, .076f + C.Age / Span);
            }
        }
        if (T.Motion == Motion::Wet)
        {
            if (!C.ContactBound)
            {
                C.LocalContact = Space.InverseTransformPosition(Contact);
                if (C.LocalContact.ContainsNaN() || !Box.ExpandBy(2.).IsInsideOrOn(C.LocalContact))
                    C.LocalContact = Box.GetCenter();
                C.ContactBound = true;
            }
            PendingSurface.WetSite = Vec(C.LocalContact);
            PendingSurface.WetSite.A = float(FMath::Max(1., Target->Bounds.SphereRadius +
                FVector::Dist(Center, Space.TransformPosition(C.LocalContact))));
            PendingSurface.Wet = 1 - t;
        }
        if (T.Motion == Motion::Crack)
        {
            if (!C.ContactBound)
            {
                C.LocalContact = Space.InverseTransformPosition(Contact);
                C.ContactBound = true;
            }
            const float Range = Target->Bounds.SphereRadius + FVector::Dist(Space.TransformPosition(C.LocalContact), Center);
            PendingSurface.ShockContact = Vec(C.LocalContact);
            PendingSurface.ShockContact.A = FMath::Max(1.f, Range);
            PendingSurface.Crack = 1 - t;
            if (SeamFieldEnabled.GetValueOnGameThread() && Quality.GetValueOnGameThread() >= 2)
            {
                const auto *Object = Cast<UInteractionComponent>(GetOuter());
                const auto *Cut = Object ? Object->Fracture.Get() : PreviewFracture.Get();
                if (IsValid(Cut) && Cut->Source == BoundAsset.Get() && IsValid(Cut->SeamField) &&
                    Cut->SeamBounds.IsValid && !Cut->SeamBounds.Min.ContainsNaN() &&
                    !Cut->SeamBounds.Max.ContainsNaN() && Cut->SeamBounds.GetSize().GetMin() > UE_SMALL_NUMBER)
                {
                    PendingSurface.Seams = Cut->SeamField.Get();
                    PendingSurface.SeamOrigin = Vec(Cut->SeamBounds.Min);
                    PendingSurface.SeamOrigin.A = 1.f;
                    PendingSurface.SeamScale = Vec(FVector::OneVector / Cut->SeamBounds.GetSize());
                }
            }
        }
        return;
    }
    auto *Node = C.Node.Get();
    if (!Node)
        return;
    if (C.Piece)
    {
        C.Piece->UpdateSurface(*CastChecked<UStaticMeshComponent>(Node), C);
        if (auto *Film = C.Piece->Coating.Get())
        {
            // The fragments have the same local coordinates as the original. Reuse one material instance
            // briefly to let heat or ice fade over the separation rather than blink off at the break.
            const float Fade = 1.f - FMath::SmoothStep(.013f, .41f, C.Age);
            if (C.Index == 0)
                Film->SetScalarParameterValue(TEXT("FragmentFade"), Fade);
            if (Fade <= 0)
            {
                CastChecked<UStaticMeshComponent>(Node)->SetOverlayMaterial(nullptr);
                C.Piece->Coating.Reset();
            }
        }
        const auto Pose = C.Piece->Pose(C, Space);
        if (!Node->GetComponentTransform().Equals(Pose))
            Node->SetWorldTransform(Pose);
        return;
    }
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
        if (T.Motion == Motion::Vent)
            Ratio = C.Arrival;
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
        if (T.Motion == Motion::Vent)
        {
            if (C.ContactBound)
                P = Space.TransformPosition(C.LocalContact);
            else if (C.Copies > 1)
                P += Space.TransformVector(Box.GetExtent() * FVector(C.Scatter.X, C.Scatter.Y, 0) * .23);
        }
        if (Fire)
        {
            if (Target && Fire->Anchor == EGroveAnchor::Socket && Target->DoesSocketExist(Fire->FlameSocket))
                P = Target->GetSocketLocation(Fire->FlameSocket);
            P += Space.TransformVector(Fire->LocalOffset);
            if (T.Module == Mod::Light && T.Motion == Motion::Burn && Fire->Anchor == EGroveAnchor::Crown)
            {
                // Follow the flame front in mesh space so a moving or falling trunk carries its own light.
                if (!C.ContactBound)
                {
                    C.LocalContact = C.Input.HasContact ? Space.InverseTransformPosition(C.Input.Hit)
                                                        : FMath::Lerp(Foot, Top, .23);
                    if (!Box.ExpandBy(2.).IsInsideOrOn(C.LocalContact))
                        C.LocalContact = FMath::Lerp(Foot, Top, .23);
                    C.ContactBound = true;
                }
                const float Spread = FMath::SmoothStep(.06f, FMath::Max(.1f, FMath::Min(1.33f, C.Duration * .39f)), C.Age);
                P = FMath::Lerp(Space.TransformPosition(C.LocalContact), P, Spread * .82);
                scale *= .52f + .48f * Spread;
            }
            if (T.Motion == Motion::Burn && C.Index && C.ContactBound && Fire->Anchor == EGroveAnchor::Crown)
            {
                P = Space.TransformPosition(C.LocalContact + Fire->LocalOffset);
                scale *= .58f + .46f * C.Scatter.Z;
            }
            if (T.Motion == Motion::BoughFire && C.ContactBound && C.Fuel)
            {
                const float Time = C.Fade > 0 ? C.Peak : C.Age;
                const float Weight = C.Fuel->Sample(C, Time, scale);
                P = Space.TransformPosition(C.LocalContact + Fire->LocalOffset);
                if (Branches)
                    P += Branches->FuelOffset(Weight);
                if (BranchFloor && BoundAsset.IsValid())
                {
                    const float Height = FMath::Clamp(float((C.LocalContact.Z - Box.Min.Z) /
                        FMath::Max(1., Box.GetSize().Z)), 0.f, 1.f);
                    P += BranchFloor->Deflect(P, Space, Height);
                }
            }
            if (T.Module == Mod::Niagara && T.Motion == Motion::Burn)
            {
                const float PhaseOffset = C.Scatter.Y * 4.25f;
                const float Pulse = .108f * FMath::Sin(4.8f * C.Age + PhaseOffset) +
                                    .056f * FMath::Sin(8.72f * C.Age + 2.03f * PhaseOffset);
                scale *= (.97f + Pulse) * (.57f + .43f * FMath::SmoothStep(0.f, .32f, C.Age));
            }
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
    if (T.Motion == Motion::FragmentContact)
    {
        P = C.Origin;
        Rot = FQuat::FindBetweenNormals(FVector::UpVector, C.Normal);
    }
    if (T.Module == Mod::Cluster)
    {
        if (!C.ContactBound)
        {
            C.LocalContact = Space.InverseTransformPosition(Contact);
            C.ContactBound = true;
            const double Reach = (Target ? Target->Bounds.SphereRadius : 100.) + FVector::Dist(Center, Contact);
            C.Arrival = FMath::Clamp(float(FVector::Dist(Space.TransformPosition(C.Origin), Contact) /
                                           FMath::Max(1., Reach)), 0.f, 1.f);
        }
        const float g = FMath::SmoothStep(.08f + .61f * C.Arrival, .39f + .61f * C.Arrival, frost);
        const FVector N = Space.TransformVectorNoScale(C.Normal * FTransform::GetSafeScaleReciprocal(Space.GetScale3D()))
                              .GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
        const float Release = C.Rinsing ? FMath::SmoothStep(.72f*C.Radius, .72f*C.Radius + .265f, t) : t;
        P = Space.TransformPosition(C.Origin) - FVector(0, 0, C.Fade > 0 ? Release * Release * 45 : 0);
        if (C.Rinsing)
        {
            scale *= 1.f - Release;
            P += N * (Release * 5.3);
        }
        Rot = FQuat::FindBetweenNormals(FVector::UpVector, N) * FQuat(FVector::UpVector, C.Index * 1.77);
        scale *= g * (.52f + .16f * (C.Index % 5)) * FMath::Clamp(float(Geometry.Size.GetMax() / 240), .32f, 2.f);
        C.GrowthComplete = !T.Curve && frost >= 1.f && C.Fade == 0 && T.Phase == Phase::Active;
    }
    if (T.Module == Mod::Debris)
    {
        const float Size = Target ? FMath::Clamp(float(Target->Bounds.SphereRadius / 150.), .34f, 2.5f) : 1;
        float Spin = 0;
        if (T.Motion == Motion::Gather)
        {
            const float q = FMath::SmoothStep(.03f * (C.Index % 8), .76f + .23f * float(C.Scatter.Z), t);
            const float Arc = FMath::Sin(q * UE_PI);
            const FVector Ribbon = FQuat(FVector::UpVector, q * 1.65f).RotateVector(C.Landing - C.Origin);
            P += Ribbon * (1 - q) + FVector::UpVector * (Arc * Size * (80 + 120 * C.Scatter.Z));
            Spin = q * 7;
            scale *= FMath::SmoothStep(0.f, .14f, t) * (1 - FMath::SmoothStep(.67f, 1.f, q));
        }
        else
        {
            const float q = FMath::Min(1.f, t / C.Arrival);
            const float Bounce = FMath::Clamp((t - C.Arrival) / .19f, 0.f, 1.f);
            P = FMath::Lerp(C.Origin, C.Landing, q);
            P.Z += Size * (q * (1 - q) * (141 + 284 * C.Scatter.Z) + Bounce * (1 - Bounce) * 43);
            P += C.Scatter.GetSafeNormal2D() * (Size * Bounce * 19);
            Spin = q * 6 + Bounce * 1.2f;
            scale *= 1 - FMath::SmoothStep(.78f, 1.f, t);
        }
        Rot = FQuat(C.Scatter, Spin) * FQuat(FVector::RightVector, C.Index * 1.8);
        scale *= Size * (.23f + .157f * (C.Index % 5));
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
        Rot = FQuat::FindBetweenNormals(FVector::UpVector, C.Normal);
        const bool Stem = T.Motion == Motion::StemHeat;
        const float Arrival = FMath::SmoothStep(0.f, Stem ? .86f : .24f, C.Fade > 0 ? C.Peak : C.Age);
        const float g = T.Motion == Motion::Expand ? FMath::Min(1.f, C.Age / .35f) : .02f + .98f * Arrival;
        scale *= C.Radius / 50 * g;
        auto *Decal = Cast<UDecalComponent>(Node);
        auto *Mat = Decal ? Decal->GetDecalMaterial() : CastChecked<UStaticMeshComponent>(Node)->GetMaterial(0);
        if (auto *MID = Cast<UMaterialInstanceDynamic>(Mat))
        {
            const float PulseLevel = C.Residual || Stem ? 0.f : Beat * 6;
            const float Energy = C.Residual ? 1.f - FMath::SmoothStep(0.f, .39f, C.Age) :
                C.Fade > 0 ? 1 - t : T.Motion == Motion::Expand ? FMath::Max(0.f, 1 - 2 * t) : 1;
            const float Opacity = C.Residual ? Arrival * (1.f - FMath::SmoothStep(.57f, 1.f, t)) :
                C.Fade > 0 ? Arrival * (1 - t) : T.Motion == Motion::Expand ? 1 - t : Arrival;
            if (PulseLevel != C.GroundParameters.X)
                MID->SetScalarParameterValue("Beat", PulseLevel);
            if (Energy != C.GroundParameters.Y)
                MID->SetScalarParameterValue("Glow", Energy);
            if (Opacity != C.GroundParameters.Z)
                MID->SetScalarParameterValue("OpacityScale", Opacity);
            C.GroundParameters = FVector3f(PulseLevel, Energy, Opacity);
        }
        if (Decal)
        {
            const float Extent = FMath::Max(.01f, scale * 50.f);
            const float Depth = FMath::Clamp(Extent * .19f, 9.f, 48.f);
            const FTransform Basis(FRotationMatrix::MakeFromX(-C.Normal).ToQuat(),
                                   P + Space.TransformVector(T.Offset), FVector(Depth, Extent, Extent));
            if (!Node->GetComponentTransform().Equals(Basis))
                Node->SetWorldTransform(Basis);
            return;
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
    {
        float Energy = T.Motion == Motion::Burn
            ? (.82f + .12f * FMath::Sin(C.Age * 13.f) + .06f * FMath::Sin(C.Age * 23.f))
                  * FMath::Clamp((C.Duration - C.Age) * 5.f, 0.f, 1.f)
            : (1 - t) * (1 - t);
        if (T.Motion == Motion::StemHeat)
        {
            const float Age = C.Residual ? C.Age + C.Peak : C.Age;
            const float Rise = FMath::SmoothStep(0.f, .44f, C.Residual ? C.Peak : C.Age);
            const float Phase = C.Scatter.Y * 3.f;
            const float Flicker = .84f + .105f * FMath::Sin(Age * 9.1f + Phase)
                                  + .083f * FMath::Sin(Age * 19.7f + 1.5f * Phase);
            P += C.Normal * (C.Radius * (.63 + .12 * Flicker));
            Energy = Rise * Flicker * (C.Residual ? 1.f - FMath::SmoothStep(0.f, 1.f, t) : 1.f);
        }
        float Peak = 17000.f;
        if (T.FlashRadius > 0)
        {
            // Keep the emitter on the air side of the original hit, outside
            // the singular part of the inverse-square falloff. Same relative
            // illuminance at a distance of two source radii across effects.
            const float Radius = FMath::Clamp(T.FlashRadius, 1.f, 64.f);
            if (C.Input.HasContact)
                P += C.Normal * (1.55f * Radius);
            Peak = 2.25f * Radius * Radius;
            const float Attack = FMath::Lerp(.09f, 1.f, FMath::SmoothStep(0.f, .24f, t));
            const float Tail = 1.f - FMath::SmoothStep(.16f, 1.f, t);
            Energy = Attack * Tail * Tail;
        }
        L->SetIntensity(FMath::Clamp(Peak * scale * Energy, 0.f, 32000.f));
    }
    if (auto *Audio = Cast<UAudioComponent>(Node))
    {
        const float Level = FMath::Min(.8f, scale) * (C.Fade > 0 ? 1.f - t : FMath::Min(1.f, (C.Duration - C.Age) * 12));
        if (!FMath::IsNearlyEqual(Audio->VolumeMultiplier, Level))
            Audio->SetVolumeMultiplier(Level);
    }
    FVector Axis(FMath::Max(.0001f, scale));
    if (T.Module == Mod::Debris && !C.Before.HasTag(GroveTags::Frozen))
        Axis *= FVector(1.54 + .12 * (C.Index % 3), 1.27, .53 + .15 * (C.Index % 5));
    const FTransform Pose(Rot, P + Space.TransformVector(T.Offset), Axis);
    if (C.Group)
    {
        if (C.Group->Write(C.Instance, Pose))
            DirtyGroups.Add(C.Group);
    }
    else if (!Node->GetComponentTransform().Equals(Pose))
        Node->SetWorldTransform(Pose);
}
void UInteractionPresentationPlayer::Advance(float Seconds)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_Presentation);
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
            if (C.Piece || C.Track.Motion == Motion::ContactShade || C.Track.Motion == Motion::BoughFire ||
                (C.Track.Motion == Motion::FragmentContact && !C.Started) ||
                (C.Track.Module == Mod::Reveal && !Follows(C.Track)))
                C.Finished = true;
            else if (Follows(C.Track) && C.Track.Module != Mod::Audio)
                Remove(C);
        }
        Rebind();
    }
    Coated = false;
    PendingSurface = {};
    const auto *Target = Mesh.Get();
    const bool SamePose = Target && Target->GetComponentTransform().Equals(LastPose);
    if (Target && !SamePose)
        LastPose = Target->GetComponentTransform();
    for (auto &C : Clips)
    {
        if (!C.Behavior.IsValid() || !C.Style.IsValid())
            C.Finished = true;
        if (!EditorPreview && Subject->IsHidden() && Follows(C.Track) && C.Track.Motion != Motion::Gather)
            C.Finished = true;
        C.Age += Seconds;
        if (C.Track.Motion == Motion::ContactShade && !C.Finished)
        {
            // Wait until Regenerate has had a chance to adopt the pieces.
            if (Seconds <= 0 && !C.Started)
                continue;
            if ((!C.Started && (!Budget.IsValid() || Quality.GetValueOnGameThread() < 2 ||
                Budget->ContactShades >= FMath::Clamp(ContactShadeLimit.GetValueOnGameThread(), 0, 12))) ||
                !Clips.ContainsByPredicate([&](const FGroveClip &Part) {
                    return Part.Piece && Part.Serial == C.Serial && Part.Started &&
                           !Part.Finished && Part.Node.IsValid();
                }))
                C.Finished = true;
        }
        if (C.Track.Motion == Motion::FragmentContact && !C.Finished && !C.Started)
        {
            // Break may hand its live pieces to Regenerate in the same simulation
            // step. Wait for that transfer before reading the duration of the flight.
            if (Seconds <= 0)
                continue;
            if (C.SourcePiece == INDEX_NONE && !FGrovePiecePath::BindImpact(C, Clips))
                C.Finished = true;
            if (C.Age >= 0 && !Clips.ContainsByPredicate([&](const FGroveClip &Part) {
                    return Part.Piece && Part.Serial == C.Serial && Part.Index == C.SourcePiece &&
                           Part.Started && !Part.Finished && Part.Node.IsValid();
                }))
                C.Finished = true;
        }
        if (C.Track.Phase != Phase::Active && C.Age >= C.Duration)
            C.Finished = true;
        if (C.Finished || C.Age < 0)
            continue;
        if (C.Fuel && C.Track.Phase == Phase::Active &&
            (C.Age >= C.Fuel->Spent || Quality.GetValueOnGameThread() < 2) && !EditorPreview)
        {
            // A consumed limb stays spent on refresh. A new burn gets a new
            // route. Local sparks follow the wood while the world embers die.
            if (auto *Flame = Cast<UNiagaraComponent>(C.Node.Get()))
            {
                Flame->Deactivate();
                C.Track.Phase = Phase::End;
                C.Peak = C.Age;
                C.Age = 0;
                C.Duration = C.Fade = .8f;
            }
            else
            {
                C.Finished = true;
                continue;
            }
        }
        if (C.Fade > 0 && C.Track.Module == Mod::Niagara && !C.Fuel)
            continue;
        // A fully grown cluster has a fixed pose until melt, refresh, motion or mesh replacement.
        if (SamePose && C.GrowthComplete && C.Fade == 0 && !EditorPreview && C.Node.IsValid())
        {
            ++RestingUpdatesSkipped;
            continue;
        }
        if (!Mesh.IsValid() && Follows(C.Track) && C.Track.Motion != Motion::Gather && !Subject->IsA<APawn>())
            continue;
        // A missing target is recoverable. Keep the original clock while waiting for a rebind.
        if (C.Track.Module == Mod::Reveal && !BoundAsset.IsValid())
            continue;
        if (!C.Started)
        {
            Start(C);
            // Non-surface nodes are positioned inside Start before activation.
            if (C.Track.Module != Mod::Surface)
                continue;
        }
        if (C.Started)
            Render(C);
    }
    if (Coated)
    {
        CommitSurface();
        if (IceMarks)
        {
            if (PendingSurface.HasFrost && PendingSurface.Rinse < .63f && Quality.GetValueOnGameThread() >= 2)
                IceMarks->Update(*Surface, Seconds, SurfaceWrites);
            else
            {
                FGroveIceMarks::Erase(*Surface, SurfaceWrites);
                IceMarks.Reset();
            }
        }
    }
    else if (SurfaceSource)
        Uncoat();
    Clips.RemoveAll([&](FGroveClip &C) {
        if (!C.Finished)
            return false;
        Remove(C);
        return true;
    });
    for (auto &Group : DirtyGroups)
        Group->Flush();
    DirtyGroups.Reset();
    if ((Scorch || Branches || BranchFloor) && Quality.GetValueOnGameThread() < 2)
        ReleaseBranches();
    if (BranchFloor && !BranchFloor->Current(Mesh.Get()))
        BranchFloor.Reset();
    if (Scorch)
    {
        const bool Burning = Clips.ContainsByPredicate([](const FGroveClip &C) {
            return C.Track.Phase == Phase::Active && C.Track.Motion == Motion::Burn &&
                   C.Track.Module == Mod::Surface && C.Started;
        });
        if (!Scorch->Advance(Mesh.Get(), Seconds, Burning))
            Scorch.Reset();
    }
    if (Branches)
    {
        if (Clips.IsEmpty())
        {
            Branches->Release(Mesh.Get());
            Branches.Reset();
        }
        else if (!Branches->Advance(Mesh.Get(), Seconds, PendingSurface.Char))
            Branches.Reset();
    }
    if (Clips.IsEmpty() && IsValid(Carrier))
    {
        Carrier->Destroy();
        Carrier = nullptr;
    }
}
