#pragma once

#include "Interaction/Interaction.h"

// A pure decision against a single snapshot. No behavior callbacks, ownership,
// target liveness or event delivery here. The caller handles priority and StopAfterMatch.
namespace GroveRules
{
enum class EReason : uint8
{
    Match, Type, Strength, MissingState, NoAlternative, Forbidden, Context, Comparison, MissingAttribute
};

struct FDecision
{
    EReason Reason;
    FGameplayTag Attribute = {};

    const TCHAR *TraceLabel() const
    {
        switch (Reason)
        {
        case EReason::Type:             return TEXT("type");
        case EReason::Strength:         return TEXT("strength");
        case EReason::MissingState:     return TEXT("missing state");
        case EReason::NoAlternative:    return TEXT("no alternative");
        case EReason::Forbidden:        return TEXT("forbidden");
        case EReason::Context:          return TEXT("context");
        case EReason::Comparison:       return TEXT("comparison");
        case EReason::MissingAttribute: return TEXT("missing attribute");
        default:                        return TEXT("match");
        }
    }
};

inline FDecision Evaluate(const FInteractionRule &Rule, FGameplayTag Input, float Strength,
                          const FGameplayTagContainer &States, const FGameplayTagContainer &Context,
                          const TMap<FGameplayTag, FInteractionAttribute> &Attributes)
{
    if (Rule.Trigger != Input)
        return {EReason::Type};
    if (!Rule.Matches(Input, Strength))
        return {EReason::Strength};
    if (!States.HasAll(Rule.Required))
        return {EReason::MissingState};
    if (!Rule.Any.IsEmpty() && !States.HasAny(Rule.Any))
        return {EReason::NoAlternative};
    if (States.HasAny(Rule.Forbidden))
        return {EReason::Forbidden};
    if (!Context.HasAll(Rule.ContextRequired) ||
        (!Rule.ContextAny.IsEmpty() && !Context.HasAny(Rule.ContextAny)) || Context.HasAny(Rule.ContextForbidden))
        return {EReason::Context};
    for (const auto &Condition : Rule.Conditions)
    {
        const auto *A = Attributes.Find(Condition.Key);
        if (!A)
            return {EReason::MissingAttribute, Condition.Key};
        if (!Condition.Pass(A->Value))
            return {EReason::Comparison, Condition.Key};
    }
    return {EReason::Match};
}
} // namespace GroveRules
