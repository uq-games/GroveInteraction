#pragma once

#include "GrovePresetCatalog.h"
#include "GroveRuleText.h"
#include "Styling/AppStyle.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"

namespace GrovePluginEditor
{
// This widget owns a value snapshot. Nothing here starts an action, acquires
// a game world or writes to a data asset. The live component uses the same predicate.
class SGroveRuleProbe final : public SCompoundWidget
{
    using FLine = Catalog::FLine;
    TArray<FLine> Lines;
    TArray<FGameplayTag> Events;
    FGameplayTag Input;
    FGameplayTagContainer Initial, States, Context;
    TMap<FGameplayTag,FInteractionAttribute> Defaults, Attributes;
    float Strength = 0;
    TSharedPtr<SVerticalBox> Controls, Results;
    const FLinearColor Active = FLinearColor(.33f, .89f, .72f);
    const FLinearColor Amber = FLinearColor(1.f,.68f,.25f);

    static TSharedRef<STextBlock> Note(const FString &Text, FLinearColor Tint, int32 Size = 9, bool Bold = false)
    {
        return SNew(STextBlock).Text(FText::FromString(Text)).AutoWrapText(true).ColorAndOpacity(Tint)
            .Font(FCoreStyle::GetDefaultFontStyle(Bold ? "Bold" : "Regular", Size));
    }

    void Evaluate()
    {
        using namespace Catalog;
        using GroveRules::EReason;
        Results->ClearChildren();
        bool Stopped = false;
        TArray<FString> Actions;
        auto Rows = SNew(SVerticalBox);
        int32 Index = 0;
        for (const auto &Line : Lines)
        {
            ++Index;
            const auto &Rule = Line.Rule;
            if (Rule.Trigger != Input)
                continue;
            const auto Result = Stopped ? GroveRules::FDecision{EReason::Type} :
                GroveRules::Evaluate(Rule, Input, Strength, States, Context, Attributes);
            const bool Matched = Result.Reason == EReason::Match;
            const FString Verdict = Stopped ? FString(TEXT("前序已停止")) :
                Matched ? FString(Rule.StopAfterMatch ? TEXT("命中并停止") : TEXT("命中")) : RuleReason(Result);
            auto Cell = SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(.22f).Padding(0,0,6,0)
                  [Note(FString::Printf(TEXT("R%d    %s"), Index,*Verdict), Matched ? Active : Muted,9,true)]
                + SHorizontalBox::Slot().FillWidth(.52f).Padding(0,0,6,0)
                  [Note(Line.Trigger + TEXT("   ·   ") + Line.Condition, Matched ? Paper : Muted)]
                + SHorizontalBox::Slot().FillWidth(.26f)[Note(Line.Result, Matched ? Amber : Muted)];
            Rows->AddSlot().AutoHeight().Padding(0,0,0,2)
            [SNew(SBorder).BorderImage(FAppStyle::GetBrush("WhiteBrush"))
                .BorderBackgroundColor(Matched ? Highlight : Raised).Padding(FMargin(10,9))
                .ToolTipText(FText::FromString(FString::Printf(TEXT("优先级 %d\n%s"),Line.Priority,*Line.Raw)))[Cell]];
            if (Matched)
            {
                Actions.Add(Line.Result);
                Stopped = Line.Stop;
            }
        }
        FString Answer = Actions.IsEmpty() ? TEXT("没有匹配的规则") : FString::Join(Actions,TEXT("   →   "));
        Results->AddSlot().AutoHeight().Padding(0,2,0,10)[Note(TEXT("动作计划    ") + Answer,
            Actions.IsEmpty() ? Amber : Active,12,true)];
        Results->AddSlot().AutoHeight()[Rows];
    }

    TSharedRef<SWidget> TagButton(FGameplayTag Choice, bool IsEvent, bool IsContext = false)
    {
        return SNew(SButton).ContentPadding(FMargin(8,4)).ToolTipText(FText::FromString(Choice.ToString()))
            .ButtonColorAndOpacity_Lambda([this,Choice,IsEvent,IsContext] {
                const bool Chosen = IsEvent ? Choice == Input : (IsContext ? Context : States).HasTagExact(Choice);
                return Chosen ? FLinearColor(.26f,.76f,.57f) : FLinearColor::White;
            })
            .OnClicked_Lambda([this,Choice,IsEvent,IsContext] {
                if (IsEvent)
                    Input = Choice;
                else
                {
                    auto &Group = IsContext ? Context : States;
                    if (Group.HasTagExact(Choice))
                        Group.RemoveTag(Choice);
                    else
                        Group.AddTag(Choice);
                }
                Evaluate();
                return FReply::Handled();
            })
            .Text_Lambda([this,Choice,IsEvent,IsContext] {
                const bool Chosen = IsEvent ? Choice == Input : (IsContext ? Context : States).HasTagExact(Choice);
                return FText::FromString((Chosen ? FString(TEXT("●  ")) : FString()) + Catalog::TagLabel(Choice));
            });
    }

    TSharedRef<SWidget> ValueField(FGameplayTag Attribute = {})
    {
        const bool IsAttribute = Attribute.IsValid();
        return SNew(SBox).WidthOverride(86.f)
            [SNew(SNumericEntryBox<float>).AllowSpin(true).MinValue(IsAttribute ? TOptional<float>() : TOptional<float>(0))
                .Value_Lambda([this,Attribute,IsAttribute]() -> TOptional<float> {
                    if (IsAttribute)
                        return Attributes.FindChecked(Attribute).Value;
                    return Strength;
                })
                .OnValueChanged_Lambda([this,Attribute,IsAttribute](float Value){
                    if (!FMath::IsFinite(Value))
                        return;
                    if (IsAttribute)
                        Attributes.FindChecked(Attribute).Set(Value);
                    else
                        Strength = FMath::Max(0.f,Value);
                    Evaluate();
                })];
    }

    void ResetInput()
    {
        Input = Events.Contains(GroveTags::Impact) ? FGameplayTag(GroveTags::Impact) : Events[0];
        Strength = 0;
        for (const auto &Line : Lines)
            if (Line.Rule.Trigger == Input && Line.Rule.MinimumStrength > 0 &&
                (Strength <= 0 || Strength > Line.Rule.MinimumStrength))
                Strength = Line.Rule.MinimumStrength;
        States = Initial;
        Attributes = Defaults;
        Context.Reset();
        Evaluate();
    }

    void Group(const TCHAR *Name, const TArray<FGameplayTag> &Tags, bool IsEvent, bool IsContext = false)
    {
        if (Tags.IsEmpty())
            return;
        auto Bar = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4,4));
        Bar->AddSlot().VAlign(VAlign_Center)[Note(Name,Catalog::Muted)];
        for (const auto &Choice : Tags)
            Bar->AddSlot()[TagButton(Choice, IsEvent, IsContext)];
        if (IsEvent)
        {
            Bar->AddSlot().VAlign(VAlign_Center)[Note(TEXT("   强度 "),Catalog::Muted)];
            Bar->AddSlot().VAlign(VAlign_Center)[ValueField()];
        }
        Controls->AddSlot().AutoHeight().Padding(0,0,0,7)[Bar];
    }

  public:
    SLATE_BEGIN_ARGS(SGroveRuleProbe) {}
        SLATE_ARGUMENT(TSharedPtr<Catalog::FEntry>, Entry)
        SLATE_EVENT(FSimpleDelegate, OnBack)
    SLATE_END_ARGS()

    void Construct(const FArguments &Args)
    {
        using namespace Catalog;
        const auto &Entry = *Args._Entry;
        Lines = Entry.Rules;
        Initial = Entry.Initial;
        Attributes = Defaults = Entry.Defaults;
        FGameplayTagContainer Possible = Initial, Meta, UsedAttributes;
        for (const auto &Line : Lines)
        {
            const auto &Rule = Line.Rule;
            Events.AddUnique(Rule.Trigger);
            Possible.AppendTags(Rule.Required);
            Possible.AppendTags(Rule.Any);
            Possible.AppendTags(Rule.Forbidden);
            Meta.AppendTags(Rule.ContextRequired);
            Meta.AppendTags(Rule.ContextAny);
            Meta.AppendTags(Rule.ContextForbidden);
            for (const auto &Condition : Rule.Conditions)
                if (Defaults.Contains(Condition.Key))
                    UsedAttributes.AddTag(Condition.Key);
        }
        ChildSlot
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot().VAlign(VAlign_Center)[Note(Entry.Label + TEXT("   /   规则试算"),Paper,13,true)]
                + SHorizontalBox::Slot().AutoWidth().Padding(6,0)
                [SNew(SButton).Text(FText::FromString(TEXT("重置输入"))).OnClicked_Lambda([this]{
                    ResetInput();
                    return FReply::Handled();
                })]
                + SHorizontalBox::Slot().AutoWidth()
                [SNew(SButton).Text(FText::FromString(TEXT("返回预设"))).OnClicked_Lambda([Back=Args._OnBack]{
                    Back.ExecuteIfBound();
                    return FReply::Handled();
                })]
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0,7,0,14)
              [Note(TEXT("选择输入和假定状态，查看一次匹配的结果。试算不触发动作，也不会改写预设。"), Muted)]
            + SVerticalBox::Slot().AutoHeight()[SAssignNew(Controls,SVerticalBox)]
            + SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)[SAssignNew(Results,SVerticalBox)]
        ];
        Group(TEXT("输入   "), Events,true);
        Group(TEXT("状态   "), Possible.GetGameplayTagArray(),false);
        Group(TEXT("上下文 "), Meta.GetGameplayTagArray(),false,true);
        if (!UsedAttributes.IsEmpty())
        {
            auto Bar = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6,4));
            for (const auto &Key : UsedAttributes)
            {
                Bar->AddSlot().VAlign(VAlign_Center)[Note(Key.ToString(),Muted)];
                Bar->AddSlot()[ValueField(Key)];
            }
            Controls->AddSlot().AutoHeight().Padding(0,0,0,7)[Bar];
        }
        ResetInput();
    }
};
} // namespace GrovePluginEditor
