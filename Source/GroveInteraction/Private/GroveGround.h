#pragma once

#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace GroveGround
{
// A landscape or concave terrain mesh can have a simple convex hull enclosing the play space.
// Prefer the triangle surface. A start-overlap has no usable support point, even when Normal.Z is 1.
inline bool Probe(UWorld *World, const AActor *Owner, FHitResult &Hit, FVector Top, FVector Bottom,
                  double MinimumUp)
{
    FCollisionQueryParams Query(SCENE_QUERY_STAT(GroveGround), true, Owner);
    if (!World->LineTraceSingleByChannel(Hit, Top, Bottom, ECC_Visibility, Query))
    {
        // Custom collision primitives and some low-detail proxies only supply a simple shape.
        Query.bTraceComplex = false;
        if (!World->LineTraceSingleByChannel(Hit, Top, Bottom, ECC_Visibility, Query))
            return false;
    }
    return Hit.IsValidBlockingHit() && Hit.Distance > .001f && Hit.ImpactNormal.Z >= MinimumUp;
}
} // namespace GroveGround
