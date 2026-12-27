#pragma once

#include "Components/InstancedStaticMeshComponent.h"

// One component per opted-in track, not per crystal. Surviving instances keep their
// indices for the duration of the effect. The player retains the component in Owned.
struct FGroveInstanceGroup
{
    TWeakObjectPtr<UInstancedStaticMeshComponent> Node;

    int32 Join(UInstancedStaticMeshComponent *Part)
    {
        Node = Part;
        ++Live;
        return Poses.Add(FTransform::Identity);
    }

    bool Write(int32 Slot, const FTransform &Pose)
    {
        if (!Poses.IsValidIndex(Slot))
            return false;
        if (Poses[Slot].Equals(Pose) && Node.IsValid() && Node->GetInstanceCount() == Poses.Num())
            return false;
        Poses[Slot] = Pose;
        if (Queued)
            return false;
        Queued = true;
        return true;
    }

    bool Leave(int32 Slot)
    {
        if (!Poses.IsValidIndex(Slot) || --Live > 0)
            return false;
        Poses.Reset();
        Node.Reset();
        return true;
    }

    void Flush()
    {
        Queued = false;
        auto *Part = Node.Get();
        if (!Part || Poses.IsEmpty())
            return;
        if (Part->GetInstanceCount() != Poses.Num())
        {
            // All copies in a group start together. Only successful surface traces join.
            if (Part->GetInstanceCount())
                Part->ClearInstances();
            Part->AddInstances(Poses, false, true, false);
        }
        else
        {
            // UE's instance manager tracks the dirty transforms. Avoid recreating a scene
            // proxy for every growing crystal or every frame of a debris trajectory.
            Part->BatchUpdateInstancesTransforms(0, Poses, true, false, true);
        }
    }

  private:
    TArray<FTransform> Poses;
    int32 Live = 0;
    bool Queued = false;
};
