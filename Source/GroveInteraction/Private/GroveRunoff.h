#pragma once

#include "GroveGround.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/DecalComponent.h"
#include "Materials/MaterialInstanceDynamic.h"

// One solution per burst. The runoff and flight tracks read the same world-space
// trajectories. No additional actor, collision primitive, timer or gameplay hit.
struct FGroveRunoff
{
    struct FDrop
    {
        FVector Start, Velocity;
        double Delay, Flight, Radius;
        bool Reached = false;
        FVector Position(double Age, double Gravity) const
        {
            return Start + Velocity * Age - FVector(0,0,.5 * Gravity * Age * Age);
        }
    };
    static constexpr int32 Marks = 6;
    TArray<FDrop> Drops;
    TArray<FTransform> Poses;
    FTransform Patch;
    double Gravity = 980., LastFlight = 0.;
    float Onset = 0.f;
    bool HasFloor = false;

    // Positive root for the descending intersection with an inclined plane.
    double TimeToFloor(const FDrop &D, const FVector &P, const FVector &N) const
    {
        const double Height = FMath::Max(0., (D.Start - P).Dot(N));
        const double Up = D.Velocity.Dot(N);
        const double G = Gravity * N.Z;
        return (Up + FMath::Sqrt(Up * Up + 2. * G * Height)) / G;
    }

    void Launch(UWorld &World, AActor &Owner, const FVector &Hit, const FVector &Normal,
                float Strength, int32 Count, float Lifetime)
    {
        const double Down = -World.GetGravityZ();
        if (FMath::IsFinite(Down) && Down > 1.)
            Gravity = Down;
        const FVector Out = Normal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
        FHitResult Floor;
        const FVector Ray = Hit + Out.GetSafeNormal2D() * 13.;
        HasFloor = GroveGround::Probe(&World, &Owner, Floor, Ray + FVector(0,0,31), Ray - FVector(0,0,1160), .57);
        const FVector Foot = HasFloor ? Floor.ImpactPoint : Hit;
        const FVector Up = HasFloor ? Floor.ImpactNormal : FVector::UpVector;
        FRandomStream Noise(int32(HashCombineFast(32717, GetTypeHash(Hit))));
        FVector U,V;
        Out.FindBestAxisVectors(U,V);
        const double Speed = FMath::Clamp(FMath::Sqrt(FMath::Abs(double(Strength)) / 30.), .73, 1.24);
        const double MaxTime = FMath::Max(.05, double(Lifetime) - .025);
        Drops.Reserve(Count);
        Poses.SetNum(Count);
        FVector Sum = FVector::ZeroVector;
        int32 Hits = 0;
        double First = MaxTime;
        for (int32 I = 0; I < Count; ++I)
        {
            auto &D = Drops.AddDefaulted_GetRef();
            const double Angle = (I * 2.39996323) + Noise.FRandRange(-.24f, .24f);
            const FVector Side = U * FMath::Cos(Angle) + V * FMath::Sin(Angle);
            const double Size = Noise.FRand();
            D.Radius = .44 + .77 * Size + (I < Marks ? .43 : 0.);
            D.Delay = FMath::Min(MaxTime * .23, .11 * FMath::Square(Noise.FRand()));
            D.Start = Hit + Out * (D.Radius + 1.35) + Side * (3. + 14. * Noise.FRand());
            if (HasFloor)
                D.Start += Up * FMath::Max(0., 1. - (D.Start - Foot).Dot(Up));
            const double Eject = Noise.FRandRange(58,176);
            const double Tangent = Noise.FRandRange(49,235) * (1.11 - .32 * Size);
            D.Velocity = (Out * Eject + Side * Tangent + FVector(0,0,Noise.FRandRange(50,159))) * Speed;
            D.Flight = HasFloor ? TimeToFloor(D, Foot, Up) : MaxTime;
            D.Flight = FMath::Max(.024, D.Flight);
            if (HasFloor && I < Marks)
            {
                // Refine only the six visible splash points. The other drops share
                // the local plane. A different platform cannot pull this patch away.
                const FVector Site = D.Position(D.Flight, Gravity);
                FHitResult Refined;
                if (GroveGround::Probe(&World, &Owner, Refined, Site + FVector(0,0,38), Site - FVector(0,0,38), .57) &&
                    Refined.GetComponent() == Floor.GetComponent() && Refined.ImpactNormal.Dot(Up) > .81)
                {
                    const double Updated = TimeToFloor(D, Refined.ImpactPoint, Refined.ImpactNormal);
                    if (Updated > .024 && FMath::Abs(Updated - D.Flight) < .085)
                        D.Flight = Updated;
                }
                if (D.Delay + D.Flight < MaxTime)
                {
                    D.Reached = true;
                    Sum += D.Position(D.Flight, Gravity);
                    ++Hits;
                    First = FMath::Min(First, D.Delay + D.Flight);
                }
            }
            D.Flight = FMath::Min(MaxTime - D.Delay, D.Flight);
            LastFlight = FMath::Max(LastFlight, D.Delay + D.Flight);
        }
        HasFloor &= Hits > 0;
        if (!HasFloor)
            return;
        const FVector Mean = Sum / Hits;
        const FVector Center = FVector::PointPlaneProject(FMath::Lerp(Foot, Mean, .75), Foot, Up);
        const FQuat Axis = FRotationMatrix::MakeFromX(-Up).ToQuat();
        double Extent = 80.;
        for (int32 I = 0; I < FMath::Min(Count, Marks); ++I)
        {
            const auto &D = Drops[I];
            if (!D.Reached)
                continue;
            const auto P = Axis.UnrotateVector(D.Position(D.Flight, Gravity) - Center);
            Extent = FMath::Max(Extent, 1.31 * FMath::Sqrt(P.Y*P.Y + P.Z*P.Z));
        }
        Extent = FMath::Min(Extent, 218.);
        Onset = float(First);
        Patch = FTransform(Axis, Center, FVector(FMath::Clamp(.17*Extent, 16., 33.), Extent, Extent));
    }

    void Bind(UDecalComponent &Decal, UMaterialInstanceDynamic &MID) const
    {
        Decal.SetWorldTransform(Patch);
        Decal.SetSortOrder(1);
        MID.SetScalarParameterValue(TEXT("Onset"), Onset);
        for (int32 I = 0; I < FMath::Min(Drops.Num(), Marks); ++I)
        {
            const auto &D = Drops[I];
            if (!D.Reached)
                continue;
            const FVector P = Patch.InverseTransformPosition(D.Position(D.Flight, Gravity));
            // UE deferred decals expose local Z,Y as the horizontal and vertical UV axes.
            const FLinearColor Data(P.Z, P.Y, D.Flight + D.Delay, 1.f);
            MID.SetVectorParameterValue(FName(*FString::Printf(TEXT("Bead%d"), I)), Data);
        }
    }

    void Animate(UInstancedStaticMeshComponent &Node, double Age, double Scale)
    {
        for (int32 I = 0; I < Drops.Num(); ++I)
        {
            auto &Pose = Poses[I];
            const FDrop &D = Drops[I];
            const double T = FMath::Clamp(Age - D.Delay, 0., D.Flight);
            const FVector P = D.Position(T, Gravity);
            const FVector V = D.Velocity - FVector(0,0,Gravity * T);
            const double Radius = D.Radius * Scale * FMath::SmoothStep(0., .027, T) *
                (1. - FMath::SmoothStep(.89, 1., T / D.Flight));
            // Lengthen along velocity and reduce cross-section to retain volume.
            const double Stretch = FMath::Clamp(1. + V.SizeSquared() / 84000., 1., 4.65);
            const double Width = Radius / FMath::Sqrt(Stretch);
            const auto Dir = V.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
            Pose = FTransform(FQuat::FindBetweenNormals(FVector::UpVector, Dir), P,
                              FVector(Width, Width, Radius * Stretch));
        }
        if (!Node.GetInstanceCount())
            Node.AddInstances(Poses, false, true, false);
        else
            Node.BatchUpdateInstancesTransforms(0, Poses, true, false, true);
    }
};
