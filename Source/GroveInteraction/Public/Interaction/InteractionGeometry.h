#pragma once
#include "CoreMinimal.h"
class AActor;
class USceneComponent;
class UStaticMeshComponent;
class UBurnBehavior;
class UCollapseBehavior;

// A snapshot of an upright model. The mesh bounds never depend on the animated world AABB.
struct GROVEINTERACTION_API FInteractionGeometry
{
    TWeakObjectPtr<UStaticMeshComponent> Mesh;
    TArray<TWeakObjectPtr<UStaticMeshComponent>> Choices;
    TArray<TWeakObjectPtr<USceneComponent>> Fixed;
    FString Error, Conflict, Warning;
    FTransform Initial = FTransform::Identity;
    FVector Bottom{}, Top{}, Pivot{}, Flame{}, Size{};
    float Scale = 1;
    static FInteractionGeometry Resolve(AActor *Owner, FName Selection, const UCollapseBehavior *Fall = nullptr,
                                        const UBurnBehavior *Fire = nullptr);
    static FTransform Pose(const FTransform &Origin, FVector Pivot, FQuat Rotation);
    FQuat Target(FVector Dir) const;
    FVector Start(const UCollapseBehavior &Fall) const;
    FVector Hit(const UCollapseBehavior &Fall, FVector Dir) const;
    FString Problem() const;
};