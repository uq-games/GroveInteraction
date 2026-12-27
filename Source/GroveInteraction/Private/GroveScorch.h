#pragma once

#include "GrovePrimitiveChannel.h"
#include "Engine/StaticMesh.h"

// Store accumulated exposure at the base, 1/3, 2/3 and top. Materials interpolate in the
// original mesh frame. A wet trunk cools immediately but does not turn green again on contact.
struct FGroveScorch : FGrovePrimitiveChannel
{
    static TSharedPtr<FGroveScorch> Begin(const UStaticMeshComponent *Mesh)
    {
        if (!Mesh || !Mesh->GetStaticMesh())
            return {};
        const int32 Index = Available(Mesh, Parameter());
        const int32 Sway = Mesh->GetCustomPrimitiveDataIndexForVectorParameter(TEXT("GroveBranchResponse"));
        if (Index == INDEX_NONE || (Sway >= 0 && FMath::Abs(Sway - Index) < 4))
            return {};
        auto State = MakeShared<FGroveScorch>();
        State->Slot = Index;
        return State;
    }

    void Ignite(const UStaticMeshComponent *Mesh, bool Hit, FVector Contact, float Lifetime)
    {
        const FBox Bounds = Mesh->GetStaticMesh()->GetBoundingBox();
        const FVector Local = Mesh->GetComponentTransform().InverseTransformPosition(Contact);
        Height = Hit && Bounds.ExpandBy(2.).IsInsideOrOn(Local)
                     ? FMath::Clamp(float((Local.Z - Bounds.Min.Z) / FMath::Max(1., Bounds.GetSize().Z)), 0.f, 1.f)
                     : .24f;
        Hold = FMath::Clamp(Lifetime, 0.f, 60.f);
        Elapsed = 0;
    }

    bool Advance(UStaticMeshComponent *Mesh, float Dt, bool Burning)
    {
        if (!Owns(Mesh, Parameter()))
            return false;
        if (Dt <= UE_SMALL_NUMBER)
            return true;
        if (Burning)
        {
            // Only integrate the portion of this step reached by the flame front. Include
            // the exposure left by an earlier ignition, even if the trunk has since fallen.
            const float Previous = Elapsed;
            Elapsed += Dt;
            FVector4f Next = Last;
            for (int32 I = 0; I < 4; ++I)
            {
                const float Delta = I / 3.f - Height;
                const float Delay = FMath::Max(.0f, FMath::Abs(Delta) - .11f) * (Delta < 0 ? 2.41f : 1.77f);
                const float Active = FMath::Max(.0f, Elapsed - FMath::Max(Previous, Delay));
                Next[I] = FMath::Min(1.f, Next[I] + Active * .66f);
            }
            Write(Mesh, Next);
            Marks = Next;
            Remaining = Hold;
        }
        else
        {
            Remaining = FMath::Max(.0f, Remaining - Dt);
            if (Remaining <= 0 || Marks == FVector4f(0, 0, 0, 0))
            {
                Release(Mesh);
                return false;
            }
            const float Amount = FMath::SmoothStep(.0f, FMath::Clamp(Hold * .34f, .01f, 3.5f), Remaining);
            if (Amount < 1)
                Write(Mesh, Marks * Amount);
        }
        return true;
    }

  private:
    static FName Parameter()
    {
        static const FName Name(TEXT("GroveScorchResponse"));
        return Name;
    }

    FVector4f Marks{0, 0, 0, 0};
    float Height = 0, Elapsed = 0, Hold = 0, Remaining = 0;
};
