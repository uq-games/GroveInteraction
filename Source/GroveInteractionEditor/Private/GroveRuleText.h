#pragma once

#include "Interaction/InteractionRuleCheck.h"

namespace GrovePluginEditor
{
// Preset inspection and live component previews report the same rejection.
inline FString RuleReason(const GroveRules::FDecision &Result)
{
    using GroveRules::EReason;
    switch (Result.Reason)
    {
    case EReason::Strength: return TEXT("力度不足");
    case EReason::MissingState: return TEXT("缺少状态");
    case EReason::NoAlternative: return TEXT("任一条件未满足");
    case EReason::Forbidden: return TEXT("命中排除状态");
    case EReason::Context: return TEXT("上下文不符");
    case EReason::Comparison: return TEXT("属性不符 · ") + Result.Attribute.ToString();
    case EReason::MissingAttribute: return TEXT("缺少属性 · ") + Result.Attribute.ToString();
    default: return TEXT("未匹配");
    }
}
} // namespace GrovePluginEditor
