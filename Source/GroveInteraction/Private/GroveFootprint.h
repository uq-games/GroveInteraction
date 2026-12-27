#pragma once

#include "CoreMinimal.h"
#include "Containers/StaticArray.h"

// A convex footprint in a fixed basis. Each interval is relative to the fragment's
// mass centre. Storage is local to a break and never retained by sleeping pieces.
struct FGroveFootprint
{
    static constexpr int32 Count = 12;
    FVector2D Bounds[Count];
    double Radius = 0;

    static FVector Axis(int32 I)
    {
        // 15 degree increments over half a circle. Each axis tests both directions.
        static const auto Normals = [] {
            TStaticArray<FVector, Count> Result;
            for (int32 J = 0; J < Count; ++J)
            {
                const double Angle = UE_DOUBLE_PI * J / Count;
                Result[J] = FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.);
            }
            return Result;
        }();
        return Normals[I];
    }

    void Project(TConstArrayView<FVector> Supports, const FVector &Pivot, const FVector &Scale, const FQuat &Rotation,
                 double FallbackRadius)
    {
        Radius = 0;
        if (Supports.Num() < 4)
        {
            Radius = FallbackRadius;
            for (auto &Interval : Bounds)
                Interval = FVector2D(-Radius, Radius);
            return;
        }
        for (auto &Interval : Bounds)
            Interval = FVector2D::ZeroVector;
        for (const FVector &Vertex : Supports)
        {
            const FVector Corner = Rotation.RotateVector((Vertex - Pivot) * Scale);
            Radius = FMath::Max(Radius, Corner.SizeSquared2D());
            for (int32 I = 0; I < Count; ++I)
            {
                const double Dot = Corner.Dot(Axis(I));
                Bounds[I].X = FMath::Min(Bounds[I].X, Dot);
                Bounds[I].Y = FMath::Max(Bounds[I].Y, Dot);
            }
        }
        Radius = FMath::Sqrt(Radius);
    }

    // Return the least correction along the sampled separating axes. Lack of
    // separation is conservative, fine details may fit more tightly than this proxy.
    FVector Separate(const FGroveFootprint &B, const FVector &Delta, double Skin) const
    {
        if (Delta.SizeSquared2D() >= FMath::Square(Radius + B.Radius + Skin))
            return FVector::ZeroVector;
        double Best = TNumericLimits<double>::Max();
        FVector Correction = FVector::ZeroVector;
        for (int32 I = 0; I < Count; ++I)
        {
            const FVector N = Axis(I);
            const double D = Delta.Dot(N);
            const double Left = Bounds[I].Y + D - B.Bounds[I].X + Skin;
            const double Right = B.Bounds[I].Y - Bounds[I].X - D + Skin;
            if (Left <= .045 || Right <= .045)
                return FVector::ZeroVector;
            const double Gap = FMath::Min(Left, Right);
            if (Gap < Best)
            {
                Best = Gap;
                Correction = N * (Left < Right ? -Gap : Gap);
            }
        }
        return Correction;
    }

    // Starting in an overlap, how far does the centre have to slide in this
    // direction to clear at least one slab? Return zero for disjoint hulls.
    double ExitDistance(const FGroveFootprint &B, const FVector &Delta, const FVector &Direction, double Skin) const
    {
        if (Delta.SizeSquared2D() >= FMath::Square(Radius + B.Radius + Skin))
            return 0.;
        double Exit = TNumericLimits<double>::Max();
        for (int32 I = 0; I < Count; ++I)
        {
            const FVector N = Axis(I);
            const double D = Delta.Dot(N);
            const double Left = Bounds[I].Y + D - B.Bounds[I].X + Skin;
            const double Right = B.Bounds[I].Y - Bounds[I].X - D + Skin;
            if (Left <= .045 || Right <= .045)
                return 0.;
            const double Rate = Direction.Dot(N);
            if (Rate > 1.e-7)
                Exit = FMath::Min(Exit, Right / Rate);
            else if (Rate < -1.e-7)
                Exit = FMath::Min(Exit, -Left / Rate);
        }
        return Exit;
    }
};

// Local snapshot, discarded when Plan returns. Earlier trajectories remain immutable.
struct FGroveObstacle
{
    FGroveFootprint Hull;
    FVector Center{};
};
