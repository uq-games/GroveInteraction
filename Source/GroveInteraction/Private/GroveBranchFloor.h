#pragma once

#include "GrovePrimitiveChannel.h"
#include "Interaction/InteractionGeometry.h"

// A visual-only, height-dependent contact envelope. The rigid stem still
// defines the sweep. The optional material uses the same response for bark
// and foliage, and the CPU applies it to attached ignition sites.
struct FGroveBranchFloor : FGrovePrimitiveChannel
{
    static FName Parameter()
    {
        static const FName Key(TEXT("GroveBranchFloor"));
        return Key;
    }

    static TSharedPtr<FGroveBranchFloor> Begin(UStaticMeshComponent *Mesh, const FVector4f &Bed)
    {
        if (!Mesh || Bed.ContainsNaN() || Bed.W <= 0.f)
            return {};
        const int32 Index = Available(Mesh, Parameter());
        if (Index == INDEX_NONE)
            return {};
        for (const auto Name : {TEXT("GroveBranchResponse"), TEXT("GroveScorchResponse")})
        {
            const int32 Other = Mesh->GetCustomPrimitiveDataIndexForVectorParameter(Name);
            if (Other >= 0 && FMath::Abs(Index - Other) < 4)
                return {};
        }
        auto State = MakeShared<FGroveBranchFloor>();
        State->Slot = Index;
        State->Write(Mesh, Bed);
        return State;
    }

    bool Current(UStaticMeshComponent *Target) const { return Owns(Target, Parameter()); }

    FVector Deflect(const FVector &Point, const FTransform &Space, float Height) const
    {
        return FInteractionGeometry::BranchDeflection(Last, Point - Space.GetLocation(), Space.GetUnitAxis(EAxis::Z), Height);
    }
};
