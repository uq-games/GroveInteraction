#include "Interaction/Interaction.h"
#include "InteractionInstanceData.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

namespace
{
FInteractionLayer CloneLayer(const FInteractionLayer &Source, UObject *Outer)
{
    auto Result = Source;
    for (auto &Item : Result.Items)
        if (auto *Object = Item.Value.Get())
        {
            // Transaction annotations can outlive more than one reconstruction. Never let
            // their transient package, object flags or object identity leak into the level.
            auto *Copy = NewObject<UInteractionBehavior>(
                Outer, Object->GetClass(), NAME_None,
                Outer == GetTransientPackage() ? RF_Transient : RF_Transactional, Object);
            Item.Value = Copy;
        }
    return Result;
}
} // namespace

FInteractionInstanceData::FInteractionInstanceData(const UInteractionComponent *Source)
    : FActorComponentInstanceData(Source), Snapshot(CloneLayer(Source->Edits, GetTransientPackage()))
{
}
void FInteractionInstanceData::AddReferencedObjects(FReferenceCollector &Collector)
{
    Super::AddReferencedObjects(Collector);
    for (auto &Item : Snapshot.Items)
        Collector.AddReferencedObject(Item.Value);
}
void FInteractionInstanceData::ApplyToComponent(UActorComponent *Component, ECacheApplyPhase Phase)
{
    Super::ApplyToComponent(Component, Phase);
    if (Snapshot.Scope &&
        (Phase == ECacheApplyPhase::PostUserConstructionScript || Phase == ECacheApplyPhase::NonConstructionScript))
        CastChecked<UInteractionComponent>(Component)->Edits = CloneLayer(Snapshot, Component);
}
TStructOnScope<FActorComponentInstanceData> UInteractionComponent::GetComponentInstanceData() const
{
    if (IsEditableWhenInherited() && OwnLayer() && IsCreatedByConstructionScript())
        return MakeStructOnScope<FActorComponentInstanceData, FInteractionInstanceData>(this);
    return Super::GetComponentInstanceData();
}

void FInteractionRule::Migrate()
{
    if (Actions.IsEmpty() && !BehaviorId.IsNone())
    {
        Actions.Add(BehaviorId);
        StopAfterMatch = true;
        BehaviorId = NAME_None;
    }
}

void UInteractionDefinition::PostLoad()
{
    Super::PostLoad();
#if WITH_EDITOR
    for (auto &Behavior : Behaviors)
        if (Behavior && Behavior->GetOuter() == this)
            Behavior->SetFlags(RF_Transactional);
#endif
    for (auto &R : Rules)
        R.Migrate();
}
void UInteractionComponent::PostLoad()
{
    Super::PostLoad();
    for (auto &R : Rules)
        R.Migrate();
    for (auto &R : RuleOverrides)
        R.Migrate();
}

bool FInteractionCondition::Pass(float V) const
{
    switch (Op)
    {
    case EInteractionCompare::AtLeast:
        return V >= Value;
    case EInteractionCompare::Below:
        return V < Value;
    case EInteractionCompare::Above:
        return V > Value;
    case EInteractionCompare::AtMost:
        return V <= Value;
    default:
        return FMath::IsNearlyEqual(V, Value);
    }
}

namespace
{
template <typename T, typename Key> TArray<T> Merge(const TArray<T> &Parent, const TArray<T> &Local, Key Get)
{
    TArray<T> Out = Parent;
    TSet<int32> Replaced;
    for (const auto &V : Local)
    {
        const int32 I = Parent.IndexOfByPredicate([&](const T &Old) { return Get(Old) == Get(V); });
        if (I == INDEX_NONE || Replaced.Contains(I))
            Out.Add(V);
        else
        {
            Out[I] = V;
            Replaced.Add(I);
        }
    }
    return Out;
}

FString ValidateInteractions(const TArray<TObjectPtr<UInteractionBehavior>> &Behaviors,
                             const TArray<FInteractionRule> &Rules, const TArray<FInteractionAttribute> &Attributes)
{
    TSet<FGameplayTag> Keys;
    for (const auto &A : Attributes)
    {
        if (!A.Key.IsValid() || Keys.Contains(A.Key) || !FMath::IsFinite(A.Value) || !FMath::IsFinite(A.Low) ||
            !FMath::IsFinite(A.High) || (A.ClampLow && A.ClampHigh && A.Low > A.High))
            return TEXT("Missing, duplicate or invalid attribute: ") + A.Key.ToString();
        Keys.Add(A.Key);
    }
    TMap<FName, const UInteractionBehavior *> Lookup;
    for (const auto &B : Behaviors)
    {
        if (!IsValid(B) || B->BehaviorId.IsNone())
            return TEXT("Missing behavior or ID");
        if (Lookup.Contains(B->BehaviorId))
            return TEXT("Duplicate ID: ") + B->BehaviorId.ToString();
        if (B->MaxStacks < 1 || B->MaxStacks > 1024 || !FMath::IsFinite(B->Lifetime) || B->Lifetime < 0 ||
            (B->Seconds() <= 0 &&
             (B->IsA<UFreezeBehavior>() || B->IsA<URegenerateBehavior>() || B->IsA<UAreaEffectBehavior>())))
            return TEXT("Invalid time or stack limit: ") + B->BehaviorId.ToString();
        Lookup.Add(B->BehaviorId, B);
    }
    if (Rules.IsEmpty())
        return TEXT("Add a rule");
    TMap<FGameplayTag, float> Legacy;
    int32 Index = 0;
    for (auto R : Rules)
    {
        const auto Prefix = FString::Printf(TEXT("Rule %d: "), ++Index);
        if (!R.Trigger.IsValid() || !FMath::IsFinite(R.MinimumStrength) || R.MinimumStrength < 0)
            return Prefix + TEXT("invalid trigger or strength");
        if (R.Actions.IsEmpty())
        {
            if (auto *Earlier = Legacy.Find(R.Trigger); Earlier && *Earlier <= R.MinimumStrength)
                return Prefix + TEXT("shadowed legacy rule");
            Legacy.Add(R.Trigger, R.MinimumStrength);
            R.Migrate();
        }
        if (R.Actions.IsEmpty())
            return Prefix + TEXT("add at least one action");
        for (const auto &C : R.Conditions)
            if (!C.Key.IsValid() || !FMath::IsFinite(C.Value))
                return Prefix + TEXT("invalid comparison");
        for (auto Name : R.Actions)
        {
            auto *B = Lookup.FindRef(Name);
            if (!B)
                return Prefix + TEXT("unknown ID ") + Name.ToString() + TEXT(" · 请选择现有行为或删除此动作");
            auto Error = B->CheckTrigger(R.Trigger);
            if (!Error.IsEmpty())
                return Prefix + Error;
        }
    }
    for (const auto &Pair : Lookup)
    {
        if (const auto *Douse = Cast<UExtinguishBehavior>(Pair.Value); Douse && !Douse->AreaTarget.IsNone() &&
            !Cast<UAreaEffectBehavior>(Lookup.FindRef(Douse->AreaTarget)))
            return Pair.Key.ToString() + TEXT(" needs an area behavior named ") + Douse->AreaTarget.ToString();
        const FString Error = Pair.Value->CheckTrigger({});
        if (!Error.IsEmpty())
            return Pair.Key.ToString() + TEXT(": ") + Error;
    }
    return {};
}
} // namespace

int32 UInteractionComponent::EditScope() const
{
    if (!IsTemplate())
        return -1;
    int32 Scope = 1;
    for (const UClass *Class = GetTypedOuter<UClass>(); Class; Class = Class->GetSuperClass())
        ++Scope;
    return Scope;
}

const FInteractionLayer *UInteractionComponent::OwnLayer() const
{
    return Edits.Scope && Edits.Scope == EditScope() ? &Edits : nullptr;
}

FInteractionLayer &UInteractionComponent::EditLayer()
{
    if (!OwnLayer())
    {
        Edits = {};
        Edits.Scope = EditScope();
    }
    return Edits;
}

TArray<const FInteractionLayer *> UInteractionComponent::Layers(bool Upstream) const
{
    TArray<const FInteractionLayer *> Out;
    const auto *Node = this;
    while (Node && !Node->HasAnyFlags(RF_ClassDefaultObject))
    {
        if (Node != this || !Upstream)
            if (const auto *Layer = Node->OwnLayer())
                Out.Insert(Layer, 0);
        const auto *Parent = Cast<UInteractionComponent>(Node->GetArchetype());
        if (!Parent || Parent == Node || Parent->HasAnyFlags(RF_ClassDefaultObject))
            break;
        Node = Parent;
    }
    return Out;
}

const TArray<FInteractionRule> &UInteractionComponent::GetRules(bool Upstream) const
{
    const auto Chain = Layers(Upstream);
    for (int32 I = Chain.Num() - 1; I >= 0; --I)
        if (Chain[I]->OwnRules)
            return Chain[I]->Rules;
    return Definition ? (OverrideRules ? RuleOverrides : Definition->Rules) : Rules;
}

TArray<TObjectPtr<UInteractionBehavior>> UInteractionComponent::GetBehaviors(bool Upstream, FString *Warning) const
{
    auto Out = Definition ? Merge(Definition->Behaviors, BehaviorOverrides,
                                  [](const auto &B) { return B ? B->BehaviorId : NAME_None; })
                          : Behaviors;
    for (const auto *Layer : Layers(Upstream))
    {
        // Only distinct layers may shadow each other. Preserve duplicate-ID errors within a layer.
        TSet<FName> AddedHere;
        for (const auto &Patch : Layer->Items)
        {
            const int32 Index = Out.IndexOfByPredicate([&](const auto &B) { return B && B->BehaviorId == Patch.Id; });
            if (Patch.Removed)
            {
                if (Index != INDEX_NONE)
                    Out.RemoveAt(Index);
                continue;
            }
            if (Patch.Added)
            {
                bool Duplicate = false;
                AddedHere.Add(Patch.Id, &Duplicate);
                if (!Duplicate && Definition && Index != INDEX_NONE && Patch.Value && Out[Index] &&
                    Patch.Value->BehaviorId == Patch.Id && Patch.Value->GetClass() == Out[Index]->GetClass())
                {
                    // A local addition owns the whole item. Keep the preset pristine and switching reversible.
                    Out[Index] = Patch.Value;
                    if (Warning)
                        *Warning += Patch.Id.ToString() + TEXT(" 使用本地同名行为，恢复该项可继承上游。 ");
                }
                else
                    Out.Add(Patch.Value);
                continue;
            }
            if (Index == INDEX_NONE || !Patch.Value || !Out[Index] ||
                Out[Index]->GetClass() != Patch.Value->GetClass())
            {
                if (Warning)
                    *Warning += Patch.Id.ToString() + TEXT(" 来源缺失或类型已变，保留覆写但暂不应用。 ");
                continue;
            }
            auto *Merged = DuplicateObject<UInteractionBehavior>(
                Out[Index], GetTransientPackage(),
                MakeUniqueObjectName(GetTransientPackage(), Out[Index]->GetClass()));
            Merged->SetFlags(RF_Transient);
            for (FName Key : Patch.Fields)
            {
                FProperty *P = Merged->GetClass()->FindPropertyByName(Key);
                if (P && P->HasAnyPropertyFlags(CPF_Edit) && !P->HasAnyPropertyFlags(CPF_Transient | CPF_EditConst) &&
                    Key != GET_MEMBER_NAME_CHECKED(UInteractionBehavior, BehaviorId))
                    P->CopyCompleteValue_InContainer(Merged, Patch.Value.Get());
                else if (Warning)
                    *Warning += Patch.Id.ToString() + TEXT(".") + Key.ToString() + TEXT(" 字段不可用。 ");
            }
            Out[Index] = Merged;
        }
    }
    return Out;
}

TArray<FInteractionAttribute> UInteractionComponent::GetAttributes(bool Upstream) const
{
    auto Out = Definition ? Merge(Definition->Attributes, AttributeOverrides, [](const auto &A) { return A.Key; })
                          : Attributes;
    for (const auto *Layer : Layers(Upstream))
        for (const auto &P : Layer->Attributes)
        {
            const int32 Index = Out.IndexOfByPredicate([&](const auto &A) { return A.Key == P.Value.Key; });
            if (P.Removed)
            {
                if (Index != INDEX_NONE)
                    Out.RemoveAt(Index);
            }
            else if (P.Fields.IsEmpty() || Index == INDEX_NONE)
                Out.Add(P.Value);
            else
                for (FName Name : P.Fields)
                    if (FProperty *Field = FInteractionAttribute::StaticStruct()->FindPropertyByName(Name))
                        Field->CopyCompleteValue_InContainer(&Out[Index], &P.Value);
        }
    return Out;
}

FGameplayTagContainer UInteractionComponent::GetInitialTags(bool Upstream) const
{
    FGameplayTagContainer Out;
    if (Definition)
    {
        Out = Definition->InitialTags;
        Out.RemoveTags(RemoveTags);
    }
    Out.AppendTags(InitialTags);
    for (const auto *Layer : Layers(Upstream))
    {
        Out.RemoveTags(Layer->RemoveTags);
        Out.AppendTags(Layer->AddTags);
    }
    return Out;
}

void UInteractionComponent::CopyTo(UInteractionDefinition *D) const
{
    if (!D || D == Definition)
        return;
    D->Attributes = GetAttributes();
    D->InitialTags = GetInitialTags();
    D->Rules = GetRules();
    for (auto &Rule : D->Rules)
        Rule.Migrate();
    D->Behaviors.Reset();
    for (auto &Template : GetBehaviors())
        if (Template)
        {
            auto *Owned =
                DuplicateObject<UInteractionBehavior>(Template, D, MakeUniqueObjectName(D, Template->GetClass()));
            Owned->ClearFlags(RF_Transient | RF_ArchetypeObject | RF_Public | RF_Standalone);
            D->Behaviors.Add(Owned);
        }
}

FString UInteractionDefinition::CheckRules() const
{
    return ValidateInteractions(Behaviors, Rules, Attributes);
}
FString UInteractionComponent::CheckRules() const
{
    return ValidateInteractions(GetBehaviors(), GetRules(), GetAttributes());
}
#if WITH_EDITOR
EDataValidationResult UInteractionDefinition::IsDataValid(FDataValidationContext &Context) const
{
    const auto Base = Super::IsDataValid(Context);
    const FString Error = CheckRules();
    if (!Error.IsEmpty())
        Context.AddError(FText::FromString(Error));
    return Error.IsEmpty() && Base != EDataValidationResult::Invalid ? EDataValidationResult::Valid
                                                                     : EDataValidationResult::Invalid;
}
#endif
