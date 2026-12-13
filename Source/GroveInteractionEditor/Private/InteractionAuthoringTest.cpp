#if WITH_DEV_AUTOMATION_TESTS
#include "Interaction/Interaction.h"
#include "Engine/Blueprint.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "EdGraphSchema_K2.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "IDetailsView.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "PropertyEditorModule.h"
#include "PropertyPath.h"
#include "InteractionPreview.h"
#include "PropertyHandle.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInteractionAuthoringTest, "GroveInteraction.Authoring",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInteractionAuthoringTest::RunTest(const FString &)
{
    const FName Name =
        MakeUniqueObjectName(GetTransientPackage(), UBlueprint::StaticClass(), TEXT("BP_InteractionTest"));
    auto *BP = FKismetEditorUtilities::CreateBlueprint(UInteractionBehavior::StaticClass(), GetTransientPackage(),
                                                       Name, BPTYPE_Normal);
    if (!TestTrue(TEXT("Compile a transient Blueprint behavior"),
                  BP && BP->GeneratedClass && !BP->GeneratedClass->HasAnyClassFlags(CLASS_Abstract)))
        return false;

    FEdGraphPinType Type;
    Type.PinCategory = UEdGraphSchema_K2::PC_Int;
    FBlueprintEditorUtils::AddMemberVariable(BP, "ExtraStrength", Type);
    for (auto &Var : BP->NewVariables)
        if (Var.VarName == "ExtraStrength")
            Var.PropertyFlags = (Var.PropertyFlags | CPF_Edit) & ~CPF_DisableEditOnInstance;
    FKismetEditorUtilities::CompileBlueprint(BP);
    auto *Local = NewObject<UInteractionComponent>();
    auto *Behavior = NewObject<UInteractionBehavior>(Local, BP->GeneratedClass);
    Behavior->BehaviorId = TEXT("MyResponse");
    Local->Behaviors.Add(Behavior);
    auto &Rule = Local->Rules.AddDefaulted_GetRef();
    Rule.Trigger = GroveTags::Impact;
    Rule.BehaviorId = Behavior->BehaviorId;
    TestTrue(TEXT("Custom ID needs no native enum"), Local->CheckRules().IsEmpty());
    auto *Copy = DuplicateObject<UInteractionComponent>(Local, GetTransientPackage());
    TestTrue(TEXT("Component duplication owns a distinct behavior"),
             Copy->Behaviors.Num() == 1 && Copy->Behaviors[0] && Copy->Behaviors[0] != Behavior &&
                 Copy->Behaviors[0]->GetOuter() == Copy);

    auto &Module = FModuleManager::GetModuleChecked<FPropertyEditorModule>("PropertyEditor");
    FDetailsViewArgs Args;
    Args.bAllowSearch = false;
    auto View = Module.CreateDetailView(Args);
    View->SetObject(Local);
    const auto HasField = [&View](const FString &Field) {
        return View->GetPropertiesInOrderDisplayed().ContainsByPredicate(
            [&Field](const FPropertyPath &Path) { return Path.ToString() == Field; });
    };
    TestTrue(TEXT("Backing storage hidden"),
             !HasField(TEXT("Edits")) && !HasField(TEXT("Behaviors")) && !HasField(TEXT("BehaviorOverrides")));
    auto CustomSession = GrovePluginEditor::FPreview::For(Local);
    auto Custom = CustomSession ? CustomSession->Handles.FindRef(TEXT("MyResponse.ExtraStrength")).Pin() : nullptr;
    if (!TestTrue(TEXT("Custom BP field editable"), Custom && Custom->SetValue(21) == FPropertyAccess::Success))
        return false;
    auto *Prop = FindFProperty<FIntProperty>(BP->GeneratedClass, "ExtraStrength");
    TestTrue(TEXT("Blueprint field resolved"),
             Prop && Prop->GetPropertyValue_InContainer(Local->GetBehaviors()[0].Get()) == 21);
    Local->Edits = {};
    auto *D = NewObject<UInteractionDefinition>(Local);
    auto *Area = NewObject<UAreaEffectBehavior>(D);
    Area->BehaviorId = "CrownFire";
    D->Behaviors.Add(Area);
    D->Rules.AddDefaulted_GetRef().Trigger = GroveTags::Landed;
    D->Rules[0].Actions = {"CrownFire"};
    Local->Definition = D;
    View->ForceRefresh();
    auto S = GrovePluginEditor::FPreview::For(Local);
    if (!TestTrue(TEXT("Resolved editor view"), S.IsValid() && S->Find("CrownFire") != Area))
        return false;
    auto Radius = S->Handles.FindRef(TEXT("CrownFire.Radius")).Pin();
    if (!TestTrue(TEXT("Inherited field has native property handle"), Radius.IsValid()))
        return false;
    Radius->SetValue(300.f);
    Area->Period = .25f;
    auto *Result = CastChecked<UAreaEffectBehavior>(Local->GetBehaviors()[0]);
    TestTrue(TEXT("Radius only, period inherited"),
             Result->Radius == 300 && Area->Radius == 200 && Result->Period == .25f);
    TestTrue(TEXT("New patch owned"),
             Local->OwnLayer() && Local->Edits.Items.Num() == 1 && Local->Edits.Items[0].Value->GetOuter() == Local);
    auto *Saved = NewObject<UInteractionDefinition>();
    Local->CopyTo(Saved);
    TestTrue(TEXT("Save effective data"), Saved->Behaviors[0]->GetOuter() == Saved &&
                                              CastChecked<UAreaEffectBehavior>(Saved->Behaviors[0])->Radius == 300);
    auto ActorName = MakeUniqueObjectName(GetTransientPackage(), UBlueprint::StaticClass(), "BP_TreeTest");
    auto *ActorBP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), GetTransientPackage(), ActorName,
                                                            BPTYPE_Normal);
    auto *SCS = ActorBP->SimpleConstructionScript.Get();
    auto *Node = SCS->CreateNode(UInteractionComponent::StaticClass(), "Interaction");
    SCS->AddNode(Node);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(ActorBP);
    FKismetEditorUtilities::CompileBlueprint(ActorBP);
    auto *Template = CastChecked<UInteractionComponent>(Node->ComponentTemplate);
    View->SetObject(Template);
    auto ActorSession = GrovePluginEditor::FPreview::For(Template);
    if (!TestTrue(TEXT("Actor BP component Details"), ActorSession.IsValid()))
        return false;
    ActorSession->Add(UBurnBehavior::StaticClass());
    View->ForceRefresh();
    ActorSession = GrovePluginEditor::FPreview::For(Template);
    auto Duration = ActorSession->Handles.FindRef("Burn.Duration").Pin();
    TestTrue(TEXT("Edit template"), Duration && Duration->SetValue(7.f) == FPropertyAccess::Success);
    View->SetObject(nullptr);
    FKismetEditorUtilities::CompileBlueprint(ActorBP);
    auto *After = CastChecked<UInteractionComponent>(Node->ComponentTemplate);
    TestTrue(TEXT("Standalone Actor Blueprint edit survives compilation"),
             After->Edits.Items.Num() == 1 && After->Edits.Items[0].Value &&
                 After->Edits.Items[0].Value->GetOuter() == After &&
                 CastChecked<UBurnBehavior>(After->Edits.Items[0].Value)->Duration == 7);
    AddInfo(TEXT("GIS_BLUEPRINT Actor BP + custom behavior field"));
    return true;
}
#endif
