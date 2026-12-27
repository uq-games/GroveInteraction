#pragma once

#include "AssetRegistry/AssetData.h"
#include "Interaction/Interaction.h"

namespace GrovePluginEditor::Catalog
{
const FLinearColor Surface(.021f, .029f, .029f), Raised(.035f, .049f, .048f);
const FLinearColor Highlight(.063f, .106f, .095f), Paper(.91f, .9f, .8f), Muted(.47f, .56f, .54f);
const FLinearColor Fault(1.f, .38f, .22f);
const FName Thermal(TEXT("/GroveInteraction/Presets/DA_ThermalStone"));

struct FSample
{
    const TCHAR *Preset;
    const TCHAR *Title;
    const TCHAR *Description;
    const TCHAR *Steps[3];
};

// All pictures are examples from the supplied release. Never infer their identity
// from an unqualified asset name, and never build rule text from an example.
inline const FSample Stills[] = {
    {TEXT("ThermalStone"), TEXT("热冲击岩石"), TEXT("冷却、加热后再轻击。比较相同力度在两种状态下的响应。"),
     {TEXT("冰封"), TEXT("热裂"), TEXT("击碎")}},
    {TEXT("FireTree"), TEXT("燃烧与倒伏"), TEXT("点燃冷杉并施加冲击。观察枝火和着地后的传播。"),
     {TEXT("点燃"), TEXT("倾倒"), TEXT("触地")}},
    {TEXT("PowderBarrel"), TEXT("火药桶"), TEXT("点燃引信。木板和铁箍分开飞出，爆炸向邻近物体传递。"),
     {TEXT("引信"), TEXT("爆炸"), TEXT("落地")}},
    {TEXT("FrostStone"), TEXT("冰封岩石"), TEXT("从命中处生长冰层。强度足够的重击会打破已冻结的岩石。"),
     {TEXT("附着"), TEXT("冻结"), TEXT("重击")}},
    {TEXT("HotRock"), TEXT("灼热岩石"), TEXT("从热量输入开始，观察发亮的断口在冲击后分开。"),
     {TEXT("受热"), TEXT("裂开"), TEXT("飞散")}},
    {TEXT("Rock"), TEXT("岩石破碎"), TEXT("对预切岩石施加冲击。观察各碎片的轨迹与落点。"),
     {TEXT("分离"), TEXT("抛射"), TEXT("回落")}},
    {TEXT("DryGrass"), TEXT("易燃物"), TEXT("在木质测试模型上观察受热和浇水时的表面变化。"),
     {TEXT("受热"), TEXT("燃烧"), TEXT("浇水")}},
    {TEXT("FirePatch"), TEXT("地面火区"), TEXT("在地面创建局部火区，由区域行为持续发送热量。"),
     {TEXT("起火"), TEXT("扩散"), TEXT("衰减")}},
    {TEXT("PushTarget"), TEXT("冲击推动"), TEXT("用可模拟物理的木桶观察冲击前后的运动。"),
     {TEXT("静止"), TEXT("推动"), TEXT("滚动")}},
};

inline FString Display(const FString &Key)
{
    static const TMap<FString, FString> Words = {
        {TEXT("Fire"), TEXT("火焰")}, {TEXT("Ice"), TEXT("冰冻")}, {TEXT("Water"), TEXT("浇水")},
        {TEXT("FireImpact"), TEXT("燃烧冲击")}, {TEXT("Heat"), TEXT("传热")}, {TEXT("Landed"), TEXT("着地")},
        {TEXT("Impact"), TEXT("冲击")}, {TEXT("BurnEnded"), TEXT("燃烧结束")}, {TEXT("WaterGround"), TEXT("浇灭地火")},
        {TEXT("ThermalShock"), TEXT("脆化")}, {TEXT("IceTap"), TEXT("凿冰")}, {TEXT("Break"), TEXT("破碎")},
        {TEXT("Burn"), TEXT("点燃")}, {TEXT("Regenerate"), TEXT("重组")}, {TEXT("Freeze"), TEXT("冻结")},
        {TEXT("Thaw"), TEXT("融冰")}, {TEXT("Extinguish"), TEXT("灭火")}, {TEXT("Collapse"), TEXT("倒伏")},
        {TEXT("Explode"), TEXT("爆炸")}, {TEXT("TrunkImpact"), TEXT("树干冲击")}, {TEXT("CrownFire"), TEXT("地火")},
        {TEXT("GroundDouse"), TEXT("灭地火")}, {TEXT("Push"), TEXT("推动")}, {TEXT("Burning"), TEXT("燃烧中")},
        {TEXT("Brittle"), TEXT("脆化")}, {TEXT("Frozen"), TEXT("冻结")}, {TEXT("Broken"), TEXT("已破碎")},
        {TEXT("Falling"), TEXT("倒伏中")}, {TEXT("Fallen"), TEXT("已倒伏")}, {TEXT("Zone"), TEXT("区域生效")}
    };
    const FString *Value = Words.Find(Key);
    return Value ? *Value : Key;
}

inline FString TagLabel(FGameplayTag Tag)
{
    FString Raw = Tag.ToString();
    if (!Raw.RemoveFromStart(TEXT("Grove.Input.")) && !Raw.RemoveFromStart(TEXT("Grove.State.")))
        return Raw;
    return Display(Raw);
}

struct FLine
{
    FInteractionRule Rule;
    FString Trigger, Condition, Result, Raw;
    bool Stop;
    int32 Priority;
};

inline FLine Describe(const FInteractionRule &Rule, bool Stock)
{
    FLine Line;
    Line.Rule = Rule;
    Line.Trigger = TagLabel(Rule.Trigger);
    if (Rule.MinimumStrength > 0)
        Line.Trigger += FString::Printf(TEXT("  ≥ %g"), Rule.MinimumStrength);
    Line.Raw = Rule.Trigger.ToString();
    Line.Priority = Rule.Priority;
    Line.Stop = Rule.StopAfterMatch;
    TArray<FString> Conditions, Actions;
    auto Tags = [&](const TCHAR *Name, const FGameplayTagContainer &Values)
    {
        if (!Values.IsEmpty())
        {
            TArray<FString> Names;
            for (const auto &Tag : Values)
                Names.Add(TagLabel(Tag));
            Conditions.Add(FString(Name) + FString::Join(Names, TEXT("、")));
            Line.Raw += TEXT("\n") + FString(Name) + Values.ToStringSimple();
        }
    };
    Tags(TEXT("需要 "), Rule.Required);
    Tags(TEXT("任一 "), Rule.Any);
    Tags(TEXT("排除 "), Rule.Forbidden);
    Tags(TEXT("上下文需要 "), Rule.ContextRequired);
    Tags(TEXT("上下文任一 "), Rule.ContextAny);
    Tags(TEXT("上下文排除 "), Rule.ContextForbidden);
    for (const auto &Compare : Rule.Conditions)
    {
        const TCHAR *Sign = TEXT("≈");
        switch (Compare.Op)
        {
        case EInteractionCompare::Above: Sign = TEXT(">"); break;
        case EInteractionCompare::Below: Sign = TEXT("<"); break;
        case EInteractionCompare::AtLeast: Sign = TEXT("≥"); break;
        case EInteractionCompare::AtMost: Sign = TEXT("≤"); break;
        default: break;
        }
        Conditions.Add(FString::Printf(TEXT("%s %s %g"), *Compare.Key.ToString(), Sign, Compare.Value));
    }
    auto Action = [&](FName Id)
    {
        const FString Name = Id.ToString();
        Actions.Add(Stock ? Display(Name) : Name);
        Line.Raw += TEXT("\n→ ") + Name;
    };
    for (FName Id : Rule.Actions)
        Action(Id);
    if (Actions.IsEmpty() && !Rule.BehaviorId.IsNone())
        Action(Rule.BehaviorId);
    Line.Condition = Conditions.IsEmpty() ? TEXT("不限") : FString::Join(Conditions, TEXT("  ·  "));
    Line.Result = Actions.IsEmpty() ? TEXT("未绑定") : FString::Join(Actions, TEXT("  +  "));
    return Line;
}

struct FEntry
{
    FAssetData Asset;
    FString Name, Label, SearchKey, Error;
    const FSample *Sample = nullptr;
    int32 Order = UE_ARRAY_COUNT(Stills), Behaviors = 0;
    bool Checked = false;
    uint32 Revision = 0;
    TArray<FLine> Rules;
    FGameplayTagContainer Initial;
    TMap<FGameplayTag,FInteractionAttribute> Defaults;

    explicit FEntry(const FAssetData &Source) : Asset(Source)
    {
        Name = Label = Asset.AssetName.ToString();
        for (int32 I = 0; I < UE_ARRAY_COUNT(Stills); ++I)
        {
            if (Asset.PackageName == FName(*FString::Printf(TEXT("/GroveInteraction/Presets/DA_%s"), Stills[I].Preset)))
            {
                Order = I;
                Sample = Stills + I;
                Label = Sample->Title;
                break;
            }
        }
        if (Asset.PackageName == TEXT("/GroveInteraction/Tree/DA_AutoTree"))
            Label = TEXT("自动倒树 · 旧版");
        SearchKey = Label + TEXT(" ") + Asset.GetObjectPathString();
    }

    void Inspect()
    {
        ++Revision;
        Checked = true;
        Rules.Reset();
        Initial.Reset();
        Defaults.Reset();
        Behaviors = 0;
        SearchKey = Label + TEXT(" ") + Asset.GetObjectPathString();
        if (const auto *Definition = Cast<UInteractionDefinition>(Asset.GetAsset()))
        {
            Error = Definition->CheckRules();
            Behaviors = Definition->Behaviors.Num();
            Initial = Definition->InitialTags;
            for (auto A : Definition->Attributes)
            {
                A.Set(A.Value);
                Defaults.Add(A.Key, A);
            }
            for (auto Rule : Definition->Rules)
            {
                Rule.Migrate();
                const auto &Line = Rules.Add_GetRef(Describe(Rule, Sample != nullptr));
                SearchKey += TEXT(" ") + Line.Raw + TEXT(" ") + Line.Trigger + TEXT(" ") +
                             Line.Result + TEXT(" ") + Line.Condition;
            }
            Rules.StableSort([](const FLine &A, const FLine &B){return A.Priority > B.Priority;});
        }
        else
            Error = TEXT("无法读取预设，请检查路径和依赖。");
    }
};
} // namespace GrovePluginEditor::Catalog
