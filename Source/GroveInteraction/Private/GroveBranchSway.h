#pragma once

#include "GrovePrimitiveChannel.h"
#include "Engine/StaticMesh.h"

// Only materials exposing the reserved GroveBranchResponse vector participate.
// XYZ = displacement of a free branch tip in world cm. W = heat in [0,1].
// The hinge, mesh collision and gameplay direction always follow the rigid pose.
struct FGroveBranchSway : FGrovePrimitiveChannel
{
    static TSharedPtr<FGroveBranchSway> Begin(UStaticMeshComponent *Mesh)
    {
        if (!Mesh || !Mesh->GetStaticMesh())
            return {};
        const int32 Index = Available(Mesh, Parameter());
        if (Index == INDEX_NONE)
            return {};
        auto State = MakeShared<FGroveBranchSway>();
        State->Slot = Index;
        State->Previous = Mesh->GetUpVector();
        State->Length = FMath::Abs(Mesh->GetComponentScale().Z) * Mesh->GetStaticMesh()->GetBoundingBox().GetSize().Z;
        return State;
    }

    bool Advance(UStaticMeshComponent *Mesh, float Dt, float Charring)
    {
        if (!Owns(Mesh, Parameter()))
            return false;
        if (Dt <= UE_SMALL_NUMBER)
            return true;
        const FVector Axis = Mesh->GetUpVector();
        if (Dt > .15f || FVector::DotProduct(Previous, Axis) < .7)
        {
            // A long pause, teleport or scrubbing the preview must not launch the crown.
            Deflection = Velocity = FVector::ZeroVector;
        }
        else
        {
            const double Maximum = FMath::Min(36., Length * .066);
            const FVector Drag = ((Previous - Axis) * (Length * .036 / Dt)).GetClampedToMaxSize(Maximum);
            FMath::SpringDamper(Deflection, Velocity, Drag, FVector::ZeroVector, Dt, 3.05f, .32f);
            Deflection = Deflection.GetClampedToMaxSize(Maximum);
            if (Drag.IsNearlyZero() && Deflection.IsNearlyZero(.04) && Velocity.IsNearlyZero(.8))
                Deflection = Velocity = FVector::ZeroVector;
        }
        Previous = Axis;
        Heat = FMath::FInterpConstantTo(Heat, FMath::Clamp(Charring, 0.f, 1.f), Dt, Charring > Heat ? .69f : 1.45f);
        Write(Mesh, FVector4f(FVector3f(Deflection), Heat));
        return true;
    }

    // Weight matches the inertial term in the opt-in needle material.
    // The small wind flutter is local to the shader.
    FVector FuelOffset(float Weight) const { return Deflection * Weight; }

  private:
    static FName Parameter()
    {
        static const FName Name(TEXT("GroveBranchResponse"));
        return Name;
    }

    FVector Previous{}, Deflection{}, Velocity{};
    double Length = 0;
    float Heat = 0;
};
