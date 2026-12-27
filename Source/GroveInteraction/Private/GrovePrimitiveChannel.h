#pragma once

#include "Components/StaticMeshComponent.h"
#include "SceneTypes.h"

// Material parameters explicitly reserve four zero-initialised floats. Never overwrite
// another CPD user's values, including during mesh replacement, reset or teardown.
struct FGrovePrimitiveChannel
{
    static int32 Available(const UStaticMeshComponent *Mesh, FName Name)
    {
        if (!Mesh)
            return INDEX_NONE;
        const int32 Start = Mesh->GetCustomPrimitiveDataIndexForVectorParameter(Name);
        if (Start < 0 || Start + 4 > FCustomPrimitiveData::NumCustomPrimitiveDataFloats ||
            Read(*Mesh, Start) != FVector4f(0, 0, 0, 0))
            return INDEX_NONE;
        return Start;
    }

    void Release(UStaticMeshComponent *Mesh) const
    {
        if (Mesh && Last != FVector4f(0, 0, 0, 0) && Read(*Mesh, Slot) == Last)
            Mesh->SetCustomPrimitiveDataVector4f(Slot, FVector4f(0, 0, 0, 0));
    }

  protected:
    int32 Slot = INDEX_NONE;
    FVector4f Last{0, 0, 0, 0};

    bool Owns(UStaticMeshComponent *Mesh, FName Name) const
    {
        if (!Mesh || Read(*Mesh, Slot) != Last)
            return false;
        if (Mesh->GetCustomPrimitiveDataIndexForVectorParameter(Name) != Slot)
        {
            Release(Mesh);
            return false;
        }
        return true;
    }

    void Write(UStaticMeshComponent *Mesh, const FVector4f &Next)
    {
        if (Next != Last)
        {
            Mesh->SetCustomPrimitiveDataVector4f(Slot, Next);
            Last = Next;
        }
    }

  private:
    static FVector4f Read(const UStaticMeshComponent &Mesh, int32 Index)
    {
        const auto &Data = Mesh.GetCustomPrimitiveData().Data;
        FVector4f Result(0, 0, 0, 0);
        for (int32 I = 0; I < 4 && Data.IsValidIndex(Index + I); ++I)
            Result[I] = Data[Index + I];
        return Result;
    }
};
