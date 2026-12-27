#include "GroveContactShade.h"

#include "GroveFragmentMotion.h"
#include "GroveGround.h"
#include "MaterialDomain.h"
#include "Interaction/Interaction.h"
#include "Interaction/InteractionGeometry.h"
#include "Components/DecalComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "RHI.h"

struct FGroveStaticShade
{
    TWeakObjectPtr<UInteractionComponent> Owner;
    TWeakObjectPtr<UStaticMeshComponent> Body;
    TWeakObjectPtr<UPrimitiveComponent> Floor;
    TWeakObjectPtr<UStaticMesh> Model;
    TWeakObjectPtr<UDecalComponent> Projection;
    TWeakObjectPtr<UMaterialInterface> Material;
    TWeakObjectPtr<UGroveFracturePattern> Pattern;
    FTransform Initial, FloorSpace;
    bool Current() const;
    void Release();
};

namespace
{
TAutoConsoleVariable<int32> RestingLimit(TEXT("gis.RestingContact"), 16,
    TEXT("Limit for explicitly enabled intact fracture footprints, per world, capped at 32."));

int32 RestingBudget()
{
    static const auto *Level = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    if (!Level || Level->GetInt() < 2)
        return 0;
    return FMath::Clamp(RestingLimit.GetValueOnGameThread(), 0, 32);
}

constexpr int32 GroveShadeEdge = 192;
struct FShadowSample
{
    FVector P;
    float Radius, Strength, Arrival, Lift;
};

uint8 Encode(double Value)
{
    return uint8(FMath::RoundToInt(FMath::Clamp(Value, 0., 1.) * 255.));
}
bool DrawContact(TConstArrayView<FShadowSample> Samples, const FBox &Area, float Strength,
                 UDecalComponent &Decal, UMaterialInstanceDynamic &Material);
}

bool FGroveContactShade::Prepare(FGroveClip &Cue, TConstArrayView<FGroveClip> Clips, UDecalComponent &Decal,
                                 UMaterialInstanceDynamic &Material)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_ContactShade);
    if (!Decal.GetDecalMaterial() || !FMath::IsFinite(Cue.Scale) || Cue.Scale <= 0.f)
        return false;
    TArray<FShadowSample> Samples;
    FBox Area(ForceInit);
    float StartLift = 1.f, LastTouch = 0.f;
    for (const auto &Part : Clips)
    {
        auto *Path = Part.Piece.Get();
        if (!Path || Part.Serial != Cue.Serial || !Part.Started || Part.Finished || !Part.Node.IsValid() ||
            !Path->GroundSource.IsValid() || !Path->GroundSource->bReceivesDecals || !Path->UseFit ||
            !Path->Pattern.IsValid() || !Path->Pattern->Fragments.IsValidIndex(Part.Index) || Part.Duration < .1f)
            continue;
        const auto &Data = Path->Pattern->Fragments[Part.Index];
        if (Data.Support.Num() < 4 || Data.Support.Num() > 128 || Path->Normal.Z < .57)
            continue;

        // Fit the soft footprint to the *settled* support samples. The orientation
        // matches Pose() after the second small bounce, including mirror scale.
        const FQuat Rotation = Path->Settle * FQuat(Path->Axis, Path->Angle) * Path->Home.GetRotation();
        const FVector Scale = Path->Home.GetScale3D();
        const bool Gather = Part.Track.Motion == EGroveMotion::Gather;
        const float Touch = float(Path->ContactTime(Part) / Part.Duration);
        const float Arrival = Touch * 1.065f;
        const float Lift = Gather ? .485f + .182f * float(Path->Delay) : .78f;
        if (Lift < Arrival + .025f)
            continue;
        const float Radius = FMath::Clamp(float(Path->Footprint), 3.f, 96.f);
        auto Stamp = [&](FVector P, float Width, float Weight) {
            if (Weight <= .018f || P.ContainsNaN() || Samples.Num() >= 4096)
                return;
            // Project onto the same support plane as the piece, leaving the
            // receiving surface to the deferred decal pass.
            P.Z -= (P - Path->Plane).Dot(Path->Normal) / Path->Normal.Z;
            Area += P - FVector(Width, Width, 0);
            Area += P + FVector(Width, Width, 0);
            Samples.Add({P, Width, Weight, Arrival, Lift});
        };
        const int32 Previous = Samples.Num();
        for (const FVector &Support : Data.Support)
        {
            const FVector P = Part.Landing + Rotation.RotateVector((Support - Path->Pivot) * Scale);
            const float Gap = FMath::Max(0.f, float((P - Path->Plane).Dot(Path->Normal)));
            const float Reach = Radius * .92f + 5.5f;
            const float Proximity = 1.f - FMath::SmoothStep(.5f, Reach, Gap);
            const float Width = (Path->Blast > 0 ? .55f : .78f) * Radius + 4.1f + .43f * Gap;
            Stamp(P, Width, .69f * Proximity);
        }
        // A solid cut cell occludes under its centre. An assembly can contain
        // open hoops and thin planks, so its empty space must stay lit.
        if (Path->Blast <= 0 && Samples.Num() > Previous)
            Stamp(Part.Landing, 1.86f * Radius + 4.7f, .61f);
        if (Samples.Num() > Previous)
        {
            Cue.Age = Part.Age;
            Cue.Duration = Part.Duration;
            StartLift = FMath::Min(StartLift, Lift);
            LastTouch = FMath::Max(LastTouch, Arrival);
        }
    }
    if (!DrawContact(Samples, Area, Cue.Scale, Decal, Material))
        return false;
    const float Ramp = FMath::Clamp(.103f / Cue.Duration, .015f, .13f);
    Material.SetScalarParameterValue(TEXT("Feather"), Ramp);
    Cue.GroundParameters = FVector3f(LastTouch + Ramp, StartLift, -1.f);
    return true;
}

namespace
{
bool DrawContact(TConstArrayView<FShadowSample> Samples, const FBox &Area, float Strength,
                 UDecalComponent &Decal, UMaterialInstanceDynamic &Material)
{
    if (Samples.IsEmpty() || !Area.IsValid)
        return false;
    const FVector Center = Area.GetCenter();
    const FVector Extent = Area.GetExtent() + FVector(3,3,17);
    if (Extent.GetMax() > 1700. || Extent.Z > 310.)
        return false;
    // Local decal Z,Y correspond to horizontal world X,Y for this projection.
    const FTransform Projection(FRotator(-90,0,0), Center, FVector(Extent.Z, Extent.Y, Extent.X));
    const double XStep = Extent.X * (2. / GroveShadeEdge);
    const double YStep = Extent.Y * (2. / GroveShadeEdge);
    TArray<FColor> Pixels;
    Pixels.SetNumZeroed(GroveShadeEdge * GroveShadeEdge);
    for (const auto &S : Samples)
    {
        const float X = float((S.P.X-Center.X)/XStep) + .5f*(GroveShadeEdge-1);
        const float Y = float((S.P.Y-Center.Y)/YStep) + .5f*(GroveShadeEdge-1);
        const float W = FMath::Clamp(float(S.Radius/XStep), 1.65f, 31.f);
        const float H = FMath::Clamp(float(S.Radius/YStep), 1.65f, 31.f);
        const int32 MinX = FMath::Max(0,FMath::FloorToInt(X-W)), MaxX = FMath::Min(GroveShadeEdge-1,FMath::CeilToInt(X+W));
        const int32 MinY = FMath::Max(0,FMath::FloorToInt(Y-H)), MaxY = FMath::Min(GroveShadeEdge-1,FMath::CeilToInt(Y+H));
        const uint8 G = Encode(S.Arrival), B = Encode(S.Lift);
        const uint8 A = Encode(.5 + .5*(S.P.Z - Center.Z)/Extent.Z);
        const float FX = 1.f / (W * W), FY = 1.f / (H * H);
        for (int32 J = MinY; J <= MaxY; ++J)
        {
            const float V = 1.f - FMath::Square(J-Y)*FY;
            for (int32 I = MinX; I <= MaxX; ++I)
            {
                const float T = V - FMath::Square(I-X)*FX;
                if (T <= 0.f)
                    continue;
                auto &Color = Pixels[J*GroveShadeEdge+I];
                const uint8 R = Encode(S.Strength * T * T);
                if (R > Color.R)
                    Color = FColor(R,G,B,A);
            }
        }
    }
    auto *Map = UTexture2D::CreateTransient(GroveShadeEdge, GroveShadeEdge, PF_B8G8R8A8, NAME_None,
        TConstArrayView64<uint8>(reinterpret_cast<const uint8*>(Pixels.GetData()), Pixels.Num()*sizeof(FColor)));
    if (!Map)
        return false;
    Map->SRGB = false;
    Map->NeverStream = true;
    Map->Filter = TF_Bilinear;
    Map->AddressX = TA_Clamp;
    Map->AddressY = TA_Clamp;
    Map->UpdateResource();
    // The decal owns the MID, which keeps the texture alive until teardown.
    Decal.SetWorldTransform(Projection);
    Decal.SetSortOrder(-1);
    Material.SetTextureParameterValue(TEXT("LandingMask"), Map);
    Material.SetVectorParameterValue(TEXT("GroundPlane"), FLinearColor(float(Center.Z), float(Extent.Z),
        FMath::Clamp(Strength, 0.f, 1.24f), 0.f));
    return true;
}
}

void FGroveContactShade::Animate(FGroveClip &Cue, UDecalComponent &Decal)
{
    auto *Material = Cast<UMaterialInstanceDynamic>(Decal.GetDecalMaterial());
    if (!Material)
        return;
    const float Progress = FMath::Clamp(Cue.Age / Cue.Duration, 0.f, 1.f);
    const auto &Span = Cue.GroundParameters;
    const float Sample = Progress > Span.X && Progress < Span.Y ? Span.X : Progress;
    if (Sample != Span.Z)
    {
        Material->SetScalarParameterValue(TEXT("ContactTime"), Sample);
        Cue.GroundParameters.Z = Sample;
    }
}

bool FGroveStaticShade::Current() const
{
    auto *Subject = Owner.Get();
    auto *Target = Body.Get();
    auto *Receiver = Floor.Get();
    auto *Mark = Projection.Get();
    return Subject && Subject->IsRegistered() && IsValid(Subject->GetOwner()) && !Subject->GetOwner()->IsHidden() &&
           Mark && Mark->IsRegistered() && Subject->GroundContactDecal == Mark &&
           Material.IsValid() && Subject->GroundContactMaterial == Material.Get() &&
           Pattern.IsValid() && Subject->Fracture == Pattern.Get() &&
           Target && Target->IsRegistered() && Target->IsVisible() && !Target->bHiddenInGame &&
           Model.IsValid() && Target->GetStaticMesh() == Model.Get() &&
           Target->GetComponentTransform().Equals(Initial, .01) &&
           Receiver && Receiver->IsRegistered() && Receiver->bReceivesDecals && Receiver->IsVisible() &&
           !Receiver->bHiddenInGame && (!Receiver->GetOwner() || !Receiver->GetOwner()->IsHidden()) &&
           Receiver->GetComponentTransform().Equals(FloorSpace, .01);
}

void FGroveStaticShade::Release()
{
    if (auto *Subject = Owner.Get())
        if (Subject->GroundContactDecal == Projection.Get())
            Subject->GroundContactDecal = nullptr;
    if (auto *Mark = Projection.Get())
        Mark->DestroyComponent();
}

void FGroveContactShade::Remove(UInteractionComponent &Subject, UInteractionSubsystem &Bus)
{
    auto &Records = Bus.RestingContacts;
    for (int32 I = Records.Num() - 1; I >= 0; --I)
        if (!Records[I]->Owner.IsValid() || Records[I]->Owner.Get() == &Subject)
        {
            Records[I]->Release();
            Records.RemoveAtSwap(I, 1, EAllowShrinking::No);
        }
}

void FGroveContactShade::Maintain(UInteractionSubsystem &Bus, bool ClearAll)
{
    auto &Records = Bus.RestingContacts;
    const int32 Limit = ClearAll ? 0 : RestingBudget();
    for (int32 I = Records.Num() - 1; I >= 0; --I)
        if (I >= Limit || !Records[I]->Current())
        {
            Records[I]->Release();
            Records.RemoveAtSwap(I, 1, EAllowShrinking::No);
        }
}

bool FGroveContactShade::Place(UInteractionComponent &Subject, UInteractionSubsystem &Bus)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_RestingContact);
    auto *World = Subject.GetWorld();
    auto *Actor = Subject.GetOwner();
    auto *Material = Subject.GroundContactMaterial.Get();
    auto *Pattern = Subject.Fracture.Get();
    if (!IsValid(Material) || !IsValid(Pattern) || !World || !IsValid(Actor) || Actor->IsHidden() ||
        !Subject.IsRegistered() || !FApp::CanEverRender() || GUsingNullRHI || World->GetNetMode() == NM_DedicatedServer ||
        Bus.RestingContacts.Num() >= RestingBudget() || Subject.GroundContactDecal)
        return false;
    auto *Target = FInteractionGeometry::Resolve(Actor, Subject.MeshComponent).Mesh.Get();
    if (!Target || !Target->IsRegistered() || !Target->IsVisible() || Target->bHiddenInGame ||
        !Pattern->Fits(Target->GetStaticMesh()))
        return false;
    UTexture *Parameter = nullptr;
    FLinearColor Plane;
    if (!Material->GetMaterial() || Material->GetMaterial()->MaterialDomain != MD_DeferredDecal ||
        !Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("LandingMask")), Parameter) ||
        !Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("GroundPlane")), Plane))
        return false;

    const FVector Origin = Target->Bounds.Origin;
    const FVector Extent = Target->Bounds.BoxExtent;
    const FVector Height(0, 0, Extent.Z + 30.);
    FHitResult Hit;
    if (!GroveGround::Probe(World, Actor, Hit, Origin + Height, Origin - Height, .57) ||
        !Hit.GetComponent() || !Hit.GetComponent()->bReceivesDecals)
        return false;
    const float Radius = FMath::Clamp(float(FMath::Min(Extent.X, Extent.Y)), 10.f, 115.f);
    const FTransform Pose = Target->GetComponentTransform();
    const FVector Normal = Hit.ImpactNormal;
    FBox Area(ForceInit);
    TArray<FShadowSample> Samples;
    float Minimum = MAX_flt;
    // Baked support vertices are in source mesh space. Keep the silhouette,
    // including overhangs and negative scale, on the plane under the body.
    for (const auto &Fragment : Pattern->Fragments)
    {
        if (Fragment.Support.Num() < 4 || Fragment.Support.Num() > 128)
            continue;
        for (const FVector &Support : Fragment.Support)
        {
            FVector P = Pose.TransformPosition(Support);
            if (P.ContainsNaN())
                continue;
            const float Gap = float((P - Hit.ImpactPoint).Dot(Normal));
            Minimum = FMath::Min(Minimum, Gap);
            const float Weight = .78f * (1.f - FMath::SmoothStep(.01f * Radius, .48f * Radius, Gap));
            if (Weight < .018f || Samples.Num() >= 4096)
                continue;
            const float Width = .38f * Radius + 5.f + .28f * FMath::Max(0.f, Gap);
            P.Z -= Gap / Normal.Z;
            Area += P - FVector(Width, Width, 0);
            Area += P + FVector(Width, Width, 0);
            Samples.Add({P, Width, Weight, 0.f, 1.f});
        }
    }
    if (Minimum > 8.f || Samples.IsEmpty())
        return false;
    auto *Mark = NewObject<UDecalComponent>(Actor, NAME_None, RF_Transient);
    Mark->DecalSize = FVector::OneVector;
    Mark->SetFadeScreenSize(.002f);
    auto *MID = UMaterialInstanceDynamic::Create(Material, Mark);
    Mark->SetDecalMaterial(MID);
    if (!MID || !DrawContact(Samples, Area, 1.f, *Mark, *MID))
    {
        Mark->DestroyComponent();
        return false;
    }
    MID->SetScalarParameterValue(TEXT("Feather"), .035f);
    MID->SetScalarParameterValue(TEXT("ContactTime"), .5f);
    Mark->RegisterComponent();
    auto Record = MakeShared<FGroveStaticShade>();
    Record->Owner = &Subject;
    Record->Body = Target;
    Record->Floor = Hit.GetComponent();
    Record->Model = Target->GetStaticMesh();
    Record->Projection = Mark;
    Record->Material = Material;
    Record->Pattern = Pattern;
    Record->Initial = Pose;
    Record->FloorSpace = Hit.GetComponent()->GetComponentTransform();
    Subject.GroundContactDecal = Mark;
    if (!Record->Current())
    {
        Record->Release();
        return false;
    }
    Bus.RestingContacts.Add(Record);
    return true;
}
