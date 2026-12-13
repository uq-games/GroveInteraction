#pragma once
#include "ComponentInstanceDataCache.h"
#include "Interaction/Interaction.h"
#include "InteractionInstanceData.generated.h"

// UE reuses the transaction annotation on redo. The standard cache reparents its instanced
// objects into the rebuilt component. Keep an immutable copy outside that component as well.
USTRUCT()
struct FInteractionInstanceData : public FActorComponentInstanceData
{
    GENERATED_BODY()
    FInteractionInstanceData() = default;
    explicit FInteractionInstanceData(const UInteractionComponent *Source);
    virtual bool ContainsData() const override
    {
        return Snapshot.Scope || Super::ContainsData();
    }
    virtual void ApplyToComponent(UActorComponent *Component, ECacheApplyPhase Phase) override;
    virtual void AddReferencedObjects(FReferenceCollector &Collector) override;
    UPROPERTY() FInteractionLayer Snapshot;
};
