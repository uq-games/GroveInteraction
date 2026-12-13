#include "Interaction/InteractionGeometry.h"
#include "Interaction/Interaction.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "NiagaraComponent.h"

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
    return FQuat::FindBetweenNormals(FVector::UpVector, Dir) * Initial.GetRotation();
}
FVector FInteractionGeometry::Start(const UCollapseBehavior &Fall) const
{
    // A 1.1 hand-authored segment is relative to the Actor, even for asymmetric meshes.
    return Fall.AutoLength ? Bottom : Initial.GetLocation();
}
FVector FInteractionGeometry::Hit(const UCollapseBehavior &Fall, FVector Dir) const
{
    return Fall.AutoLength ? Pivot + FQuat::FindBetweenNormals(FVector::UpVector, Dir).RotateVector(Top - Pivot)
                           : Start(Fall) + Dir * Fall.Length;
}
