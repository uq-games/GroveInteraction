#include "GroveFragmentMotion.h"
#include "GroveFootprint.h"
#include "GroveGround.h"
#include "GrovePrimitiveChannel.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"

namespace
{
TAutoConsoleVariable<int32> ContactFit(TEXT("gis.FragmentContact"), 1,
    TEXT("Use the planned face for debris spacing and terrain support. 0 = legacy circular estimates."));
TAutoConsoleVariable<int32> AvoidNeighbors(TEXT("gis.FragmentNeighbors"), 1,
    TEXT("Respect nearby authored source and landing footprints at fracture time. Requires gis.FragmentContact."));
TAutoConsoleVariable<int32> UseImpulse(TEXT("gis.FragmentImpulse"), 1,
    TEXT("Scale authored fragment launch by mass, elevation, source distance and gravity. Applies at next break."));
TAutoConsoleVariable<int32> PrintGround(TEXT("gis.FragmentTrace"), 0,
    TEXT("Log planned terrain supports and first contact for authored fragments. For diagnostics only."));
}

bool UGroveFracturePattern::Fits(const UStaticMesh *Model) const
{
    if (!IsValid(Model) || Model != Source || Fragments.Num() < 2 || Fragments.Num() > 48)
        return false;
    for (const auto &Part : Fragments)
        if (!IsValid(Part.Mesh.Get()) || Part.Mesh == Source || Part.Support.Num() > 128 || Part.RestFaces.Num() > 24 ||
            !FMath::IsFinite(Part.RelativeDensity) || Part.RelativeDensity < .05f || Part.RelativeDensity > 20.f ||
            !FMath::IsFinite(Part.VolumeCm3) || Part.VolumeCm3 < 0 || Part.Centroid.ContainsNaN() ||
            Part.RestFaces.ContainsByPredicate([](const FPlane &Face) {
                return !Face.GetNormal().IsNormalized() || !FMath::IsFinite(Face.W) || Face.W <= 0;
            }) ||
            Part.Support.ContainsByPredicate([](const FVector &Point) { return Point.ContainsNaN(); }))
            return false;
    return true;
}

void FGrovePiecePath::Launch(FGroveClip &C, const UStaticMeshComponent &Target, const FGroveFragment &Data,
                             double MeanVolume)
{
    UseFit = ContactFit.GetValueOnGameThread() != 0;
    const auto Box = Data.Mesh->GetBoundingBox();
    Home = Target.GetComponentTransform();
    Pivot = Data.VolumeCm3 > 0 && Box.ExpandBy(.01).IsInsideOrOn(Data.Centroid) ? Data.Centroid : Box.GetCenter();
    C.Origin = Home.TransformPosition(Pivot);
    Size = FMath::Clamp(Target.Bounds.SphereRadius / 150., .3, 2.5);
    const FVector Center = Target.Bounds.Origin;
    const auto Radial = (C.Origin - Center).GetSafeNormal2D();
    const auto Bias = C.Input.HasContact ? (C.Origin - C.Input.Hit).GetSafeNormal2D()
                                         : C.Input.Direction.GetSafeNormal2D();
    Travel = (Radial * 1.28 + Bias * .33 + C.Scatter.GetSafeNormal2D() * .39).GetSafeNormal2D();
    const double Radius = FMath::Max(.001, Target.GetStaticMesh()->GetBoundingBox().GetExtent().Size());
    const double Ratio = FMath::Clamp(Box.GetExtent().Size() / Radius, .1, .8);
    const double Impulse = FMath::Clamp((Blast > 0 ? Blast : C.Input.Strength) / 30., .43, 1.35);
    const double Mass = FMath::Abs(Home.GetDeterminant()) * (Data.VolumeCm3 > 0 ? Data.VolumeCm3 : Box.GetVolume() * .42);
    Footprint = FMath::Clamp(.593 * FMath::Pow(Mass, 1. / 3.), 1., Target.Bounds.SphereRadius * .62 + 1.);
    InverseMass = 1. / FMath::Max(1., Mass * Data.RelativeDensity);
    double Range = Size * (46. + 57. * C.Scatter.Z + 57. * Impulse) * (1.23 - Ratio);
    Angle = (.69 + .91 * C.Scatter.Z + Impulse * .52) * (1.45 - Ratio);
    if (MeanVolume > 0 && Data.VolumeCm3 > 0)
    {
        // For similarly shaped pieces of uniform density, exposed area divided by mass
        // scales as inverse length. Use the actual centroids and volume from the bake.
        const double RelativeArea = FMath::Pow(MeanVolume / Data.VolumeCm3, 1. / 3.);
        const double Elevation = FMath::Clamp(.5 + (C.Origin.Z - Center.Z) / (2 * Target.Bounds.BoxExtent.Z + 1.), 0., 1.);
        const double Reach = FMath::Max(1., 2. * Target.Bounds.SphereRadius);
        const double Distance = Blast > 0 ? FVector::Dist(C.Origin, Center) / Reach :
            C.Input.HasContact ? FMath::Clamp(FVector::Dist(C.Origin, C.Input.Hit) / Reach, 0., 1.) : .47;
        Response = FMath::Clamp(RelativeArea * (.75 + .53 * Elevation) * (1.21 - .52 * Distance) /
            FMath::Sqrt(double(Data.RelativeDensity)), .42, 1.64);
        Range = Size * (14. + 111. * FMath::Square(C.Scatter.Z) + 51. * Impulse) * (1.15 - .60 * Ratio) * Response;
        Angle *= .62 + .38 * Response;
        if (const auto *World = Target.GetWorld())
        {
            const double Down = -World->GetGravityZ();
            if (FMath::IsFinite(Down) && Down > 0.)
                Gravity = Down;
        }
    }
    if (Blast > 0)
    {
        // A pressure wave acts from inside, irrespective of the event that ignited the source.
        // Near the centreline (hoops and lids) microscopic asymmetry is not a useful direction.
        const FVector Noise = C.Scatter.GetSafeNormal2D(UE_SMALL_NUMBER, FVector::RightVector);
        const double Arm = FMath::Clamp(FVector::DistXY(C.Origin, Center) /
            FMath::Max(1., Target.Bounds.SphereRadius * .24), 0., 1.);
        Travel = (Radial * Arm + Noise * .38).GetSafeNormal2D(UE_SMALL_NUMBER, Noise);
        const double Reach = FMath::Min(2.35 * Target.Bounds.SphereRadius, FMath::Max(1., .63 * C.Radius));
        Range = Reach * (.53 + .41 * Impulse + .54 * C.Scatter.Z) * FMath::Sqrt(Response);
        Angle = (.73 + 2.21 * C.Scatter.Z + .61 * Impulse) * (.82 + .33 * Response);
    }
    C.Landing = C.Origin + Travel * Range;
    // Preserve the angular impulse when neighbouring fragments redirect the final slide.
    Axis = (FVector::CrossProduct(FVector::UpVector, Travel) + C.Scatter * .39)
               .GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
}

double FGrovePiecePath::RestFace(const FGroveFragment &Data, const FVector &UpAxis, FQuat &Align) const
{
    const FQuat Rest = FQuat(Axis, Angle) * Home.GetRotation();
    Align = FQuat::Identity;
    // Choose the nearest stable face and account for nonuniform or mirrored scale. The inverse transpose
    // converts its local plane normal. The reciprocal length converts its distance to world centimetres.
    double Score = -2., Lift = -1.;
    const FVector InverseScale = FTransform::GetSafeScaleReciprocal(Home.GetScale3D());
    for (const FPlane &Face : Data.RestFaces)
    {
        const FVector V = Rest.RotateVector(Face.GetNormal() * InverseScale);
        const double Len = V.Size();
        if (Len < UE_SMALL_NUMBER)
            continue;
        const double Height = Face.W / Len;
        const double Rank = -(V / Len).Dot(UpAxis) - .087 * Height / Footprint;
        if (Rank > Score)
        {
            Score = Rank;
            Align = FQuat::FindBetweenNormals(V / Len, -UpAxis);
            Lift = Height;
        }
    }
    return Lift;
}

void FGrovePiecePath::FindNeighbors(TConstArrayView<FGroveClip> Pieces, const UStaticMeshComponent &Target,
                                    TArray<FGroveObstacle> &Neighbors)
{
    auto *World = Target.GetWorld();
    if (!World || !World->IsGameWorld() || !AvoidNeighbors.GetValueOnGameThread())
        return;
    auto *Bus = World->GetSubsystem<UInteractionSubsystem>();
    if (!Bus)
        return;
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_FractureNeighbors);
    const FVector At = Target.Bounds.Origin;
    const double Base = At.Z - Target.Bounds.BoxExtent.Z;
    double Reach = 0.;
    for (const auto &C : Pieces)
        Reach = FMath::Max(Reach, FVector::DistXY(At, C.Landing) + C.Piece->Footprint);
    Reach += FMath::Clamp(Target.Bounds.SphereRadius * .86, 36., 160.);
    TArray<UInteractionComponent *> Sources;
    Bus->NearbyFractures(At, Reach + 540., Target.GetOwner(), Sources);
    constexpr int32 Limit = 96;
    for (const auto *Object : Sources)
    {
        if (Neighbors.Num() == Limit)
            break;
        auto *Actor = Object->GetOwner();
        auto *Model = FInteractionGeometry::Resolve(Actor, Object->MeshComponent).Mesh.Get();
        auto *Set = Object->Fracture.Get();
        if (!Model || !Model->IsRegistered() || !Set->Fits(Model->GetStaticMesh()))
            continue;
        const double Height = Model->Bounds.Origin.Z - Model->Bounds.BoxExtent.Z;
        const double Layer = FMath::Clamp((Target.Bounds.SphereRadius + Model->Bounds.SphereRadius) * .4, 40., 125.);
        bool Reserve = !Actor->IsHidden() && Model->IsVisible();
        if (IsValid(Object->Visuals.Get()))
        {
            for (const auto &Clip : Object->Visuals->Clips)
            {
                const auto *Other = Clip.Piece.Get();
                if (!Other || !Clip.Started || Clip.Finished || !Clip.Node.IsValid() || !Other->Planned ||
                    Other->Pattern != Set || !Set->Fragments.IsValidIndex(Other->Index))
                    continue;
                if (Clip.Track.Motion == EGroveMotion::Gather)
                    Reserve = true;
                if (Neighbors.Num() == Limit || FMath::Abs(Other->Plane.Z - Base) > Layer ||
                    FVector::DistSquaredXY(At, Clip.Landing) > FMath::Square(Reach + 3. * Other->Footprint))
                    continue;
                auto &Lock = Neighbors.AddDefaulted_GetRef();
                Lock.Center = Clip.Landing;
                const auto &Shape = Set->Fragments[Other->Index];
                const FQuat Orientation = Other->Settle * FQuat(Other->Axis, Other->Angle) * Other->Home.GetRotation();
                Lock.Hull.Project(Shape.Support, Other->Pivot, Other->Home.GetScale3D(), Orientation, Other->Footprint);
            }
        }
        // A visibly intact or reconstructing source needs its own space. Sample the
        // original geometry rather than the large rotated world-space bounding box.
        if (!Reserve || Neighbors.Num() == Limit || FMath::Abs(Height - Base) > Layer ||
            FVector::DistSquaredXY(At, Model->Bounds.Origin) > FMath::Square(Reach + Model->Bounds.SphereRadius))
            continue;
        TArray<FVector> Vertices;
        for (const auto &Shape : Set->Fragments)
            Vertices.Append(Shape.Support);
        const FTransform &Pose = Model->GetComponentTransform();
        auto &Lock = Neighbors.AddDefaulted_GetRef();
        Lock.Center = Model->Bounds.Origin;
        Lock.Hull.Project(Vertices, Pose.InverseTransformPosition(Lock.Center), Pose.GetScale3D(),
                          Pose.GetRotation(), Model->Bounds.SphereRadius);
    }
}

void FGrovePiecePath::Plan(TArrayView<FGroveClip> Pieces, UStaticMeshComponent *Target)
{
    if (!Target || Pieces.IsEmpty() || Pieces.Num() > 48)
        return;
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_PlanFracture);
    const bool Fit = ContactFit.GetValueOnGameThread() != 0;
    TArray<FGroveFootprint> Hulls;
    double MeanVolume = 0.;
    if (UseImpulse.GetValueOnGameThread())
    {
        for (auto &C : Pieces)
        {
            const auto *Set = C.Piece ? C.Piece->Pattern.Get() : nullptr;
            if (!Set || !Set->Fragments.IsValidIndex(C.Piece->Index))
                return;
            const double Volume = Set->Fragments[C.Piece->Index].VolumeCm3;
            if (Volume <= 0.)
            {
                MeanVolume = 0.;
                break;
            }
            MeanVolume += Volume / Pieces.Num();
        }
    }
    if (Fit)
        Hulls.Reserve(Pieces.Num());
    for (auto &C : Pieces)
    {
        const auto *Set = C.Piece ? C.Piece->Pattern.Get() : nullptr;
        if (!Set || Set->Source != Target->GetStaticMesh() || !Set->Fragments.IsValidIndex(C.Piece->Index))
            return;
        FGrovePiecePath &Path = *C.Piece;
        const auto &Data = Set->Fragments[Path.Index];
        Path.Launch(C, *Target, Data, MeanVolume);
        if (Fit)
        {
            FQuat Align;
            Path.RestFace(Data, FVector::UpVector, Align);
            const FQuat Orientation = Align * FQuat(Path.Axis, Path.Angle) * Path.Home.GetRotation();
            Hulls.AddDefaulted_GetRef().Project(Data.Support, Path.Pivot, Path.Home.GetScale3D(),
                                               Orientation, Path.Footprint);
        }
    }
    TArray<FGroveObstacle> Neighbors;
    if (Fit)
        FindNeighbors(Pieces, *Target, Neighbors);
    if (PrintGround.GetValueOnGameThread())
        UE_LOG(LogTemp, Display, TEXT("GIS_FRAGMENT_PLAN parts=%d neighbors=%d"), Pieces.Num(), Neighbors.Num());
    Relax(Pieces, Hulls, Neighbors, Neighbors.IsEmpty() ? (Fit ? 16 : 10) : 28);
    if (!Fit)
        return;

    // A slope can change the chosen face. After spacing the pieces on that slope,
    // sample again for centres moved well beyond the original local tangent plane.
    for (int32 Round = 0; Round < 3; ++Round)
    {
        bool Changed = false;
        for (int32 I = 0; I < Pieces.Num(); ++I)
        {
            auto &C = Pieces[I];
            FGrovePiecePath &Path = *C.Piece;
            if (Round && FVector::DistSquaredXY(C.Landing, Path.Plane) < FMath::Square(FMath::Max(2., Path.Footprint * .14)))
                continue;
            const FVector Previous = Path.Normal;
            Path.FindTerrain(C, *Target);
            if (Path.Normal.Equals(Previous, .0001))
                continue;
            const auto &Data = Path.Pattern->Fragments[Path.Index];
            FQuat Align;
            Path.RestFace(Data, Path.Normal, Align);
            const FQuat Orientation = Align * FQuat(Path.Axis, Path.Angle) * Path.Home.GetRotation();
            Hulls[I].Project(Data.Support, Path.Pivot, Path.Home.GetScale3D(), Orientation, Path.Footprint);
            Changed = true;
        }
        if (!Changed)
            break;
        Relax(Pieces, Hulls, Neighbors, Neighbors.IsEmpty() ? (Round ? 6 : 12) : 16);
    }
}

void FGrovePiecePath::Relax(TArrayView<FGroveClip> Pieces, TConstArrayView<FGroveFootprint> Hulls,
                            TConstArrayView<FGroveObstacle> Neighbors, int32 Passes)
{
    const bool Fit = !Hulls.IsEmpty();
    for (int32 Pass = 0; Pass < Passes; ++Pass)
    {
        bool Adjusted = false;
        for (int32 I = 0; I < Pieces.Num(); ++I)
            for (int32 J = I + 1; J < Pieces.Num(); ++J)
            {
                auto &A = Pieces[I];
                auto &B = Pieces[J];
                FVector Delta = A.Landing - B.Landing;
                Delta.Z = 0;
                FVector Correction;
                if (Fit)
                {
                    const double Skin = .6 + FMath::Min(A.Piece->Footprint, B.Piece->Footprint) * .045;
                    Correction = Hulls[I].Separate(Hulls[J], Delta, Skin);
                    if (Correction.IsNearlyZero())
                        continue;
                }
                else
                {
                    const double Gap = A.Piece->Footprint + B.Piece->Footprint;
                    const double D2 = Delta.SizeSquared();
                    if (D2 >= FMath::Square(Gap - .05))
                        continue;
                    const double D = FMath::Sqrt(D2);
                    Correction = (D > .001 ? Delta / D : FVector::ForwardVector) * (Gap - D);
                }
                const double Weight = A.Piece->InverseMass / (A.Piece->InverseMass + B.Piece->InverseMass);
                Correction *= .92;
                A.Landing += Correction * Weight;
                B.Landing -= Correction * (1. - Weight);
                Adjusted = true;
            }
        // Earlier groups keep their assigned pose, even in the middle of a flight.
        // Only the new group yields. This prevents visible jumps in settled debris.
        if (!Neighbors.IsEmpty())
            for (int32 I = 0; I < Pieces.Num(); ++I)
            {
                auto &A = Pieces[I];
                for (const auto &Fixed : Neighbors)
                {
                    const FVector Delta = A.Landing - Fixed.Center;
                    const FVector Correction = Hulls[I].Separate(Fixed.Hull, Delta, 1.74);
                    if (!Correction.IsNearlyZero())
                    {
                        A.Landing += Correction;
                        Adjusted = true;
                    }
                }
            }
        if (!Adjusted)
            break;
    }
    if (Neighbors.IsEmpty())
        return;

    // Two immovable hulls can repeatedly push a piece back into the same narrow
    // gap. For trapped pieces only, try short straight exits from the blocked
    // region. Bound both work and deflection instead of teleporting across a pile.
    int32 Attempts = 0;
    for (int32 I = 0; I < Pieces.Num() && Attempts < 8; ++I)
    {
        auto &A = Pieces[I];
        auto ExitAt = [&](const FVector &P, const FVector &Direction) {
            double Step = 0.;
            for (const auto &Lock : Neighbors)
                Step = FMath::Max(Step, Hulls[I].ExitDistance(Lock.Hull, P - Lock.Center, Direction, .85));
            for (int32 J = 0; J < Pieces.Num(); ++J)
                if (I != J)
                    Step = FMath::Max(Step, Hulls[I].ExitDistance(Hulls[J], P - Pieces[J].Landing, Direction, .31));
            return Step;
        };
        if (ExitAt(A.Landing, FVector::ForwardVector) == 0.)
            continue;
        ++Attempts;
        double Best = FMath::Clamp(Hulls[I].Radius * 2.4 + A.Piece->Size * 94., 54., 210.);
        FVector Final = A.Landing;
        for (int32 AxisId = 0; AxisId < 2 * FGroveFootprint::Count; ++AxisId)
        {
            const FVector Direction = FGroveFootprint::Axis(AxisId % FGroveFootprint::Count) *
                (AxisId < FGroveFootprint::Count ? 1. : -1.);
            double Length = 0.;
            for (int32 K = 0; K < 8 && Length < Best; ++K)
            {
                const FVector P = A.Landing + Direction * Length;
                const double Step = ExitAt(P, Direction);
                if (Step <= 0.)
                {
                    Best = Length;
                    Final = P;
                    break;
                }
                Length += Step + .06;
            }
        }
        A.Landing = Final;
    }
}

void FGrovePiecePath::FindTerrain(const FGroveClip &Clip, const UStaticMeshComponent &Target)
{
    Plane = FVector(Clip.Landing.X, Clip.Landing.Y, Target.Bounds.Origin.Z - Target.Bounds.BoxExtent.Z);
    Normal = FVector::UpVector;
    GroundSource.Reset();
    // Triangle edges and small openings occasionally miss a single vertical ray.
    // A nearby sample still supplies a local plane. Do not look through a solid wall.
    for (const FVector Offset : {FVector::ZeroVector, FVector(1.9,-.81,0), FVector(-1.9,.81,0)})
    {
        FHitResult Hit;
        const FVector P = Plane + Offset * Size;
        if (GroveGround::Probe(Target.GetWorld(), Target.GetOwner(), Hit, P + FVector(0, 0, 85 * Size),
                               P - FVector(0, 0, 200 * Size), .5))
        {
            Plane = Hit.ImpactPoint;
            Normal = Hit.ImpactNormal;
            GroundSource = Hit.GetComponent();
            break;
        }
        if (!UseFit || Hit.bBlockingHit)
            break;
    }
    Planned = true;
}

UStaticMesh *FGrovePiecePath::Prepare(FGroveClip &C, UStaticMeshComponent *Target)
{
    auto *Set = Pattern.Get();
    if (!Target || !Set || !Set->Fragments.IsValidIndex(Index) || Set->Source != Target->GetStaticMesh())
        return nullptr;
    const auto &Data = Set->Fragments[Index];
    auto *Shape = Data.Mesh.Get();
    if (!IsValid(Shape))
        return nullptr;
    if (Footprint == 0)
        Launch(C, *Target, Data);
    const FVector Center = Target->Bounds.Origin;
    Travel = (C.Landing - C.Origin).GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
    if (!UseFit)
        Axis = (FVector::CrossProduct(FVector::UpVector, Travel) + C.Scatter * .39)
                   .GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
    const FQuat Rest = FQuat(Axis, Angle) * Home.GetRotation();
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_FitFragment);
    if (!Planned)
        FindTerrain(C, *Target);
    auto SupportHeight = [&](const FQuat &Rotation) {
        const FVector Local = Rotation.UnrotateVector(Normal) * Home.GetScale3D();
        if (Data.Support.IsEmpty())
            return .78 * FVector::DotProduct(Local.GetAbs(), Shape->GetBoundingBox().GetExtent());
        double Lift = 0;
        for (const auto &P : Data.Support)
            Lift = FMath::Max(Lift, FVector::DotProduct(Local, Pivot - P));
        return Lift;
    };
    double Lift = RestFace(Data, Normal, Settle);
    if (Lift < 0.)
        Lift = SupportHeight(Rest);
    auto OnPlane = [&](double Before, double Height) {
        FVector P = C.Landing - Travel * (Size * Before);
        const double Slope = (P.X - Plane.X) * Normal.X + (P.Y - Plane.Y) * Normal.Y;
        P.Z = Plane.Z + (Height - Slope) / Normal.Z - .34 * Size;
        return P;
    };
    const auto RotationAt = [&](double Spin, double Flatten) {
        return FQuat::Slerp(FQuat::Identity, Settle, Flatten) * FQuat(Axis, Angle * Spin) * Home.GetRotation();
    };
    const double TouchHeight = SupportHeight(RotationAt(.82, .16));
    Touch = OnPlane(8., TouchHeight);
    Skip = OnPlane(2., SupportHeight(RotationAt(.962, .85)));
    C.Landing = OnPlane(0., Lift);
    SupportLift = Lift;
    if (UseFit && GroundSource.IsValid() && Data.Support.Num() >= 4)
    {
        // The centre of a mass may be above a dip. Find different load-bearing
        // corners and sample up to four of them. A nearby wall must not lift the rock.
        const FQuat Final = Settle * Rest;
        const FVector Directions[] = {FVector::ForwardVector, -FVector::ForwardVector,
                                      FVector::RightVector, -FVector::RightVector};
        double Scores[] = {-UE_DOUBLE_BIG_NUMBER, -UE_DOUBLE_BIG_NUMBER, -UE_DOUBLE_BIG_NUMBER, -UE_DOUBLE_BIG_NUMBER};
        FVector Corners[4];
        for (const auto &Vertex : Data.Support)
        {
            const FVector Offset = Final.RotateVector((Vertex - Pivot) * Home.GetScale3D());
            const double Height = Offset.Dot(Normal);
            for (int32 I = 0; I < 4; ++I)
            {
                const double Score = .32 * Offset.Dot(Directions[I]) - Height;
                if (Score > Scores[I])
                {
                    Scores[I] = Score;
                    Corners[I] = C.Landing + Offset;
                }
            }
        }
        const double Limit = FMath::Clamp(Footprint * .81, 2., 26. * Size);
        double Best = -UE_DOUBLE_BIG_NUMBER;
        for (int32 I = 0; I < 4; ++I)
        {
            bool Distinct = true;
            for (int32 J = 0; J < I; ++J)
                Distinct &= FVector::DistSquaredXY(Corners[I], Corners[J]) > 1.;
            if (!Distinct)
                continue;
            const FVector Ray(0, 0, Limit + .5 * Footprint + 2.);
            FHitResult Corner;
            if (!GroveGround::Probe(Target->GetWorld(), Target->GetOwner(), Corner,
                                    Corners[I] + Ray, Corners[I] - Ray, .5) ||
                GroundSource.Get() != Corner.GetComponent())
                continue;
            const double Correction = Corner.ImpactPoint.Z - Corners[I].Z - .25 * Size;
            if (FMath::Abs(Correction) <= Limit)
                Best = FMath::Max(Best, Correction);
        }
        if (Best > -Limit)
        {
            const double Adjust = FMath::Max(Best, -Size * 1.2);
            C.Landing.Z += Adjust;
            Skip.Z += .83 * Adjust;
            Touch.Z += .48 * Adjust;
        }
    }
    const double Impulse = FMath::Clamp((Blast > 0 ? Blast : C.Input.Strength) / 30., .43, 1.35);
    FirstGround = Touch - Normal * TouchHeight;
    if (PrintGround.GetValueOnGameThread())
        UE_LOG(LogTemp, Display,
            TEXT("GIS_FRAGMENT_SUPPORT piece=%d floor=%s P=%s N=%s landing=%s first=%s footprint=%.2f response=%.3f"),
            Index, *GetNameSafe(GroundSource.Get()), *Plane.ToCompactString(), *Normal.ToCompactString(),
            *C.Landing.ToCompactString(), *FirstGround.ToCompactString(), Footprint, Response);
    const double LaunchSpeed = (Blast > 0 ? (155. + 182. * C.Scatter.Z + 108. * Impulse) :
        (110. + 99. * C.Scatter.Z + 68. * Impulse)) * FMath::Sqrt(Size) * Response;
    const double Height = C.Origin.Z - Touch.Z;
    Flight = (LaunchSpeed + FMath::Sqrt(FMath::Max(0., LaunchSpeed * LaunchSpeed + 2. * Gravity * Height))) / Gravity;
    Flight = FMath::Clamp(Flight, .32, 1.13);
    Delay = FMath::Clamp((C.Origin.Z - Center.Z) / (2 * Target->Bounds.BoxExtent.Z + 1.) + .5, 0., 1.);
    return Shape;
}

double FGrovePiecePath::ContactTime(const FGroveClip &Clip) const
{
    return FMath::Min(Flight, Clip.Duration * (Clip.Track.Motion == EGroveMotion::Gather ? .34 : .71));
}

bool FGrovePiecePath::BindImpact(FGroveClip &Cue, TConstArrayView<FGroveClip> Clips)
{
    TArray<FVector, TInlineAllocator<4>> Selected;
    for (const auto &Other : Clips)
        if (Other.Serial == Cue.Serial && !Other.Finished && Other.SourcePiece != INDEX_NONE &&
            Other.Track.TrackId == Cue.Track.TrackId && Other.Track.Module == Cue.Track.Module)
            Selected.Add(Other.Origin);
    const FGroveClip *Strongest = nullptr;
    double Best = 0;
    for (const auto &C : Clips)
    {
        if (!C.Piece || C.Serial != Cue.Serial || C.Generation != Cue.Generation || C.Finished ||
            !C.Started || !C.Node.IsValid() || C.Piece->ContactTime(C) <= 0.)
            continue;
        const double Weight = C.Piece->ContactWeight();
        const FVector P = C.Piece->ContactPoint();
        const double Separation = FMath::Clamp(Weight * 2., 24., 90.);
        if (Selected.ContainsByPredicate([&](FVector Q) {
                return FVector::DistSquaredXY(P, Q) < Separation * Separation;
            }))
            continue;
        // Footprint approximates the cube root of mass. Prefer heavier pieces moving
        // downward faster, but distribute secondary puffs over distinct landing sites.
        // A very short restore, or a pivot starting under the support plane,
        // can force the last step uphill. Keep a deterministic lowest-priority cue.
        const double Speed = FMath::Max(1., .5 * C.Piece->Gravity * C.Piece->ContactTime(C) +
            (C.Origin.Z - C.Piece->Touch.Z) / C.Piece->ContactTime(C));
        const double Score = Weight * Weight * Weight * Speed;
        if (Score > Best)
        {
            Strongest = &C;
            Best = Score;
        }
    }
    if (!Strongest)
        return false;
    const auto &Path = *Strongest->Piece;
    Cue.SourcePiece = Strongest->Index;
    Cue.Origin = Path.ContactPoint();
    Cue.Normal = Path.ContactNormal();
    Cue.Arrival = float(Path.ContactTime(*Strongest));
    Cue.Age -= Cue.Arrival;
    if (PrintGround.GetValueOnGameThread())
        UE_LOG(LogTemp, Display, TEXT("GIS_FRAGMENT_CUE track=%s piece=%d time=%.5f at=%s"),
               *Cue.Track.TrackId.ToString(), Cue.SourcePiece, Cue.Arrival, *Cue.Origin.ToCompactString());
    if (Cue.Track.Module == EGroveModule::Niagara)
        Cue.Scale *= FMath::Clamp(float(Path.ContactWeight() / 31.), .55f, 1.55f);
    return true;
}

bool FGrovePiecePath::BindSurface(UStaticMeshComponent &Part)
{
    auto *Override = Blast > 0 && Pattern.IsValid() ? Pattern->ExplosionMaterial.Get() : nullptr;
    if (!IsValid(Override))
        return false;
    // The transient fragment belongs exclusively to the presentation player. Never change
    // the interactive mesh, its material instances or any of its primitive data.
    for (int32 I = 0; I < Part.GetNumMaterials(); ++I)
        Part.SetMaterial(I, Override);
    if (Override->GetBlendMode() == BLEND_Masked)
        HeatSlot = FGrovePrimitiveChannel::Available(&Part, TEXT("GroveDebrisResponse"));
    Coating.Reset();
    return true;
}

void FGrovePiecePath::UpdateSurface(UStaticMeshComponent &Part, const FGroveClip &Clip)
{
    if (HeatSlot == INDEX_NONE)
        return;
    const float Age = FMath::Max(0.f, Clip.Age);
    const float Seed = FMath::Frac((Index + 1.f) * .618034f + .31f * Clip.Scatter.Z);
    const float End = Clip.Duration * (1.f - .087f * Seed);
    const float Start = End - FMath::Min(1.19f, Clip.Duration * .19f);
    const bool Heated = Clip.Input.Type == GroveTags::BurnEnded || Clip.Before.HasTag(GroveTags::Burning);
    const float Heat = Heated ? 1.f - FMath::SmoothStep(.056f, 1.48f + Seed * 1.61f, Age) : 0.f;
    const float Erosion = FMath::SmoothStep(Start, End, Age);
    const FVector4f Surface(FMath::RoundToFloat(Heat * 72.f) / 72.f, Heated ? 1.f : 0.f, Erosion, Seed);
    if (Surface != LastSurface)
    {
        LastSurface = Surface;
        Part.SetCustomPrimitiveDataVector4f(HeatSlot, Surface);
    }
}

FTransform FGrovePiecePath::Pose(const FGroveClip &Clip, const FTransform &Current) const
{
    const bool Rebuild = Clip.Track.Motion == EGroveMotion::Gather;
    const double Life = FMath::Clamp(double(Clip.Age) / Clip.Duration, 0., 1.);
    const double Duration = ContactTime(Clip);
    const double T = FMath::Min(1., Clip.Age / Duration);
    const double Bounce = FMath::Clamp((Clip.Age - Duration) / (Duration * .215), 0., 1.);
    const double Tap = FMath::Clamp((Clip.Age - Duration * 1.215) / (Duration * .088), 0., 1.);
    FVector P = FMath::Lerp(Clip.Origin, Touch, T);
    P += (Skip - Touch) * Bounce + (Clip.Landing - Skip) * Tap;
    P.Z += (.5 * Gravity) * Duration * Duration *
           (T * (1. - T) + .046225 * Bounce * (1. - Bounce) + .007744 * Tap * (1. - Tap));
    const double Spin = T * .82 + Bounce * .142 + Tap * .038;
    const double Flatten = .16 * FMath::SmoothStep(.57, 1., T) + .69 * Bounce + .15 * Tap;
    FQuat Rotation = FQuat::Slerp(FQuat::Identity, Settle, Flatten) * FQuat(Axis, Angle * Spin) * Home.GetRotation();
    FVector Scale = Home.GetScale3D();
    if (Rebuild)
    {
        // Reassemble from low to high. A fully seated piece exactly reproduces the source-space transform.
        const double S = FMath::SmoothStep(.485 + .182 * Delay, .841 + .144 * Delay, Life);
        const double Arc = FMath::Sin(S * UE_DOUBLE_PI);
        P = FMath::Lerp(P, Current.TransformPosition(Pivot), S);
        P.Z += Arc * Size * (26. + 28. * Delay);
        Rotation = FQuat::Slerp(Rotation, Current.GetRotation(), S);
        Scale = FMath::Lerp(Scale, Current.GetScale3D(), S);
    }
    else if (HeatSlot == INDEX_NONE && Life > .715)
    {
        // A fallback mesh has no erosion shader. Scaling about its centre lifts the
        // bottom away from the floor. Contract toward its fitted contact plane,
        // using the adjusted landing so the final terrain correction is preserved.
        // First contact is capped at .71 of the lifetime. Keep that cue exact.
        const double Order = FMath::Frac((Index + 1.) * .61803398875 + .25 * Clip.Scatter.Z);
        const double Retire = FMath::SmoothStep(.715 + .112 * Order, .931 + .069 * Order, Life);
        P = FMath::Lerp(P, Clip.Landing - Normal * SupportLift, Retire);
        Scale *= 1. - Retire;
    }
    return FTransform(Rotation, P - Rotation.RotateVector(Pivot * Scale), Scale);
}
