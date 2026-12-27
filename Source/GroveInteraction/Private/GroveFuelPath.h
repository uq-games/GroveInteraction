#pragma once

#include "Containers/StaticArray.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Interaction/PresentationPlayer.h"

// Optional fuel on a real limb. All control points are copied once in the
// source mesh's local space. There are no per-frame lookups or world traces.
struct FGroveFuelPath
{
    FVector Root{}, Bend{}, End{};
    FVector Flex{};
    float From = 0.f, To = 1.f, Travel = .75f, Spent = 2.f;
    bool HasLimb = false;

    FVector Point(float T) const
    {
        return FMath::Lerp(Root, End, T) + Bend * (4.f * T * (1.f - T));
    }

    static float Weight(const FVector &P, const FBox &Bounds)
    {
        const FVector Size = Bounds.GetSize().ComponentMax(FVector(1.));
        const float H = FMath::Clamp(float((P.Z - Bounds.Min.Z) / Size.Z), 0.f, 1.f);
        const float R = 2.f * float(((P - Bounds.GetCenter()) / Size).Size2D());
        const float Tip = FMath::SmoothStep(.07f, .84f, R + .21f * H * H);
        return (.23f + .77f * Tip) * FMath::SmoothStep(.025f, .24f, H) *
               (.18f + .82f * H) * (.78f + .22f * Tip);
    }

    // A lone tip is a valid stationary source. A missing middle uses the
    // straight segment. A bad position never gets clamped onto a random limb.
    void Resolve(const FBox &Bounds, const FVector &Tip, const FVector *Bud, const FVector *Fork)
    {
        Root = End = Tip;
        Bend = FVector::ZeroVector;
        HasLimb = Bud && !Bud->ContainsNaN() && Bounds.IsInsideOrOn(*Bud) && !Tip.Equals(*Bud, .5);
        if (HasLimb)
        {
            Root = *Bud;
            const FVector Axis = End - Root;
            if (Fork && !Fork->ContainsNaN() && Bounds.IsInsideOrOn(*Fork))
            {
                const FVector Offset = *Fork - .5 * (End + Root);
                // Keep the quadratic inside the mesh box. Also require a
                // forward tangent at both ends to prevent a hook or loop.
                if (FMath::Abs(Offset.Dot(Axis)) < .24 * Axis.SizeSquared() &&
                    Offset.Size() <= Axis.Size() * .42 && Bounds.IsInsideOrOn(*Fork + Offset))
                    Bend = Offset;
            }
        }
        Flex = FVector(Weight(Root, Bounds), Weight(Point(.5f), Bounds), Weight(End, Bounds));
    }

    // Capture the direction of ignition. A direct strike on an outer twig can
    // travel inward. A trunk fire spreads up first, then travels outwards.
    void Ignite(FGroveClip &Clip, const FBox &Bounds, const FTransform &Space)
    {
        const FVector Size = Bounds.GetSize().ComponentMax(FVector(1.));
        const FVector Hit = Space.InverseTransformPosition(Clip.Input.Hit);
        const bool Valid = Clip.Input.HasContact && !Hit.ContainsNaN() && Bounds.ExpandBy(2.).IsInsideOrOn(Hit);
        const float Origin = Valid ? FMath::Clamp(float((Hit.Z - Bounds.Min.Z) / Size.Z), 0.f, 1.f) : .24f;
        const float Elevation = float((Root.Z - Bounds.Min.Z) / Size.Z) - Origin;
        const float Lateral = float(((Root - (Valid ? Hit : Bounds.GetCenter())) / Size).Size2D());
        float Lag = FMath::Abs(Elevation) * (Elevation < 0 ? 2.38f : 1.59f) +
                    .51f * Lateral + .078f + .122f * float(Clip.Scatter.Z);
        if (Valid && HasLimb)
        {
            float Closest = 0;
            double Gap = TNumericLimits<double>::Max();
            for (int32 K = 0; K <= 12; ++K)
            {
                const double D2 = Space.TransformVector(Point(K / 12.f) - Hit).SizeSquared();
                if (D2 < Gap)
                {
                    Gap = D2;
                    Closest = K / 12.f;
                }
            }
            if (Gap < FMath::Square(17.) && Closest > .15f)
            {
                From = Closest;
                To = Closest >= .57f ? 0.f : 1.f;
                Lag = .041f;
            }
        }
        const float Distance = float(Space.TransformVector(Point(To) - Point(From)).Size());
        Travel = FMath::Clamp(.31f + Distance / (91.f + 23.f * float(Clip.Scatter.X)), .31f, 1.52f);
        Spent = Travel + .87f + .64f * float(Clip.Scatter.Z) + .51f * FMath::Abs(float(Clip.Scatter.Y));
        const float Delay = FMath::Min3(1.95f, Clip.Duration * .51f, Lag);
        Clip.Age -= Delay;
        Clip.Duration = FMath::Max(.01f, Clip.Duration - Delay);
        Clip.LocalContact = Point(From);
        Clip.ContactBound = true;
        Clip.Arrival = float((End.Z - Bounds.Min.Z) / Size.Z);
    }

    // Update the true source, independently of free embers already in flight.
    float Sample(FGroveClip &Clip, float Time, float &Scale) const
    {
        const float Growth = FMath::SmoothStep(0.f, Travel, Time);
        const float Phase = 6.2f * float(Clip.Scatter.Y);
        const float Breath = FMath::Sin(Time * (4.7f + 1.4f * float(Clip.Scatter.X)) + Phase);
        const float Flutter = FMath::Sin(11.7f * Time + 6.4f * float(Clip.Scatter.Z));
        const float Progress = Growth * (.89f + .075f * Breath + .035f * Flutter);
        const float T = FMath::Lerp(From, To, FMath::Clamp(Progress, 0.f, 1.f));
        Clip.LocalContact = Point(T);
        const float Rise = FMath::SmoothStep(0.f, .22f + .18f * float(Clip.Scatter.Z), Time);
        const float Fall = 1.f - FMath::SmoothStep(Spent - .70f, Spent, Time);
        Scale *= (.22f + .78f * Rise) * (.29f + .71f * Fall) *
                 (.79f + .34f * float(Clip.Scatter.Z) + .22f * Breath + .11f * Flutter);
        return FMath::Clamp(float(FMath::Lerp(Flex.X, Flex.Z, T) +
               4. * T * (1. - T) * (Flex.Y - .5 * (Flex.X + Flex.Z))), 0.f, 1.f);
    }
};

struct FGroveFuelSites
{
    TArray<int32, TInlineAllocator<12>> Indices;
    TArray<FVector, TInlineAllocator<12>> Tips;

    struct FSocketNames
    {
        FName Tip, Bud, Fork;
    };

    static const FSocketNames &Names(int32 Index)
    {
        // Intern the fixed vocabulary once. Ordinary trees without any of
        // these sockets never allocate route data.
        static const auto Keys = [] {
            TStaticArray<FSocketNames, 12> List;
            for (int32 I = 0; I < 12; ++I)
                List[I] = {FName(*FString::Printf(TEXT("GroveFuel%02d"), I+1)),
                           FName(*FString::Printf(TEXT("GroveBud%02d"), I+1)),
                           FName(*FString::Printf(TEXT("GroveFork%02d"), I+1))};
            return List;
        }();
        return Keys[Index];
    }

    void Gather(const UStaticMesh &Model)
    {
        const FBox Bounds = Model.GetBoundingBox();
        for (int32 Index = 0; Index < 12; ++Index)
            if (const auto *Site = Model.FindSocket(Names(Index).Tip))
            {
                const FVector Tip = Site->RelativeLocation;
                if (!Tip.ContainsNaN() && Bounds.IsInsideOrOn(Tip) &&
                    !Tips.ContainsByPredicate([Tip](FVector P) { return Tip.Equals(P, .2); }))
                {
                    Indices.Add(Index);
                    Tips.Add(Tip);
                }
            }
    }

    void Start(FGroveClip &Clip, const UStaticMesh &Model, const FTransform &Space, int32 Site) const
    {
        const auto *Bud = Model.FindSocket(Names(Indices[Site]).Bud);
        const auto *Fork = Model.FindSocket(Names(Indices[Site]).Fork);
        const FBox Bounds = Model.GetBoundingBox();
        const FVector Base = Bud ? FVector(Bud->RelativeLocation) : FVector::ZeroVector;
        const FVector Middle = Fork ? FVector(Fork->RelativeLocation) : FVector::ZeroVector;
        Clip.Track.Socket = Names(Indices[Site]).Tip;
        Clip.Fuel = MakeShared<FGroveFuelPath>();
        Clip.Fuel->Resolve(Bounds, Tips[Site], Bud ? &Base : nullptr, Fork ? &Middle : nullptr);
        Clip.Fuel->Ignite(Clip, Bounds, Space);
    }
};
