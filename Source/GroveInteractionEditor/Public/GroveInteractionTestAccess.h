#pragma once
#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
class UInteractionComponent;
namespace GrovePluginEditor
{
GROVEINTERACTIONEDITOR_API bool EditNumber(UInteractionComponent *Component, const FString &Field,
                                           TOptional<float> Value);
}
#endif
