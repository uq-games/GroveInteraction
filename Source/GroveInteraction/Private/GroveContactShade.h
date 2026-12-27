#pragma once

#include "CoreMinimal.h"

class UDecalComponent;
class UMaterialInstanceDynamic;
class UInteractionComponent;
class UInteractionSubsystem;
struct FGroveClip;

// One ground projection per burst, independent of the number of fragments.
// No per-frame traces, render targets, actors, or writes to the receiving material.
struct FGroveContactShade
{
    static bool Prepare(FGroveClip &Cue, TConstArrayView<FGroveClip> Clips, UDecalComponent &Decal,
                        UMaterialInstanceDynamic &Material);
    static void Animate(FGroveClip &Cue, UDecalComponent &Decal);
    static bool Place(UInteractionComponent &Subject, UInteractionSubsystem &Bus);
    static void Remove(UInteractionComponent &Subject, UInteractionSubsystem &Bus);
    static void Maintain(UInteractionSubsystem &Bus, bool ClearAll = false);
};
