#pragma once

#include "Materials/MaterialInstanceDynamic.h"

// Allocated only on a real contact with a frozen surface. Reusing its existing MID keeps
// the mark on the right material slots and carries it over to the split coating.
struct FGroveIceMarks
{
    void Strike(const FTransform &Space, const FVector &Point, const FVector &Normal, float Size)
    {
        const FVector Local = Space.InverseTransformPosition(Point);
        const FVector N = Space.InverseTransformVectorNoScale(Normal).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
        // A follow-up strike at the same location propagates the existing fracture.
        for (int32 I = 0; I < Count; ++I)
        {
            const double Distance = Space.TransformVector(Marks[I].Position - Local).Size();
            if (Distance < Size * .2 && Marks[I].Axis.Dot(N) > .62)
            {
                Marks[I].Radius = FMath::Min(Size * 1.47f, Marks[I].Radius * 1.18f);
                Marks[I].Age = FMath::Min(.056f, Marks[I].Age);
                Dirty = true;
                return;
            }
        }
        Marks[Cursor] = {Local, N, Size, 0};
        Cursor = (Cursor+1) % Capacity;
        Count = FMath::Min(Count+1, Capacity);
        Dirty = true;
    }

    void Update(UMaterialInstanceDynamic &Surface, float Dt, int32 &Writes)
    {
        static const FName Sites[] = {TEXT("ImpactSite0"), TEXT("ImpactSite1")};
        static const FName Axes[] = {TEXT("ImpactAxis0"), TEXT("ImpactAxis1")};
        constexpr float Spread = .117f;
        for (int32 I = 0; I < Count; ++I)
        {
            auto &Mark = Marks[I];
            if (Dirty)
            {
                Surface.SetVectorParameterValue(Sites[I], FLinearColor(Mark.Position.X, Mark.Position.Y,
                                                                      Mark.Position.Z, Mark.Radius));
                ++Writes;
            }
            if (Dirty || Mark.Age < Spread)
            {
                Mark.Age = FMath::Min(Spread, Mark.Age + Dt);
                const float Front = .15f + .85f * FMath::SmoothStep(0.f, Spread, Mark.Age);
                Surface.SetVectorParameterValue(Axes[I], FLinearColor(Mark.Axis.X, Mark.Axis.Y, Mark.Axis.Z, Front));
                ++Writes;
            }
        }
        Dirty = false;
    }

    static void Erase(UMaterialInstanceDynamic &Surface, int32 &Writes)
    {
        Surface.SetVectorParameterValue(TEXT("ImpactSite0"), FLinearColor::Transparent);
        Surface.SetVectorParameterValue(TEXT("ImpactSite1"), FLinearColor::Transparent);
        Writes += 2;
    }

  private:
    static constexpr int32 Capacity = 2;
    struct FMark
    {
        FVector Position{}, Axis{};
        float Radius = 0, Age = 0;
    };
    FMark Marks[Capacity];
    int32 Count = 0, Cursor = 0;
    bool Dirty = false;
};
