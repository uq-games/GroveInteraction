#include "InteractionPreview.h"
#include "GroveRuleText.h"
#include "GroveFractureTools.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "Interaction/InteractionGeometry.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "BlueprintEditor.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "NiagaraSystem.h"
#include "GroveInteractionTestAccess.h"
#include "InteractionPanels.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/World.h"
#include "IDetailCustomization.h"
#include "IDetailGroup.h"
#include "IDetailPropertyRow.h"
#include "IDetailsView.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "PropertyCustomizationHelpers.h"
#include "IPropertyUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"

namespace GrovePluginEditor
{
namespace
{
using FSession = TSharedPtr<FPreview>;
using FUtilities = TWeakPtr<IPropertyUtilities>;
FText Label(const FString &S)
{
    return FText::FromString(S);
}
TSharedRef<SButton> Action(FString Text, TFunction<void()> Fn, FString Tip = {})
{
    return SNew(SButton)
        .Text(Label(Text))
        .ToolTipText(Label(Tip))
        .ContentPadding(FMargin(6, 3))
        .OnClicked_Lambda([Fn] {
            Fn();
            return FReply::Handled();
        });
}
FString Title(const UInteractionBehavior *B)
{
    if (B->IsA<UBurnBehavior>())
        return TEXT("燃烧");
    if (B->IsA<UCollapseBehavior>())
        return TEXT("倒塌");
    if (B->IsA<UImpactBehavior>())
        return TEXT("冲击");
    if (B->IsA<UAreaEffectBehavior>())
        return TEXT("持续区域");
    if (B->IsA<UExplodeBehavior>())
        return TEXT("爆炸");
    if (B->IsA<UBreakBehavior>())
        return TEXT("破坏");
    if (B->IsA<UFreezeBehavior>())
        return TEXT("冰冻");
    if (B->IsA<UExtinguishBehavior>())
        return TEXT("解除效果");
    if (B->IsA<URegenerateBehavior>())
        return TEXT("再生");
    if (B->IsA<UPushBehavior>())
        return TEXT("推动");
    return B->GetClass()->GetDisplayNameText().ToString();
}
FString Summary(const UInteractionBehavior *B)
{
    if (!B)
        return {};
    if (auto *Fall = Cast<UCollapseBehavior>(B))
        return Fall->AutoLength ? FString::Printf(TEXT("自动 · %.2g s"), Fall->Lifetime)
                                : FString::Printf(TEXT("%.0f cm  ·  %.2g s"), Fall->Length, Fall->Lifetime);
    if (auto *Area = Cast<UAreaEffectBehavior>(B))
        return FString::Printf(TEXT("R %.0f cm  ·  %.2g s"), Area->Radius, Area->Lifetime);
    if (auto *Impact = Cast<UImpactBehavior>(B))
        return Impact->FeedbackOnly ? TEXT("仅命中反馈") : FString::Printf(TEXT("半宽 %.0f cm"), Impact->Radius);
    return B->Seconds() > 0 ? FString::Printf(TEXT("%.2g s"), B->Seconds()) : FString();
}
void Redraw(FUtilities Utilities)
{
    if (auto Tools = Utilities.Pin())
        Tools->RequestForceRefresh();
}
void Edit(FSession Session, FUtilities Utilities,
          TFunction<void(UInteractionComponent *, FInteractionLayer &)> Change, bool Rebuild = true,
          EPropertyChangeType::Type Kind = EPropertyChangeType::ValueSet)
{
    auto *C = Session->Source.Get();
    if (!C || GIsTransacting || C->HasAnyFlags(RF_ClassDefaultObject))
        return;
    const bool Interactive = (Kind & EPropertyChangeType::Interactive) != 0;
    FScopedTransaction Tx(Label(TEXT("编辑交互配置")), !GEditor->IsTransactionActive() && !Interactive);
    C->SetFlags(RF_Transactional);
    C->Modify();
    Change(C, C->EditLayer());
    if (C->IsTemplate() && !Interactive)
        if (auto *BP =
                C->GetTypedOuter<UClass>() ? Cast<UBlueprint>(C->GetTypedOuter<UClass>()->ClassGeneratedBy) : nullptr)
            FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
    C->MarkPackageDirty();
    // All native handles belong to the isolated edit copy. Notify observers of the real layer
    // without recursively rebuilding a construction script in the middle of a slider gesture.
    FPropertyChangedEvent Event(
        FindFProperty<FProperty>(C->GetClass(), GET_MEMBER_NAME_CHECKED(UInteractionComponent, Edits)), Kind);
    FCoreUObjectDelegates::OnObjectPropertyChanged.Broadcast(C, Event);
    if (Rebuild)
        Redraw(Utilities);
    else
        Session->Changed();
}
UInteractionBehavior *StoreBehavior(UInteractionComponent *C, UInteractionBehavior *Source)
{
    auto *B = DuplicateObject<UInteractionBehavior>(Source, C, MakeUniqueObjectName(C, Source->GetClass()));
    B->ClearFlags(RF_Transient | RF_ArchetypeObject | RF_Public | RF_Standalone);
    B->SetFlags(RF_Transactional);
    if (C->IsTemplate())
        B->SetFlags(RF_ArchetypeObject | RF_Public);
    return B;
}
void AddBehavior(FSession Session, FUtilities Tools, const UClass *Type, UInteractionBehavior *Original = nullptr)
{
    if (!Type || !Type->IsChildOf(UInteractionBehavior::StaticClass()) || Type->HasAnyClassFlags(CLASS_Abstract))
        return;
    Edit(Session, Tools, [=](auto *C, auto &Layer) {
        auto *B = Original
                      ? StoreBehavior(C, Original)
                      : NewObject<UInteractionBehavior>(C, const_cast<UClass *>(Type), NAME_None, RF_Transactional);
        if (C->IsTemplate())
            B->SetFlags(RF_ArchetypeObject | RF_Public);
        if (!Original)
        {
            if (auto *F = Cast<UCollapseBehavior>(B))
            {
                F->AutoLength = true;
                F->Lifetime = 1.2f;
            }
            if (auto *Fire = Cast<UBurnBehavior>(B))
            {

                Fire->Duration = 7;
            }
        }
        FString Base = B->BehaviorId.IsNone() ? Type->GetName() : B->BehaviorId.ToString();
        Base.RemoveFromEnd(TEXT("_C"));
        FName NewId(*Base);
        for (int32 N = 2; Session->Find(NewId) || Layer.Find(NewId); ++N)
            NewId = FName(*FString::Printf(TEXT("%s_%d"), *Base, N));
        B->BehaviorId = NewId;
        auto &Patch = Layer.Items.AddDefaulted_GetRef();
        Patch.Id = NewId;
        Patch.Value = B;
        Patch.Added = true;
    });
}
void ResetItem(FSession Session, FUtilities Tools, FName Id, FName Key = NAME_None)
{
    Edit(Session, Tools, [=](auto *C, auto &Layer) {
        Layer.Items.RemoveAll([=](FInteractionPatch &P) {
            if (P.Id != Id)
                return false;
            if (Key.IsNone())
                return true;
            P.Fields.Remove(Key);
            return !P.Added && P.Fields.IsEmpty();
        });
    });
}
void WriteField(FSession Session, FUtilities Tools, FName Id, FName Key, EPropertyChangeType::Type Kind)
{
    auto *B = Session->Find(Id);
    if (!B)
        return;
    Edit(
        Session, Tools,
        [=](UInteractionComponent *C, FInteractionLayer &Layer) {
            auto *Patch = Layer.Items.FindByPredicate([Id](const auto &P) { return P.Id == Id; });
            if (!Patch)
            {
                Patch = &Layer.Items.AddDefaulted_GetRef();
                Patch->Id = Id;
                Patch->Value = StoreBehavior(C, B);
            }
            if (!Patch->Value)
                Patch->Value = StoreBehavior(C, B);
            if (Patch->Value->GetClass() != B->GetClass())
                return;
            // Constructed components are recreated from the owning actor's transaction annotation.
            // A second transaction record for the old inline object would target the discarded instance.
            if (!C->IsCreatedByConstructionScript() || C->IsTemplate())
                Patch->Value->Modify();
            if (auto *P = B->GetClass()->FindPropertyByName(Key))
                P->CopyCompleteValue_InContainer(Patch->Value.Get(), B);
            if (!Patch->Added)
                Patch->Fields.AddUnique(Key);
        },
        false, Kind);
    if(Session->PreviewPlayer.IsValid()){
       auto Was=Session->VisualIds;
       float Progress=Session->Fraction;
       Session->PreviewPlan(Was);
       if(Session->PreviewPlayer.IsValid())Session->Scrub(Progress);
    }
}
void WriteAttributes(FSession Session, FUtilities Tools, EPropertyChangeType::Type Kind)
{
    Edit(
        Session, Tools,
        [=](auto *C, auto &Layer) {
            const auto Base = C->GetAttributes(true);
            Layer.Attributes.Reset();
            for (const auto &A : Session->View->Attributes)
            {
                auto *Parent = Base.FindByPredicate([&](const auto &Old) { return A.Key == Old.Key; });
                FInteractionAttributePatch Diff;
                Diff.Value = A;
                if (Parent)
                    for (TFieldIterator<FProperty> It(FInteractionAttribute::StaticStruct()); It; ++It)
                        if (!It->Identical_InContainer(&A, Parent))
                            Diff.Fields.Add(It->GetFName());
                if (!Parent || Diff.Fields.Num())
                    Layer.Attributes.Add(Diff);
            }
            for (auto &Old : Base)
                if (!Session->View->Attributes.ContainsByPredicate([&](const auto &A) { return A.Key == Old.Key; }))
                {
                    auto &Diff = Layer.Attributes.AddDefaulted_GetRef();
                    Diff.Value = Old;
                    Diff.Removed = true;
                }
        },
        false, Kind);
}
void WriteRules(FSession Session, FUtilities Tools, EPropertyChangeType::Type Kind)
{
    Edit(
        Session, Tools,
        [=](auto *, auto &Layer) {
            Layer.OwnRules = true;
            Layer.Rules = Session->View->Rules;
        },
        false, Kind);
}
void Bind(const TSharedPtr<IPropertyHandle> &Handle, TFunction<void(EPropertyChangeType::Type)> OnWrite)
{
    if (!Handle)
        return;
    auto Fn = TDelegate<void(const FPropertyChangedEvent &)>::CreateLambda(
        [OnWrite](const FPropertyChangedEvent &E) { OnWrite(E.ChangeType); });
    Handle->SetOnPropertyValueChangedWithData(Fn);
    Handle->SetOnChildPropertyValueChangedWithData(Fn);
}
const FInteractionPatch *Local(FSession Session, FName Id)
{
    auto *C = Session->Source.Get();
    return C && C->OwnLayer() ? C->OwnLayer()->Find(Id) : nullptr;
}
bool CanApplyPreset(FSession S,const UInteractionDefinition* Preset);
#include "PresentationRows.inl"
void BehaviorRow(IDetailCategoryBuilder &Category, FSession S, FUtilities Tools, UInteractionBehavior *B, int32 Index)
{
    const FName Id = B->BehaviorId;
    const auto *C = S->Source.Get();
    const auto *Patch = Local(S, Id);
    const bool New = Patch && Patch->Added;
    const auto Parents = C->GetBehaviors(true);
    const auto *Upstream =
        Parents.FindByPredicate([Id](const auto &Parent) { return Parent && Parent->BehaviorId == Id; });
    const auto *Parent = Upstream ? Upstream->Get() : nullptr;
    const bool Legacy = C->Definition && C->BehaviorOverrides.ContainsByPredicate(
                                             [Id](const auto &Old) { return Old && Old->BehaviorId == Id; });
    const bool FromBP = C->Layers(true).ContainsByPredicate([Id](const auto *L) { return L->Find(Id) != nullptr; });
    const FString Source = New             ? TEXT("本层新增")
                           : Legacy        ? TEXT("旧整项覆写")
                           : FromBP        ? TEXT("蓝图")
                           : C->Definition ? TEXT("预设")
                                           : TEXT("本地");
    const FName GroupName(*FString::Printf(TEXT("Grove_%s_%d"), *Id.ToString(), Index));
    auto &Group = Category.AddGroup(GroupName, Label(Id.ToString()), false);
    auto Header = SNew(SHorizontalBox);
    Header->AddSlot().FillWidth(1).VAlign(
        VAlign_Center)[SNew(STextBlock).AutoWrapText(true).Text_Lambda([S, Id, Source] {
        auto *Item = S->Find(Id);
        if (!Item)
            return FText::GetEmpty();
        const auto *P = Local(S, Id);
        return Label(Title(Item) + TEXT("  ") + Id.ToString() + TEXT("    ") + Summary(Item) + TEXT("    ") +
                     (P && !P->Added ? TEXT("已修改") : Source));
    })];
    if(!C->HasBegunPlay())Header->AddSlot().AutoWidth()[Action(TEXT("单看表现"),[S,Id]{ S->PreviewOne(Id); })];
    Header->AddSlot().AutoWidth()[Action(TEXT("复制"), [S, Tools, Id] {
        if (auto *Item = S->Find(Id))
            AddBehavior(S, Tools, Item->GetClass(), Item);
    })];
    Header->AddSlot().AutoWidth()[Action(
        TEXT("删除"),
        [S, Tools, Id, New] {
            Edit(S, Tools, [=](auto *, auto &L) {
                L.Items.RemoveAll([Id](const auto &P) { return P.Id == Id; });
                if (!New)
                {
                    auto &P = L.Items.AddDefaulted_GetRef();
                    P.Id = Id;
                    P.Removed = true;
                }
            });
        },
        TEXT("只移除此层的行为。规则引用会保留并报错，可撤销。"))];
    if (!New || Parent)
        Header->AddSlot().AutoWidth()[Action(
            New ? TEXT("恢复上游行为") : TEXT("恢复"),
            [S, Tools, Id, Legacy] {
                if (Local(S, Id))
                    ResetItem(S, Tools, Id);
                else if (Legacy)
                    Edit(S, Tools, [=](auto *Target, auto &) {
                        Target->BehaviorOverrides.RemoveAll(
                            [Id](const auto &Old) { return Old && Old->BehaviorId == Id; });
                    });
            },
            TEXT("恢复直接上游的整项行为。旧整项覆写可再次恢复。"))];
    Group.HeaderRow().WholeRowContent()[Header];
    LookRow(Group,S,Tools,B);
    if (New)
    {
        Group.AddWidgetRow()
            .NameContent()[SNew(STextBlock).Text(Label(TEXT("行为 ID")))]
            .ValueContent()[SNew(SEditableTextBox)
                                .Text(FText::FromName(Id))
                                .ToolTipText(Label(TEXT("重命名会同步当前物件的规则，规则转为整组本地覆写")))
                                .OnTextCommitted_Lambda([S, Tools, Id](const FText &Text, ETextCommit::Type) {
                                    FName Updated(*Text.ToString().TrimStartAndEnd());
                                    if (Updated == Id)
                                        return;
                                    if (Updated.IsNone() || S->Find(Updated))
                                    {
                                        S->Message = TEXT("ID 不能为空或与已有行为重复");
                                        return;
                                    }
                                    Edit(S, Tools, [=](auto *Target, auto &Layer) {
                                        for (auto &P : Layer.Items)
                                            if (P.Id == Id && P.Value)
                                            {
                                                if (!Target->IsCreatedByConstructionScript() || Target->IsTemplate())
                                                    P.Value->Modify();
                                                P.Id = P.Value->BehaviorId = Updated;
                                                auto Rules = S->View->Rules;
                                                bool Used = false;
                                                for (auto &Rule : Rules)
                                                    for (auto &Name : Rule.Actions)
                                                        if (Name == Id)
                                                        {
                                                            Name = Updated;
                                                            Used = true;
                                                        }
                                                if (Used)
                                                {
                                                    Layer.OwnRules = true;
                                                    Layer.Rules = Rules;
                                                }
                                            }
                                    });
                                })];
    }
    for (TFieldIterator<FProperty> It(B->GetClass()); It; ++It)
    {
        FProperty *Field = *It;
        FName Key = Field->GetFName();
        if (!Field->HasAnyPropertyFlags(CPF_Edit) || Field->HasAnyPropertyFlags(CPF_EditConst | CPF_Transient) ||
            Key == GET_MEMBER_NAME_CHECKED(UInteractionBehavior, BehaviorId))
            continue;
        auto &Row = Group.AddExternalObjectProperty({B}, Key, EPropertyLocation::Default, FAddPropertyParams());
        auto Handle = Row.GetPropertyHandle();
        if (!Handle)
            continue;
        S->Handles.Add(Id.ToString() + TEXT(".") + Key.ToString(), Handle);
        Bind(Handle, [S, Tools, Id, Key](auto Kind) { WriteField(S, Tools, Id, Key, Kind); });
        FString Original;
        if (Parent && Parent->GetClass() == B->GetClass())
            Field->ExportText_InContainer(0, Original, Parent, Parent, const_cast<UInteractionBehavior *>(Parent),
                                          PPF_None);
        if (Parent)
        {
            FSimpleDelegate Reset = FSimpleDelegate::CreateLambda([Weak = S.ToWeakPtr(), Tools, Id, Key] {
                if (auto Current = Weak.Pin())
                    ResetItem(Current, Tools, Id, Key);
            });
            S->Restore.Add(Id.ToString() + TEXT(".") + Key.ToString(), Reset);
            Row.ToolTip(
                Label(Source + TEXT(" · 恢复到 ") + Original + TEXT("\n") + Field->GetToolTipText().ToString()));
            Row.OverrideResetToDefault(FResetToDefaultOverride::Create(TAttribute<bool>::CreateLambda([S, Id, Key] {
                                                                           auto *P = Local(S, Id);
                                                                           return P && P->Fields.Contains(Key);
                                                                       }),
                                                                       Reset));
        }
    }
}

#include "InteractionModelRows.inl"
#include "FractureRows.inl"

void PreviewRows(IDetailCategoryBuilder &Category, FSession S)
{
    auto &Group = Category.AddGroup("GrovePreview", Label(TEXT("编辑器预览")), false, true);
    auto Toggles = SNew(SWrapBox).UseAllottedSize(true);
    auto Toggle = [S, Toggles](FString Text, bool FPreview::*Key) {
        Toggles->AddSlot().Padding(3)[SNew(SCheckBox)
                                          .IsChecked_Lambda([S, Key] {
                                              return S.Get()->*Key ? ECheckBoxState::Checked
                                                                   : ECheckBoxState::Unchecked;
                                          })
                                          .OnCheckStateChanged_Lambda([S, Key](ECheckBoxState Check) {
                                              S.Get()->*Key = Check == ECheckBoxState::Checked;
                                              S->Changed();
                                          })[SNew(STextBlock).Text(Label(Text))]];
    };
    Toggle(TEXT("循环"), &FPreview::Loop);
    Toggle(TEXT("试听"), &FPreview::Sound);
    auto Controls=SNew(SWrapBox).UseAllottedSize(true);
    Controls->AddSlot()[SNew(SComboButton).ButtonContent()[SNew(STextBlock).Text_Lambda([S]{return Label(S->InputTag.ToString());})]
    .OnGetMenuContent_Lambda([S]{
        FMenuBuilder Menu(true,nullptr);
        TSet<FGameplayTag> Added;
        for(auto& R:S->View->Rules)if(!Added.Contains(R.Trigger)){
        Added.Add(R.Trigger);
        Menu.AddMenuEntry(Label(R.Trigger.ToString()),FText(),FSlateIcon(),FUIAction(FExecuteAction::CreateLambda([S,Tag=R.Trigger]{S->InputTag=Tag;})));
        }
        return Menu.MakeWidget();
    })];
    Controls->AddSlot()[SNew(SNumericEntryBox<float>).MinDesiredValueWidth(46).MinValue(0.f).Value_Lambda([S]{return TOptional<float>(S->Power);}).OnValueChanged_Lambda([S](float V){S->Power=V;})];
    Controls->AddSlot()[Action(TEXT("模拟冰封"),[S]{
        if(S->Simulated.HasTag(GroveTags::Frozen))S->Simulated.RemoveTag(GroveTags::Frozen);else S->Simulated.AddTag(GroveTags::Frozen);
        S->Message=S->Simulated.ToStringSimple();
    })];
    Controls->AddSlot()[Action(TEXT("按规则预演"),[S]{
        TArray<FName> Actions;
        auto Tags = S->Simulated;
        Tags.AppendTags(S->View->InitialTags);
        TMap<FGameplayTag, FInteractionAttribute> Values;
        for (auto A : S->View->Attributes)
        {
            A.Set(A.Value);
            Values.Add(A.Key, A);
        }
        auto Rules = S->View->Rules;
        Rules.StableSort([](const auto &A, const auto &B) { return A.Priority > B.Priority; });
        FString Why;
        for (auto &R : Rules)
        {
            R.Migrate();
            if (R.Trigger != S->InputTag)
                continue;
            const auto Decision = GroveRules::Evaluate(R, S->InputTag, S->Power, Tags, {}, Values);
            const bool Match = Decision.Reason == GroveRules::EReason::Match;
            const FString Line = FString::JoinBy(R.Actions, TEXT(" → "), [](FName K) { return K.ToString(); });
            Why += Line + TEXT(" · ") + (Match ? FString(TEXT("匹配")) : GrovePluginEditor::RuleReason(Decision)) + TEXT("  ");
            if (Match)
            {
                Actions.Append(R.Actions);
                if (R.StopAfterMatch)
                    break;
            }
        }
        S->PreviewPlan(Actions);
        S->Message = (Why.IsEmpty() ? FString(TEXT("无对应规则")) : Why) +
                     TEXT("  物理、外部命中和后续传播需在 PIE 验证。") + S->Message;
    })];
    Group.AddWidgetRow().WholeRowContent()[Controls];
    auto Contact=SNew(SHorizontalBox);
    Contact->AddSlot().AutoWidth()[SNew(STextBlock).Text(Label(TEXT("命中偏移 cm  ")))];
    for(int I=0;I<3;++I)Contact->AddSlot()[SNew(SNumericEntryBox<float>).Value_Lambda([S,I]{return TOptional<float>(S->ContactOffset[I]);}).OnValueChanged_Lambda([S,I](float V){S->ContactOffset[I]=V;})];
    Group.AddWidgetRow().WholeRowContent()[Contact];

    Toggle(TEXT("范围"), &FPreview::Ranges);
    Toggle(TEXT("倒向"), &FPreview::Arrows);
    Toggle(TEXT("冲击区"), &FPreview::Impact);
    static const TCHAR *Directions[] = {TEXT("前方"), TEXT("+X"), TEXT("−X"), TEXT("+Y"), TEXT("−Y")};
    Toggles->AddSlot()[SNew(SComboButton)
                           .ButtonContent()[SNew(STextBlock).Text_Lambda([S] {
                               return Label(Directions[S->Direction]);
                           })]
                           .OnGetMenuContent_Lambda([S] {
                               FMenuBuilder Menu(true, nullptr);
                               for (int32 I = 0; I < 5; ++I)
                                   Menu.AddMenuEntry(Label(Directions[I]), FText(), FSlateIcon(),
                                                     FUIAction(FExecuteAction::CreateLambda([S, I] {
                                                         S->Direction = I;
                                                         S->Changed();
                                                     })));
                               return Menu.MakeWidget();
                           })];
    Group.AddWidgetRow().WholeRowContent()[Toggles];
    const auto &Items = S->View->Behaviors;
    int32 Fires = 0, Falls = 0;
    for (auto &Item : Items)
    {
        Fires += Cast<UBurnBehavior>(Item) != nullptr;
        Falls += Cast<UCollapseBehavior>(Item) != nullptr;
    }
    if(Items.IsEmpty())return;
    auto Row = SNew(SWrapBox).UseAllottedSize(true);
    for (auto &Item : Items)
    {
        if (!Item)
            continue;
        const FName Id = Item->BehaviorId;
        if (Item->IsA<UBurnBehavior>())
            Row->AddSlot().Padding(1)[Action(FString(TEXT("预览燃烧")) + (Fires > 1 ? Id.ToString() : FString()),
                                             [S, Id] { S->Burn(Id); })];
        if (Item->IsA<UCollapseBehavior>())
            Row->AddSlot().Padding(1)[Action(FString(TEXT("预览倒塌")) + (Falls > 1 ? Id.ToString() : FString()),
                                             [S, Id] { S->Play(Id); })];
    }
    Row->AddSlot().Padding(1)[Action(TEXT("继续"),[S]{if(S->Active())S->Playing=true;})];
    Row->AddSlot().Padding(1)[Action(TEXT("暂停"), [S] { S->Playing = false; }, TEXT("再点预览倒塌可继续"))];
    Row->AddSlot().Padding(1)[Action(TEXT("停止并恢复"), [S] { S->Stop(); })];
    Group.AddWidgetRow().WholeRowContent()[Row];
    Group.AddWidgetRow().WholeRowContent()
            [SNew(SHorizontalBox) +
             SHorizontalBox::Slot().FillWidth(
                 1)[SNew(SSlider).Value_Lambda([S] { return S->Fraction; }).OnValueChanged_Lambda([S](float V) {
                 S->Scrub(V);
             })] +
             SHorizontalBox::Slot().AutoWidth().Padding(5, 0)[SNew(STextBlock).Text_Lambda([S] {
                 return Label(FString::Printf(TEXT("%d%%"), FMath::RoundToInt(S->Fraction * 100)));
             })]];
}
void PlayRows(IDetailCategoryBuilder &Category, FSession S)
{
    auto Row = SNew(SWrapBox).UseAllottedSize(true);
    auto Strength = MakeShared<float>(30.f);
    Row->AddSlot().Padding(1)[SNew(SNumericEntryBox<float>)
                                  .MinDesiredValueWidth(45)
                                  .MinValue(.01f)
                                  .Value_Lambda([Strength]() -> TOptional<float> { return *Strength; })
                                  .OnValueChanged_Lambda([Strength](float V) { *Strength = V; })];
    for (FGameplayTag Tag : TArray<FGameplayTag>{GroveTags::FireImpact, GroveTags::Fire, GroveTags::Ice,
                                                 GroveTags::Impact, GroveTags::Water})
        Row->AddSlot().Padding(1)[Action(Tag.GetTagName().ToString().RightChop(12), [S, Tag, Strength] {
            if (auto *C = S->Source.Get())
                C->Interact(Tag, *Strength, C->GetOwner()->GetActorForwardVector());
        })];
    Row->AddSlot().Padding(1)[Action(TEXT("原地重载"), [S] {
        if (auto *C = S->Source.Get())
            C->ReloadInteraction();
    })];
    Row->AddSlot().Padding(1)[Action(TEXT("恢复开局位置"), [S] {
        if (auto *C = S->Source.Get())
            C->ResetInteraction();
    })];
    Category.AddCustomRow(Label(TEXT("模拟"))).WholeRowContent()[Row];
}
class FInteractionDetails final : public IDetailCustomization
{
    FSession Session;
    FDelegateHandle Undo;

  public:
    virtual ~FInteractionDetails() override
    {
        if (Session)
            Session->Stop();
        FEditorDelegates::PostUndoRedo.Remove(Undo);
    }
    void CustomizeDetails(IDetailLayoutBuilder &Builder) override
    {
        TArray<TWeakObjectPtr<UObject>> Objects;
        Builder.GetObjectsBeingCustomized(Objects);
        for (TFieldIterator<FProperty> It(UInteractionComponent::StaticClass(), EFieldIteratorFlags::ExcludeSuper);
             It; ++It)
            if (It->HasAnyPropertyFlags(CPF_Edit) &&
                It->GetFName() != GET_MEMBER_NAME_CHECKED(UInteractionComponent, Definition))
                Builder.HideProperty(It->GetFName());
        auto &Category =
            Builder.EditCategory("Interaction", Label(TEXT("Interaction  /  交互")), ECategoryPriority::Important);
        if (Objects.Num() != 1)
        {
            Category.AddCustomRow(Label(TEXT("选择")))
                .WholeRowContent()[SNew(STextBlock).Text(Label(TEXT("多个对象的参数来源可能不同。请单选后编辑与预览，避免覆盖其它实例。")))];
            return;
        }
        auto *C = Cast<UInteractionComponent>(Objects[0].Get());
        if (!C)
            return;
        auto Def = Builder.GetProperty(GET_MEMBER_NAME_CHECKED(UInteractionComponent, Definition));
        auto *BP =
            C->GetTypedOuter<UClass>() ? Cast<UBlueprint>(C->GetTypedOuter<UClass>()->ClassGeneratedBy) : nullptr;
        bool Locked = false;
        if (auto Details = Builder.GetDetailsViewSharedPtr();
            Details && C->IsTemplate() && Details->GetHostTabManager())
        {
            auto *Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
            for (auto *Asset : Editors->GetAllEditedAssets())
                if (auto *Current = Cast<UBlueprint>(Asset))
                    if (auto *Tool = Editors->FindEditorForAsset(Current, false);
                        Tool && Tool->GetAssociatedTabManager() == Details->GetHostTabManager() && Current != BP)
                        Locked = true;
        }
        if (C->GetWorld() && C->GetWorld()->WorldType == EWorldType::EditorPreview && !C->IsTemplate())
            Locked = true;
        if (Locked ||
            (C->IsTemplate() && !C->IsEditableWhenInherited() && Cast<UInteractionComponent>(C->GetArchetype()) &&
             !C->GetArchetype()->HasAnyFlags(RF_ClassDefaultObject)))
        {
            Builder.HideProperty(Def);
            Category.AddCustomRow(Label(TEXT("只读")))
                .WholeRowContent()[SNew(STextBlock)
                                       .AutoWrapText(true)
                                       .Text(Label(TEXT(
                                           "此组件是预览副本或受限的继承组件。请在源蓝图选择组件并允许子类编辑。")))];
            return;
        }
        if (Session)
            Session->Stop();
        auto S = Session = MakeShared<FPreview>(C);
        FPreview::Sessions.RemoveAll([](const auto &W) { return !W.IsValid(); });
        FPreview::Sessions.Add(S);
        FUtilities Tools = Builder.GetPropertyUtilities();
        FEditorDelegates::PostUndoRedo.Remove(Undo);
        Undo = FEditorDelegates::PostUndoRedo.AddWeakLambda(C, [Tools] { Redraw(Tools); });
        S->Definition = Def;
        const bool PIE = C->HasBegunPlay() && C->IsRegistered();
        FString Scope = PIE ? TEXT("PIE 临时实例 · 仅本次运行")
                        : C->IsTemplate()
                            ? TEXT("蓝图默认值 · ") + (BP ? BP->GetName() : C->GetName()) + TEXT(" · 未覆写实例跟随")
                            : TEXT("关卡实例 · ") + (C->GetOwner() ? C->GetOwner()->GetActorLabel() : C->GetName());
        Category.AddCustomRow(Label(TEXT("来源")))
            .WholeRowContent()[SNew(STextBlock)
                                   .ColorAndOpacity(FLinearColor(.4f, .87f, .75f))
                                   .AutoWrapText(true)
                                   .Text(Label(Scope))];
        Category.AddProperty(Def)
            .DisplayName(Label(TEXT("预设")))
            .CustomWidget()
            .NameContent()[Def->CreatePropertyNameWidget(Label(TEXT("预设")))]
            .ValueContent().MinDesiredWidth(200)[SNew(SObjectPropertyEntryBox)
                .PropertyHandle(Def)
                .AllowedClass(UInteractionDefinition::StaticClass())
                .OnShouldSetAsset_Lambda([S](const FAssetData &Asset) {
                    return CanApplyPreset(S, Cast<UInteractionDefinition>(Asset.GetAsset()));
                })];
        Def->SetOnPropertyValueChanged(FSimpleDelegate::CreateLambda([Tools] { Redraw(Tools); }));
        auto Commands = SNew(SWrapBox).UseAllottedSize(true);
        if (C->Definition)
            Commands->AddSlot().Padding(1)[Action(
                TEXT("定位预设"),
                [S] {
                    if (auto *Target = S->Source.Get(); Target && Target->Definition)
                        GEditor->SyncBrowserToObjects(TArray<UObject *>{Target->Definition.Get()});
                },
                TEXT("编辑共享预设会影响所有使用它的物件"))];
        if (!PIE)
            Commands->AddSlot().Padding(1)[Action(
                TEXT("另存为…"),
                [S] {
                    if (auto *Target = S->Source.Get())
                    {
                        if (Target->CheckRules().IsEmpty())
                            CreatePreset(Target);
                        else
                            S->Message = TEXT("请先修复配置错误");
                    }
                },
                TEXT("另存完整配置，不改变当前绑定"))];
        Commands->AddSlot().Padding(1)[Action(TEXT("刷新来源"), [Tools] { Redraw(Tools); })];
        auto RestoreRules = [S, Tools] {
            Edit(S, Tools, [](auto *Target, auto &Layer) {
                if (!Layer.OwnRules && Target->Definition && Target->OverrideRules)
                    Target->OverrideRules = false;
                Layer.OwnRules = false;
                Layer.Rules.Reset();
            });
        };
        if (C->Definition && C->OwnLayer())
        {
            if (C->OwnLayer()->OwnRules)
                Commands->AddSlot().Padding(1)[Action(TEXT("恢复整组规则"), RestoreRules,
                    TEXT("撤销本层全部规则修改，恢复上游规则。可撤销。"))];
            for (const auto &Patch : C->OwnLayer()->Items)
                if (Patch.Added && !Patch.Removed && C->Definition->Behaviors.ContainsByPredicate(
                    [&](const auto &Item) { return Item && Item->BehaviorId == Patch.Id; }))
                    Commands->AddSlot().Padding(1)[Action(C->IsTemplate() && C->OwnLayer()->Items.Num()==1 ? FString(TEXT("恢复上游行为")) : TEXT("恢复 ") + Patch.Id.ToString(),
                        [S, Tools, Id = Patch.Id] { ResetItem(S, Tools, Id); },
                        TEXT("清除此项本地新增行为，改用上游参数。可撤销。"))];
        }
        Category.AddCustomRow(Label(TEXT("预设"))).WholeRowContent()[Commands];
        if(!PIE)Recipes(Category,S,Tools);
        if (!PIE)
            ModelRows(Category, S, Tools,
                      Builder.GetProperty(GET_MEMBER_NAME_CHECKED(UInteractionComponent, MeshComponent)));
        FString Warning;
        C->GetBehaviors(false, &Warning);
        if (C->Definition && &C->GetRules() != &C->Definition->Rules)
        {
            const auto *Layer = C->OwnLayer();
            Warning += Layer && Layer->OwnRules
                ? TEXT("当前使用本层规则，未合并预设规则。要改用上游规则，请点「恢复整组规则」。 ")
                : TEXT("当前规则由上游或旧版覆写提供，未合并预设规则。 ");
        }
        Category.AddCustomRow(Label(TEXT("检查")))
            .WholeRowContent()[SNew(STextBlock)
                                   .AutoWrapText(true)
                                   .ColorAndOpacity(FLinearColor(1, .73f, .32f))
                                   .Text_Lambda([S, Warning] {
                                       auto *Target = S->Source.Get();
                                       if (!Target)
                                           return FText();
                                       const auto *Layer = Target->OwnLayer();
                                       FString Message = Warning + S->Message;
                                       if (S->View->Behaviors.IsEmpty())
                                           Message += TEXT("选择预设，或先添加行为，再添加规则。");
                                       else if (auto Error = S->View->CheckRules(); !Error.IsEmpty())
                                           Message += Error;
                                       else
                                           Message +=
                                               FString::Printf(TEXT("%d 项行为 · 本层改动 %d 项 · %d 条规则"),
                                                               S->View->Behaviors.Num(),
                                                               Layer ? Layer->Items.Num() : 0, S->View->Rules.Num());
                                       return Label(Message);
                                   })];
        if (PIE)
            PlayRows(Category, S);
        else
            PreviewRows(Category, S);
        // Keep playback within the first viewport while the fracture tools measure their wrapped rows.
        if (!PIE && (C->Fracture || C->GroundContactMaterial ||
                     FirstModelBehavior<UBreakBehavior>(S) || FirstModelBehavior<UExplodeBehavior>(S)))
            FractureRows(Category, S, Tools, Builder.GetProperty(GET_MEMBER_NAME_CHECKED(UInteractionComponent, Fracture)),
                         Builder.GetProperty(GET_MEMBER_NAME_CHECKED(UInteractionComponent, GroundContactMaterial)));
        auto &Attributes = Category.AddGroup("GroveAttributes", Label(TEXT("属性与初始标签")));
        for (FName Name : {FName("Attributes"), FName("InitialTags")})
        {
            auto &Row = Attributes.AddExternalObjectProperty({S->View.Get()}, Name, EPropertyLocation::Default,
                                                             FAddPropertyParams());
            auto Handle = Row.GetPropertyHandle();
            S->Handles.Add(Name.ToString(), Handle);
            Bind(Handle, [S, Tools, Name](auto Kind) {
                if (Name == "Attributes")
                    WriteAttributes(S, Tools, Kind);
                else
                    Edit(
                        S, Tools,
                        [S](auto *Target, auto &Layer) {
                            auto Base = Target->GetInitialTags(true);
                            Layer.AddTags = S->View->InitialTags;
                            Layer.AddTags.RemoveTags(Base);
                            Layer.RemoveTags = Base;
                            Layer.RemoveTags.RemoveTags(S->View->InitialTags);
                        },
                        false, Kind);
            });
            Row.OverrideResetToDefault(
                FResetToDefaultOverride::Create(FSimpleDelegate::CreateLambda([S, Tools, Name] {
                    Edit(S, Tools, [Name](auto *, auto &Layer) {
                        if (Name == "Attributes")
                            Layer.Attributes.Reset();
                        else
                        {
                            Layer.AddTags.Reset();
                            Layer.RemoveTags.Reset();
                        }
                    });
                })));
        }
        S->Add = [Weak = S.ToWeakPtr(), Tools](const UClass *Type) {
            if (auto Current = Weak.Pin())
                AddBehavior(Current, Tools, Type);
        };
        Category.AddCustomRow(Label(TEXT("添加行为")))
            .NameContent()[SNew(STextBlock).Text(Label(TEXT("＋ 添加行为")))]
            .ValueContent()[SNew(SClassPropertyEntryBox)
                                .MetaClass(UInteractionBehavior::StaticClass())
                                .AllowAbstract(false)
                                .SelectedClass(nullptr)
                                .AllowNone(false)
                                .OnSetClass_Lambda([S](const UClass *Type) { S->Add(Type); })];
        int32 Index = 0;
        for (auto &B : S->View->Behaviors)
            if (B)
                BehaviorRow(Category, S, Tools, B, Index++);
        if (const auto *Layer = C->OwnLayer())
            for (const auto &P : Layer->Items)
                if (P.Removed || !S->Find(P.Id) || (P.Value && P.Value->GetClass() != S->Find(P.Id)->GetClass()))
                    Category.AddCustomRow(FText::FromName(P.Id))
                        .WholeRowContent()[Action((P.Removed ? TEXT("恢复移除项  ") : TEXT("清除失效覆写  ")) +
                                                      P.Id.ToString(),
                                                  [S, Tools, Id = P.Id] { ResetItem(S, Tools, Id); })];
        auto RuleBar = SNew(SWrapBox).UseAllottedSize(true);
        RuleBar->AddSlot().Padding(1)[Action(TEXT("＋ 添加规则"), [S, Tools] {
            Edit(S, Tools, [S](auto *, auto &Layer) {
                Layer.Rules = S->View->Rules;
                Layer.OwnRules = true;
                Layer.Rules.AddDefaulted();
            });
        })];
        RuleBar->AddSlot().Padding(1)[Action(TEXT("恢复整组规则"), RestoreRules)];
        Category.AddCustomRow(Label(TEXT("添加规则"))).WholeRowContent()[RuleBar];
        Category.AddCustomRow(Label(TEXT("规则来源")))
            .WholeRowContent()[SNew(STextBlock).AutoWrapText(true).Text_Lambda([S] {
                auto *Target = S->Source.Get();
                return Label(Target && Target->OwnLayer() && Target->OwnLayer()->OwnRules
                                 ? TEXT("规则由本层整组覆写")
                                 : TEXT("首次编辑将覆写整组规则。删除行为后请核对引用。"));
            })];
        if (auto *Rules = Category.AddExternalObjectProperty({S->View.Get()}, "Rules"))
        {
            auto Handle = Rules->GetPropertyHandle();
            S->Handles.Add(TEXT("Rules"), Handle);
            Rules->DisplayName(Label(TEXT("规则"))).ShouldAutoExpand(true);
            Rules->OverrideResetToDefault(FResetToDefaultOverride::Create(TAttribute<bool>(false)));
            Bind(Handle, [S, Tools](auto Kind) { WriteRules(S, Tools, Kind); });
        }
    }
};
} // namespace
#if WITH_DEV_AUTOMATION_TESTS
bool EditNumber(UInteractionComponent *Component, const FString &Field, TOptional<float> Value)
{
    auto S = FPreview::For(Component);
    if (!S)
        return false;
    if (!Value.IsSet())
        return S->Restore.FindRef(Field).ExecuteIfBound();
    auto H = S->Handles.FindRef(Field).Pin();
    return H && H->SetValue(Value.GetValue()) == FPropertyAccess::Success;
}
#endif
TSharedRef<IDetailCustomization> CreateInteractionDetails()
{
    return MakeShared<FInteractionDetails>();
}
} // namespace GrovePluginEditor
