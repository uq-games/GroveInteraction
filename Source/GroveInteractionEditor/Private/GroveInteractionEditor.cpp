#include "Interaction/Interaction.h"
#include "InteractionPanels.h"
#include "InteractionPreview.h"
#include "ScopedTransaction.h"
#include "IPropertyUtilities.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Images/SImage.h"
#include "GameFramework/Actor.h"
#include "IPropertyTypeCustomization.h"
#include "IDetailChildrenBuilder.h"
#include "PropertyHandle.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "ComponentVisualizer.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "Editor/UnrealEdEngine.h"
#include "IDetailCustomization.h"
#include "PrimitiveDrawingUtils.h"
#include "PropertyEditorModule.h"
#include "PrimitiveDrawInterface.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "UnrealEdGlobals.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"

namespace GrovePluginEditor
{
class FInteractionVisualizer final : public FComponentVisualizer
{
  public:
    virtual void DrawVisualization(const UActorComponent *C, const FSceneView *,
                                   FPrimitiveDrawInterface *PDI) override
    {
        FPreview::Draw(Cast<UInteractionComponent>(C), PDI);
    }
};
class FSharedPresetDetails final : public IDetailCustomization
{
  public:
    virtual void CustomizeDetails(IDetailLayoutBuilder &Builder) override
    {
        Builder.EditCategory("Interaction", FText::GetEmpty(), ECategoryPriority::Important)
            .AddCustomRow(FText::FromString(TEXT("共享预设")))
            .WholeRowContent()
                [SNew(STextBlock)
                     .AutoWrapText(true)
                     .ColorAndOpacity(FLinearColor(1, .7f, .32f))
                     .Text(FText::FromString(
                         TEXT("共享预设 · 保存后，所有引用它的蓝图和实例都会继承这里的改动。只改一个物件请回到其 "
                              "Interaction 组件。")))];
    }
};
class FRuleDetails final : public IPropertyTypeCustomization
{
  public:
    virtual void CustomizeHeader(TSharedRef<IPropertyHandle> Property, FDetailWidgetRow &Row,
                                 IPropertyTypeCustomizationUtils &) override
    {
        Row.WholeRowContent()
            [SNew(SHorizontalBox) +
             SHorizontalBox::Slot().AutoWidth()[SNew(SImage).Image(FAppStyle::GetBrush("Icons.Play"))] +
             SHorizontalBox::Slot().Padding(
                 6, 0)[SNew(STextBlock)
                           .AutoWrapText(true)
                           .ColorAndOpacity(FLinearColor(.47f, .88f, .78f))
                           .Text_Lambda([Property] {
                               void *Ptr = nullptr;
                               if (Property->GetValueData(Ptr) != FPropertyAccess::Success || !Ptr)
                                   return FText::GetEmpty();
                               const auto &Rule = *static_cast<FInteractionRule *>(Ptr);
                               TArray<FString> Actions;
                               for (FName Name : Rule.Actions)
                                   Actions.Add(Name.ToString());
                               FString When = Rule.Trigger.ToString();
                               When.RemoveFromStart(TEXT("Grove.Input."));
                               if (When.IsEmpty())
                                   When = TEXT("选择事件");
                               if (Rule.MinimumStrength > 0)
                                   When += FString::Printf(TEXT(" ≥ %.2f"), Rule.MinimumStrength);
                               auto Tags = [&When](const TCHAR *Mode, const FGameplayTagContainer &Set) {
                                   for (auto Tag : Set)
                                       When += FString(Mode) +
                                               Tag.GetTagName().ToString().Replace(TEXT("Grove.State."), TEXT(""));
                               };
                               Tags(TEXT(" 且 "), Rule.Required);
                               Tags(TEXT(" 任一 "), Rule.Any);
                               Tags(TEXT(" 排除 "), Rule.Forbidden);
                               Tags(TEXT(" 上下文 "), Rule.ContextRequired);
                               Tags(TEXT(" 上下文任一 "), Rule.ContextAny);
                               Tags(TEXT(" 上下文排除 "), Rule.ContextForbidden);
                               for (auto &Condition : Rule.Conditions)
                               {
                                   static const TCHAR *Ops[] = {TEXT("≥"), TEXT("<"), TEXT("="), TEXT(">"),
                                                                TEXT("≤")};
                                   When += FString::Printf(TEXT(" %s %s %.2f"), *Condition.Key.ToString(),
                                                           Ops[int32(Condition.Op)], Condition.Value);
                               }
                               return FText::FromString(When + TEXT(" → ") +
                                                        (Actions.IsEmpty() ? FString(TEXT("请选择行为"))
                                                                           : FString::Join(Actions, TEXT("、"))));
                           })]];
    }

    virtual void CustomizeChildren(TSharedRef<IPropertyHandle> Property, IDetailChildrenBuilder &Children,
                                   IPropertyTypeCustomizationUtils &) override
    {
        uint32 Count = 0;
        Property->GetNumChildren(Count);
        for (uint32 i = 0; i < Count; ++i)
        {
            auto Child = Property->GetChildHandle(i);
            if (Child && Child->GetProperty() &&
                Child->GetProperty()->GetFName() != GET_MEMBER_NAME_CHECKED(FInteractionRule, BehaviorId))
                Children.AddProperty(Child.ToSharedRef());
        }
        auto Id = Property->GetChildHandle(GET_MEMBER_NAME_CHECKED(FInteractionRule, Actions)).ToSharedRef();
        Children.AddCustomRow(FText::FromString(TEXT("检查动作")))
            .WholeRowContent()
                [SNew(STextBlock).AutoWrapText(true).ColorAndOpacity(FLinearColor(1, .32f, .18f)).Text_Lambda([Id] {
                    TArray<UObject *> Objects;
                    Id->GetOuterObjects(Objects);
                    for (auto *Obj : Objects)
                        if (auto *D = Cast<UInteractionDefinition>(Obj))
                        {
                            auto Actions = Id->AsArray();
                            uint32 N = 0;
                            if (Actions)
                                Actions->GetNumElements(N);
                            for (uint32 I = 0; I < N; ++I)
                            {
                                FName Key;
                                if (Actions->GetElement(I)->GetValue(Key) == FPropertyAccess::Success &&
                                    !D->Behaviors.ContainsByPredicate(
                                        [Key](const auto &Item) { return Item && Item->BehaviorId == Key; }))
                                    return FText::FromString(
                                        FString::Printf(TEXT("动作 %u · 未找到 %s，请从下方选择行为并移除旧 ID"),
                                                        I + 1, *Key.ToString()));
                            }
                        }
                    return FText::GetEmpty();
                })];
        Children.AddCustomRow(FText::FromString(TEXT("Behavior ID")))
            .NameContent()[SNew(STextBlock).Text(FText::FromString(TEXT("添加动作")))]
            .ValueContent()[SNew(SComboButton)
                                .ButtonContent()[SNew(STextBlock).Text_Lambda([Id] {
                                    return FText::FromString(TEXT("＋ 选择行为 ID"));
                                })]
                                .OnGetMenuContent_Lambda([Id]() -> TSharedRef<SWidget> {
                                    FMenuBuilder Menu(true, nullptr);
                                    TArray<UObject *> Owners;
                                    Id->GetOuterObjects(Owners);
                                    TSet<FName> Names;
                                    for (UObject *Owner : Owners)
                                    {
                                        const auto *Component = Cast<UInteractionComponent>(Owner);
                                        const auto *Def = Cast<UInteractionDefinition>(Owner);
                                        if (!Component && !Def)
                                            continue;
                                        for (const auto &Item :
                                             Component ? Component->GetBehaviors() : Def->Behaviors)
                                        {
                                            if (!Item || Item->BehaviorId.IsNone())
                                                continue;
                                            Names.Add(Item->BehaviorId);
                                        }
                                    }
                                    if (Names.IsEmpty())
                                        return SNew(STextBlock)
                                            .Text(FText::FromString(TEXT("请先添加行为并填写 ID")));
                                    for (FName Name : Names)
                                        Menu.AddMenuEntry(FText::FromName(Name), FText::GetEmpty(), FSlateIcon(),
                                                          FUIAction(FExecuteAction::CreateLambda([Id, Name] {
                                                              auto Array = Id->AsArray();
                                                              if (!Array)
                                                                  return;
                                                              FScopedTransaction Transaction(
                                                                  FText::FromString(TEXT("添加动作")));
                                                              Array->AddItem();
                                                              uint32 N = 0;
                                                              Array->GetNumElements(N);
                                                              if (N)
                                                                  Array->GetElement(N - 1)->SetValue(Name);
                                                          })));
                                    return Menu.MakeWidget();
                                })];
    }
};
} // namespace GrovePluginEditor

class FGroveInteractionEditorModule final : public IModuleInterface
{
    virtual void StartupModule() override
    {
        if (!GIsEditor || !GUnrealEd || IsRunningCommandlet())
            return;
        auto &Module = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
        Module.RegisterCustomClassLayout(
            "InteractionComponent",
            FOnGetDetailCustomizationInstance::CreateLambda(
                []() -> TSharedRef<IDetailCustomization> { return GrovePluginEditor::CreateInteractionDetails(); }));
        Module.RegisterCustomClassLayout(
            "InteractionDefinition",
            FOnGetDetailCustomizationInstance::CreateLambda([]() -> TSharedRef<IDetailCustomization> {
                return MakeShared<GrovePluginEditor::FSharedPresetDetails>();
            }));
        Module.RegisterCustomPropertyTypeLayout(
            "InteractionRule",
            FOnGetPropertyTypeCustomizationInstance::CreateLambda([]() -> TSharedRef<IPropertyTypeCustomization> {
                return MakeShared<GrovePluginEditor::FRuleDetails>();
            }));
        auto Visualizer = MakeShared<GrovePluginEditor::FInteractionVisualizer>();
        GUnrealEd->RegisterComponentVisualizer("InteractionComponent", Visualizer);
        Visualizer->OnRegister();
        GrovePluginEditor::FPreview::Install();
        GrovePluginEditor::RegisterPanels();
        bInstalled = true;
    }

    virtual void ShutdownModule() override
    {
        if (!bInstalled)
            return;
        GrovePluginEditor::FPreview::Shutdown();
        GrovePluginEditor::UnregisterPanels();
        if (auto *Module = FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor"))
        {
            Module->UnregisterCustomClassLayout("InteractionComponent");
            Module->UnregisterCustomClassLayout("InteractionDefinition");
            Module->UnregisterCustomPropertyTypeLayout("InteractionRule");
        }
        if (GUnrealEd)
            GUnrealEd->UnregisterComponentVisualizer("InteractionComponent");
    }
    bool bInstalled = false;
};

IMPLEMENT_MODULE(FGroveInteractionEditorModule, GroveInteractionEditor)
