#pragma once
#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"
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
    // Optional mesh-space axis for asymmetric trees. The socket pair is resolved at bind time.
    FVector LocalRoot{}, LocalCrown{};
    bool UsesStemSockets = false;
    float Scale = 1;
    float RestAngle = 90;
    static FInteractionGeometry Resolve(AActor *Owner, FName Selection, const UCollapseBehavior *Fall = nullptr,
                                        const UBurnBehavior *Fire = nullptr);
    static FTransform Pose(const FTransform &Origin, FVector Pivot, FQuat Rotation);
    FQuat Target(FVector Dir) const;
    struct FFallPose
    {
        FQuat Rotation = FQuat::Identity;
        FVector Tip = FVector::ZeroVector;
        float Angle = 0;
        int32 Samples = 0;
        // Existing terrain probes, relative to the settled mesh origin.
        FVector4f BranchFloor{0, 0, 0, 0};
    };
    FFallPose SolveFall(const UCollapseBehavior &Fall, FVector Dir) const;
    /** World offset in cm. Relative is the uncorrected point minus the mesh origin. Height is local 0..1. */
    static FVector BranchDeflection(const FVector4f &Bed, const FVector &Relative, FVector Axis, float Height);
    FVector Start(const UCollapseBehavior &Fall) const;
    FVector Hit(const UCollapseBehavior &Fall, FVector Dir) const;
    FString Problem() const;
};
