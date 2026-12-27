#include "Interaction/InteractionGeometry.h"
#include "Interaction/Interaction.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "NiagaraComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

FString FInteractionGeometry::Problem() const
{
    if (!Error.IsEmpty())
        return Error;
    if (!Conflict.IsEmpty())
        return Conflict;
    FString List;
    for (auto W : Fixed)
        if (auto *S = W.Get())
            List += S->GetName() + TEXT(" ");
    return List.IsEmpty() ? FString() : List + TEXT("为 Static / Stationary，倒塌需设为可动");
}

FInteractionGeometry FInteractionGeometry::Resolve(AActor *Owner, FName Selection, const UCollapseBehavior *Fall,
                                                   const UBurnBehavior *Fire)
{
    FInteractionGeometry R;
    if (Fall)
        R.RestAngle = FMath::Clamp(Fall->RestAngle, 1.f, 90.f);
    if (!IsValid(Owner) || !Owner->GetRootComponent())
    {
        R.Error = TEXT("请打开视口并添加带模型的静态网格组件");
        return R;
    }
    auto *Root = Owner->GetRootComponent();
    R.Initial = Owner->GetActorTransform();
    R.Bottom = R.Top = R.Pivot = R.Flame = R.Initial.GetLocation();
    if (Root->GetAttachParent())
        R.Conflict = TEXT("请先解除 Actor 的外部挂接");
    TInlineComponentArray<USceneComponent *> Parts(Owner);
    for (auto *S : Parts)
    {
        if (!IsValid(S) || S->IsA<UNiagaraComponent>() || S->IsEditorOnly() || !S->IsRegistered())
            continue;
#if WITH_EDITOR
        if (S->IsVisualizationComponent())
            continue;
#endif
        if (S != Root && !S->IsAttachedTo(Root))
            continue;
        if (S->Mobility != EComponentMobility::Movable)
            R.Fixed.Add(S);
        auto *Body = Cast<UPrimitiveComponent>(S);
        if (S->IsSimulatingPhysics() || (Body && Body->BodyInstance.bSimulatePhysics))
            R.Conflict = S->GetName() + TEXT(" 正在模拟物理，请选择独立的非物理物件");
        if (S != Root && (S->IsUsingAbsoluteLocation() || S->IsUsingAbsoluteRotation()))
            R.Conflict = S->GetName() + TEXT(" 请使用相对位置与旋转");
        auto *M = Cast<UStaticMeshComponent>(S);
        if (!M || !M->GetStaticMesh() || M->IsA<UInstancedStaticMeshComponent>() || M->IsA<USplineMeshComponent>() ||
            M->ComponentHasTag(TEXT("InteractionIgnore")))
            continue;
        R.Choices.Add(M);
        if (!Selection.IsNone() && M->GetFName() == Selection)
            R.Mesh = M;
    }
    if (Selection.IsNone() && R.Choices.Num() == 1)
        R.Mesh = R.Choices[0];
    auto *M = R.Mesh.Get();
    if (!M)
    {
        R.Error = !Selection.IsNone()   ? Selection.ToString() + TEXT(" 已失效，请重新手选或恢复自动")
                  : R.Choices.IsEmpty() ? TEXT("缺少普通静态网格，请添加并指定模型。辅助网格可标记 InteractionIgnore")
                                        : TEXT("存在多个网格，无法唯一确定，请手选作用组件");
        return R;
    }
    const FBox Box = M->GetStaticMesh()->GetBoundingBox();
    const auto T = M->GetComponentTransform();
    R.Size = Box.GetSize() * T.GetScale3D();
    for (auto *S = static_cast<USceneComponent *>(M); S && S->GetOwner() == Owner; S = S->GetAttachParent())
        if (S->GetRelativeScale3D().GetMin() <= 0)
            R.Error = S->GetName() + TEXT(" 含负或零缩放，请使用正缩放");
    if (!Box.IsValid || Box.GetSize().Z <= KINDA_SMALL_NUMBER || R.Size.Z <= KINDA_SMALL_NUMBER || T.ContainsNaN())
        if (R.Error.IsEmpty())
            R.Error = TEXT("模型高度为零或变换无效，请检查边界与缩放");
    if (!R.Error.IsEmpty())
        return R;
    FVector Foot = Box.GetCenter();
    Foot.Z = Box.Min.Z;
    FVector Tip = Foot;
    Tip.Z = Box.Max.Z;
    static const FName RootName(TEXT("GroveRoot")), CrownName(TEXT("GroveCrown"));
    const auto *RootSocket = M->GetStaticMesh()->FindSocket(RootName);
    const auto *CrownSocket = M->GetStaticMesh()->FindSocket(CrownName);
    if (RootSocket || CrownSocket)
    {
        if (IsValid(RootSocket) && IsValid(CrownSocket) && !RootSocket->RelativeLocation.ContainsNaN() &&
            !CrownSocket->RelativeLocation.ContainsNaN() &&
            Box.ExpandBy(2.).IsInsideOrOn(RootSocket->RelativeLocation) &&
            Box.ExpandBy(2.).IsInsideOrOn(CrownSocket->RelativeLocation) &&
            CrownSocket->RelativeLocation.Z - RootSocket->RelativeLocation.Z > Box.GetSize().Z * .5)
        {
            Foot = R.LocalRoot = RootSocket->RelativeLocation;
            Tip = R.LocalCrown = CrownSocket->RelativeLocation;
            R.UsesStemSockets = true;
        }
        else
            R.Warning += TEXT("GroveRoot 与 GroveCrown 需要成对设置且跨度超过模型高度的一半，已回退到边界中心。");
    }
    R.Bottom = T.TransformPosition(Foot);
    R.Top = T.TransformPosition(Tip);
    R.Pivot = R.Bottom;
    if (Fall)
    {
        if (!T.GetUnitAxis(EAxis::Z).Equals(FVector::UpVector, .0001))
            R.Conflict = TEXT("倒塌要求网格局部 +Z 直立，请校正倾斜");
        if (!Fall->AutoLength && !Fall->RequireBasePivot && Fall->Pivot == EGrovePivot::Bottom)
            R.Pivot = R.Initial.GetLocation();
        switch (Fall->Pivot)
        {
        case EGrovePivot::Actor:
            R.Pivot = R.Initial.GetLocation();
            break;
        case EGrovePivot::Custom:
            R.Pivot = T.TransformPosition(Fall->LocalPivot);
            break;
        case EGrovePivot::Socket:
            if (!Fall->PivotSocket.IsNone() && M->DoesSocketExist(Fall->PivotSocket))
                R.Pivot = M->GetSocketLocation(Fall->PivotSocket);
            else
                R.Warning += TEXT("缺少枢轴 Socket，回退到底部。");
            break;
        default:
            break;
        }
    }
    float Fraction = .84f;
    if (Fire)
    {
        if (Fire->Anchor == EGroveAnchor::Bottom)
            Fraction = 0;
        if (Fire->Anchor == EGroveAnchor::Center)
            Fraction = .5f;
        if (Fire->Anchor == EGroveAnchor::Height)
            Fraction = FMath::Clamp(Fire->HeightPercent * .01f, 0.f, 1.f);
        R.Scale = FMath::Clamp(Fire->FlameScale * (Fire->ScaleByHeight ? float(R.Size.Z / 500.) : 1.f), .01f,
                               FMath::Clamp(Fire->MaxScale, .01f, 20.f));
    }
    R.Flame = T.TransformPosition(FMath::Lerp(Foot, Tip, Fraction));
    if (Fire)
    {
        if (Fire->Anchor == EGroveAnchor::Socket)
        {
            if (!Fire->FlameSocket.IsNone() && M->DoesSocketExist(Fire->FlameSocket))
                R.Flame = M->GetSocketLocation(Fire->FlameSocket);
            else
                R.Warning += TEXT("缺少火焰 Socket，回退到树冠 84%。");
        }
        R.Flame += T.TransformVector(Fire->LocalOffset);
    }
    return R;
}
FTransform FInteractionGeometry::Pose(const FTransform &Origin, FVector P, FQuat Rotation)
{
    FQuat Delta = Rotation * Origin.GetRotation().Inverse();
    return FTransform(Rotation, P + Delta.RotateVector(Origin.GetLocation() - P), Origin.GetScale3D());
}
FQuat FInteractionGeometry::Target(FVector Dir) const
{
    const FQuat Delta = FQuat::FindBetweenNormals(FVector::UpVector, Dir);
    return (RestAngle >= 90 ? Delta : FQuat::Slerp(FQuat::Identity, Delta, RestAngle / 90.)) * Initial.GetRotation();
}
// Relative to the current mesh pivot, not the world origin. Shift shoots
// sideways with compression and turn the outer tip back up a little.
FVector FInteractionGeometry::BranchDeflection(const FVector4f &Bed, const FVector &Relative, FVector Axis, float Height)
{
    if (Bed.W <= 0.f || Axis.SizeSquared2D() < .0001)
        return FVector::ZeroVector;
    const float A = FMath::Clamp((Height - .22f) / .33f, 0.f, 1.f);
    const float B = FMath::Clamp((Height - .55f) / .38f, 0.f, 1.f);
    // The tips of dead branches can hang as low as the pivot in the source mesh.
    // Pin the hinge itself, allowing wood outboard of the stem to flex even at h=0.
    const float R2 = float(Relative.Cross(Axis).SizeSquared());
    const float SideWeight = FMath::SmoothStep(.00018f, .00132f, R2 / (Bed.W * Bed.W));
    const float Hinge = FMath::Max(SideWeight, FMath::SmoothStep(.001f, .012f, Height));
    const float Soft = Hinge * FMath::SmoothStep(.11f, .57f, float(Axis.Size2D()));
    // A downhill first sample must not pull the lower branches under the hinge.
    const float Toe = FMath::Clamp(.85f - Bed.X, 0.f, 4.f) * (1.f - FMath::SmoothStep(.05f, .19f, Height));
    const float Surface = FMath::Lerp(FMath::Lerp(Bed.X, Bed.Y, A), Bed.Z, B) + Toe;
    const float Pressure = FMath::Clamp(Surface + 2.6f - float(Relative.Z), 0.f, Bed.W) * Soft;
    if (Pressure <= 0.f)
        return FVector::ZeroVector;
    Axis = Axis.GetSafeNormal2D();
    const FVector Side(-Axis.Y, Axis.X, 0);
    const double Across = Side.Dot(Relative);
    const double Flare = Across / FMath::Sqrt(Across*Across + 289.);
    return Pressure * (Side * (.61 * Flare) + Axis * .19 + FVector::UpVector *
        (1. + .098 * FMath::Clamp(Pressure / 9.f, 0.f, 1.f)));
}

FVector FInteractionGeometry::Start(const UCollapseBehavior &Fall) const
{
    // A 1.1 hand-authored segment is relative to the Actor, even for asymmetric meshes.
    return Fall.AutoLength ? Bottom : Initial.GetLocation();
}
FVector FInteractionGeometry::Hit(const UCollapseBehavior &Fall, FVector Dir) const
{
    return SolveFall(Fall, Dir).Tip;
}

FInteractionGeometry::FFallPose FInteractionGeometry::SolveFall(const UCollapseBehavior &Fall, FVector Dir) const
{
    FFallPose Result;
    Result.Angle = RestAngle;
    Result.Rotation = Target(Dir);
    if (!Fall.AutoLength)
    {
        Result.Tip = Start(Fall) + Dir * Fall.Length;
        return Result;
    }
    Result.Tip = Pivot + (Result.Rotation * Initial.GetRotation().Inverse()).RotateVector(Top - Pivot);
    auto *Body = Mesh.Get();
    auto *World = Body ? Body->GetWorld() : nullptr;
    const double Height = Top.Z - Pivot.Z;
    if (!World || Fall.Pivot != EGrovePivot::Bottom || !FMath::IsFinite(Fall.TerrainRadius) ||
        Fall.TerrainRadius <= 0 || Height < 1. || !Bottom.Equals(Pivot, .01) ||
        !Dir.IsNormalized() || FMath::Abs(Dir.Z) > .0001)
        return Result;

    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_FallTerrain);
    // Trace a tapered envelope around the trunk. Interactive neighbours must still
    // be reached by the Landed sweep, so they cannot prop up the falling tree.
    const double Radius = FMath::Min(double(Fall.TerrainRadius), Height * .23);
    const double Span = FMath::Clamp(.62 * Height, 70., 2400.);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(GroveFallSupport), true, Body->GetOwner());
    int32 Ignored = 0;
    auto Floor = [&](const FVector &P, double &Z) {
        const FVector Ray(0,0,Span);
        for (;;)
        {
            FHitResult H;
            Query.bTraceComplex = true;
            if (!World->LineTraceSingleByChannel(H, P + Ray, P - Ray, ECC_Visibility, Query))
            {
                Query.bTraceComplex = false;
                if (!World->LineTraceSingleByChannel(H, P + Ray, P - Ray, ECC_Visibility, Query))
                    return false;
            }
            if (AActor *Other = H.GetActor(); Other && Other->FindComponentByClass<UInteractionComponent>())
            {
                if (Ignored >= 8)
                    return false;
                Query.AddIgnoredActor(Other);
                ++Ignored;
                continue;
            }
            if (!H.IsValidBlockingHit() || H.ImpactNormal.Z < .55)
                return false;
            Z = H.ImpactPoint.Z;
            return true;
        }
    };
    // Each pair is (distance from hinge / height, compressed radius / crown radius).
    // A second pass accounts for the smaller horizontal reach on uphill ground.
    constexpr double Stations[][2] = {{.22,.13},{.39,.43},{.55,.91},{.68,1.},{.80,.74},{.93,.33},{1.,.08}};
    const FVector Axis = Top - Pivot;
    const double Along = Axis.Dot(Dir);
    const double Lean = FMath::Atan2(Along, Height);
    const double InPlane = FMath::Sqrt(Height * Height + Along * Along);
    FVector Bed = FVector::ZeroVector;
    bool FullBed = false;
    for (int32 Pass = 0; Pass < 2; ++Pass)
    {
        const auto Rotation = FQuat::Slerp(FQuat::Identity,
            FQuat::FindBetweenNormals(FVector::UpVector, Dir), Result.Angle / 90.);
        const auto Trunk = Rotation.RotateVector(Axis);
        double Next = RestAngle;
        int32 Samples = 0;
        for (int32 I = 0; I < UE_ARRAY_COUNT(Stations); ++I)
        {
            const auto &Station = Stations[I];
            const double Length = Station[0] * InPlane;
            double Ground = 0;
            if (!Floor(Pivot + FVector(Trunk.X, Trunk.Y, 0.) * Station[0], Ground))
                continue;
            // The same trace supplies the optional deformation under a limb.
            if (I == 0) Bed.X = Ground;
            if (I == 2) Bed.Y = Ground;
            if (I == 5) Bed.Z = Ground;
            ++Samples;
            const double Rise = Ground + Radius * Station[1] - Pivot.Z;
            Next = FMath::Min(Next, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Rise / Length, -1., 1.)) - Lean));
        }
        FullBed = Samples == UE_ARRAY_COUNT(Stations);
        if (Samples == 0)
            break;
        Result.Samples = Samples;
        const float Previous = Result.Angle;
        Result.Angle = float(FMath::Clamp(Next, 1., double(RestAngle)));
        if (FMath::Abs(Result.Angle - Previous) < .05f)
            break;
    }
    if (Result.Angle != RestAngle)
    {
        const auto Delta = FQuat::FindBetweenNormals(FVector::UpVector, Dir);
        const auto Rotation = FQuat::Slerp(FQuat::Identity, Delta, Result.Angle / 90.);
        Result.Rotation = Rotation * Initial.GetRotation();
        Result.Tip = Pivot + Rotation.RotateVector(Top - Pivot);
    }
    if (FullBed)
    {
        const FQuat Turn = Result.Rotation * Initial.GetRotation().Inverse();
        const double OriginZ = Pivot.Z + Turn.RotateVector(Body->GetComponentLocation() - Pivot).Z;
        const float Limit = FMath::Clamp(float(Size.GetMax() * .35), 2.f, 260.f);
        Result.BranchFloor = FVector4f(FVector3f(Bed - FVector(OriginZ)), Limit);
    }
    return Result;
}
