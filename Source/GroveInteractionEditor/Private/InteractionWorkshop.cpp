#if WITH_DEV_AUTOMATION_TESTS
#include "InteractionPreview.h"
#include "Interaction/InteractionGeometry.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BlueprintEditor.h"
#include "BlueprintEditorTabs.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/InheritableComponentHandler.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Engine/DirectionalLight.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "GameFramework/PlayerStart.h"
#include "Components/LightComponent.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "PackageTools.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "IDetailsView.h"
#include "ImageUtils.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "LevelEditorViewport.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "NiagaraComponent.h"
#include "PropertyEditorModule.h"
#include "PropertyHandle.h"
#include "SKismetInspector.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Tests/AutomationCommon.h"
#include "UObject/SavePackage.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/SWindow.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"

namespace GroveWorkshop
{
using GrovePluginEditor::FPreview;
using FComp = UInteractionComponent;
static USCS_Node *Node(UBlueprint *BP)
{
    if (BP && BP->SimpleConstructionScript)
        for (auto *N : BP->SimpleConstructionScript->GetAllNodes())
            if (Cast<FComp>(N->ComponentTemplate))
                return N;
    return nullptr;
}
static FComp *Template(UBlueprint *BP)
{
    auto *N = Node(BP);
    return N ? Cast<FComp>(N->ComponentTemplate) : nullptr;
}
static UAreaEffectBehavior *Area(FComp *C)
{
    if (C)
        for (auto &B : C->GetBehaviors())
            if (B && B->BehaviorId == "CrownFire")
                return Cast<UAreaEffectBehavior>(B);
    return nullptr;
}
static bool Radius(FComp *C, float Expect, float Period = .5f)
{
    auto *A = Area(C);
    UE_LOG(LogTemp, Display, TEXT("GIS_LAYER %s archetype=%s scope=%d radius=%g period=%g expected=%g/%g"),
           *GetPathNameSafe(C), C ? *GetPathNameSafe(C->GetArchetype()) : TEXT("-"), C ? C->Edits.Scope : 0,
           A ? A->Radius : -1, A ? A->Period : -1, Expect, Period);
    if (C && (!A || A->Radius != Expect))
    {
        for (auto &P : C->Edits.Items)
            UE_LOG(LogTemp, Display, TEXT("GIS_DIFF %s %d %s %s"), *P.Id.ToString(), P.Fields.Num(),
                   *GetPathNameSafe(P.Value.Get()), *GetPathNameSafe(C));
    }
    return A && A->Radius == Expect && A->Period == Period;
}
static FComp *At(int32 Index)
{
    for (auto *A : TActorRange<AActor>(GEditor->GetEditorWorldContext().World()))
        if (A->Tags.Contains(FName(*FString::Printf(TEXT("Workshop%d"), Index))))
            return A->FindComponentByClass<FComp>();
    return nullptr;
}
static bool Set(FComp *C, float Value, FString Key = TEXT("CrownFire.Radius"))
{
    auto S = FPreview::For(C);
    auto H = S ? S->Handles.FindRef(Key).Pin() : nullptr;
    return H && H->SetValue(Value) == FPropertyAccess::Success;
}
static bool Restore(FComp *C, FString Key = TEXT("CrownFire.Radius"))
{
    auto S = FPreview::For(C);
    return S && S->Restore.FindRef(Key).ExecuteIfBound();
}
static bool Choose(FComp *C, UInteractionDefinition *DA)
{
    auto S = FPreview::For(C);
    auto H = S ? S->Definition : nullptr;
    return H && H->SetValue(static_cast<UObject *>(DA)) == FPropertyAccess::Success;
}
static bool Save(UObject *Obj)
{
    auto *P = Obj->GetPackage();
    FSavePackageArgs Args;
    Args.TopLevelFlags = RF_Public | RF_Standalone;
    const FString File =
        FPackageName::LongPackageNameToFilename(P->GetName(), FPackageName::GetAssetPackageExtension());
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true);
    return UPackage::SavePackage(P, Obj, *File, Args);
}
static UBlueprint *MakeBP(FString Path, UClass *Base)
{
    auto *BP = FKismetEditorUtilities::CreateBlueprint(Base, CreatePackage(*Path), *FPackageName::GetShortName(Path),
                                                       BPTYPE_Normal);
    if (BP)
        FAssetRegistryModule::AssetCreated(BP);
    return BP;
}
static void Compile(UBlueprint *BP)
{
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
    FKismetEditorUtilities::CompileBlueprint(BP);
}
struct FWalk
{
    FString Dir, Root, BPPath, ChildPath, MapPath, ExportPath, LocalPath;
    TStrongObjectPtr<UBlueprint> BP, Child;
    TStrongObjectPtr<UInteractionDefinition> DA;
    TStrongObjectPtr<UStaticMesh> Mesh;
    TSharedPtr<IDetailsView> Panel;
    TWeakPtr<FPreview> Last;
    int32 Step = 0, Frame = 0;
    double Next = 0, NextFrame = 0;
    bool Write = false;
    void Paths(FString Suffix = {})
    {
        BPPath = Root / TEXT("Blueprints/Combat/Interaction/BP_Tree") + Suffix;
        ChildPath = BPPath + TEXT("Child");
        LocalPath = BPPath + TEXT("Local");
        MapPath = Root / TEXT("Assets/Maps/L_GroveWorkshop") + Suffix;
        ExportPath = Root / TEXT("Assets/Combat/Interaction/DA_WorkshopTree") + Suffix;
    }
    bool Init()
    {
        if (!FParse::Value(FCommandLine::Get(), TEXT("GroveRoot="), Root) || !Root.StartsWith(TEXT("/Game/")))
            return false;
        Paths();
        FString Preset, Model;
        if (!FParse::Value(FCommandLine::Get(), TEXT("GrovePreset="), Preset) ||
            !FParse::Value(FCommandLine::Get(), TEXT("GroveModel="), Model))
            return false;
        DA.Reset(LoadObject<UInteractionDefinition>(nullptr, *Preset));
        Mesh.Reset(LoadObject<UStaticMesh>(nullptr, *Model));
        return DA.IsValid() && Mesh.IsValid();
    }
    UAssetEditorSubsystem *Tools() const
    {
        return GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
    }
    FBlueprintEditor *Tool() const
    {
        auto *E = BP.IsValid() ? Tools()->FindEditorForAsset(BP.Get(), false) : nullptr;
        return E && E->GetEditorName() == "BlueprintEditor" ? static_cast<FBlueprintEditor *>(E) : nullptr;
    }
    FComp *C() const
    {
        return Template(BP.Get());
    }
    FComp *ChildComponent() const
    {
        auto *Handler = Child.IsValid() ? Child->GetInheritableComponentHandler(false) : nullptr;
        return Handler ? Cast<FComp>(Handler->GetOverridenComponentTemplate(FComponentKey(Node(BP.Get())))) : nullptr;
    }
    void FrameBP()
    {
        auto *A = Tool() ? Tool()->GetPreviewActor() : nullptr;
        if (!A)
            return;
        for (auto *V : GEditor->GetAllViewportClients())
            if (V && V->GetWorld() == A->GetWorld())
            {
                const FVector Target(315, 0, 200);
                const FVector Eye(240, -720, 510);
                V->SetViewLocation(Eye);
                V->ViewFOV = 76;
                V->SetViewRotation((Target - Eye).Rotation());
                V->SetLookAtLocation(Target);
                V->Invalidate();
            }
    }
    bool Select()
    {
        if (!Tool() || !C())
            return false;
        Tool()->GetAssociatedTabManager()->TryInvokeTab(FBlueprintEditorTabs::SCSViewportID);
        return Tool()->FindAndSelectSubobjectEditorTreeNode(C(), false).IsValid();
    }
    void Inspect(FComp *Value)
    {
        if (!Panel)
        {
            FDetailsViewArgs Args;
            Args.bUpdatesFromSelection = false;
            Panel = FModuleManager::GetModuleChecked<FPropertyEditorModule>("PropertyEditor").CreateDetailView(Args);
        }
        Panel->SetObject(Value, true);
    }
    void SelectLevel(int32 I)
    {
        auto *Value = At(I);
        GEditor->SelectNone(false, true);
        if (!Value)
            return;
        GEditor->SelectActor(Value->GetOwner(), true, true);
        GEditor->SelectComponent(Value, true, true);
        GEditor->NoteSelectionChange();
        if (auto *V = GCurrentLevelEditingViewportClient)
        {
            V->SetViewLocation(FVector(713, -1260, 710));
            V->SetViewRotation(FRotator(-20, 92, 0));
            V->SetRealtime(true);
            V->Invalidate();
        }
    }
    static bool Click(TSharedRef<SWidget> Widget, const FString &Text, int32 &Skip, TSharedPtr<SButton> Button = {})
    {
        if (Widget->GetType() == "SButton")
            Button = StaticCastSharedRef<SButton>(Widget);
        if (Button && Widget->GetType() == "STextBlock" &&
            StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString() == Text && Skip-- == 0)
        {
            Button->SimulateClick();
            return true;
        }
        auto *Children = Widget->GetChildren();
        for (int I = 0; I < Children->Num(); ++I)
            if (Click(Children->GetChildAt(I), Text, Skip, Button))
                return true;
        return false;
    }
    bool Press(const FString &Text, int32 Skip = 0)
    {
        return Tool() && Click(Tool()->GetInspector(), Text, Skip);
    }
    bool Snap(FString Name)
    {
        auto &App = FSlateApplication::Get();
        auto W = Tool() ? App.FindWidgetWindow(Tool()->GetInspector()) : FGlobalTabmanager::Get()->GetRootWindow();
        if (!W)
            return false;
        TArray<FColor> Pixels;
        FIntVector Size;
        if (!App.TakeScreenshot(W.ToSharedRef(), Pixels, Size) || Pixels.IsEmpty())
            return false;
        for (auto &P : Pixels)
            P.A = 255;
        TArray64<uint8> Compressed;
        FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Compressed);
        return FFileHelper::SaveArrayToFile(Compressed, *(Dir / (Name + TEXT(".png"))));
    }
    bool Run(FAutomationTestBase &Test)
    {
        double Now = FPlatformTime::Seconds();
        if (Step > 0 && Now >= NextFrame && (Step < 31 || Step == 61 || Step == 62))
        {
            Snap(FString::Printf(TEXT("Frames/f%05d"), Frame++));
            NextFrame = Now + .12;
        }
        if (Now < Next)
            return false;
        Next = Now + .7;
        UE_LOG(LogTemp, Display, TEXT("GIS_STEP %d"), Step);
        bool Good = true;
        auto Check = [&](bool Result, const TCHAR *Name) {
            Good &= Test.TestTrue(FString::Printf(TEXT("Step %d %s"), Step, Name), Result);
        };
        switch (Step)
        {
        case 0: {
            Write = FParse::Param(FCommandLine::Get(), TEXT("GroveCreate"));
            for (auto Path : {BPPath, ChildPath, LocalPath, ExportPath, MapPath})
                if (FPackageName::DoesPackageExist(Path))
                    Write = false;
            if (!Write)
                Paths(TEXT("_") + FGuid::NewGuid().ToString().Left(6));
            IFileManager::Get().MakeDirectory(*(Dir / TEXT("Frames")), true);
            BP.Reset(MakeBP(BPPath, AActor::StaticClass()));
            if (!BP.IsValid())
            {
                Check(false, TEXT("Empty Actor blueprint"));
                break;
            }
            auto *SCS = BP->SimpleConstructionScript.Get();
            auto *Pivot = SCS->CreateNode(USceneComponent::StaticClass(), "Pivot");
            SCS->AddNode(Pivot);
            CastChecked<USceneComponent>(Pivot->ComponentTemplate)->SetMobility(EComponentMobility::Movable);
            auto *Tree = SCS->CreateNode(UStaticMeshComponent::StaticClass(), "TreeMesh");
            Pivot->AddChildNode(Tree);
            auto *M = CastChecked<UStaticMeshComponent>(Tree->ComponentTemplate);
            M->SetMobility(EComponentMobility::Movable);
            M->SetStaticMesh(Mesh.Get());
            auto Box = Mesh->GetBoundingBox();
            double Scale = 500. / Box.GetSize().Z;
            M->SetRelativeScale3D(FVector(Scale));
            M->SetRelativeLocation(FVector(0, 0, -Box.Min.Z * Scale));
            Compile(BP.Get());
            Check(Tools()->OpenEditorForAsset(BP.Get()), TEXT("Open actor editor"));
            Next = Now + 2;
            break;
        }
        case 1:
            Check(Tool() != nullptr, TEXT("Blueprint editor"));
            if (Tool())
                Tool()->GetAssociatedTabManager()->TryInvokeTab(FBlueprintEditorTabs::SCSViewportID);
            break;
        case 2: {
            FrameBP();
            Snap("Empty");
            auto *SCS = BP->SimpleConstructionScript.Get();
            SCS->AddNode(SCS->CreateNode(FComp::StaticClass(), "Interaction"));
            Compile(BP.Get());
            break;
        }
        case 3:
            FrameBP();
            Check(Select(), TEXT("Select SCS node"));
            break;
        case 4: {
            Snap("Component");
            auto S = FPreview::For(C());
            Check(S && S->Resolve() && S->Resolve()->GetWorld()->WorldType == EWorldType::EditorPreview,
                  TEXT("BP active Details"));
            if (S)
                S->Add(UAreaEffectBehavior::StaticClass());
            break;
        }
        case 5: {
            auto S = FPreview::For(C());
            if (!S || S->View->Behaviors.Num() != 1)
            {
                Check(false, TEXT("Add local behavior"));
                break;
            }
            auto *Local = S->View->Behaviors[0].Get();
            Check(Set(C(), 185, Local->BehaviorId.ToString() + TEXT(".Radius")), TEXT("Set local field"));
            auto Rules = S->Handles.FindRef("Rules").Pin();
            if (!Rules || !Rules->AsArray())
            {
                Check(false, TEXT("Rules handle"));
                break;
            }
            Rules->AsArray()->AddItem();
            break;
        }
        case 6: {
            auto S = FPreview::For(C());
            if (!S || S->View->Rules.Num() != 1 || !S->View->Behaviors.Num())
            {
                Check(false, TEXT("Native rule added"));
                break;
            }
            auto H = S->Handles.FindRef("Rules").Pin();
            auto R = H->AsArray()->GetElement(0);
            R->GetChildHandle("Trigger")->SetValueFromFormattedString(
                TEXT("(TagName=\"") + GroveTags::Landed.GetTag().ToString() + TEXT("\")"));
            auto Actions = R->GetChildHandle("Actions")->AsArray();
            Actions->AddItem();
            Actions->GetElement(0)->SetValue(S->View->Behaviors[0]->BehaviorId);
            Check(C()->CheckRules().IsEmpty(), TEXT("Bind local action"));
            break;
        }
        case 61:
            Check(Press(TEXT("复制")), TEXT("Copy local behavior via Slate"));
            break;
        case 62: {
            auto S = FPreview::For(C());
            if (!S || S->View->Behaviors.Num() != 2 || S->View->Rules.Num() != 1)
            {
                Check(false, TEXT("Two local items"));
                break;
            }
            const auto First = S->View->Behaviors[0]->BehaviorId;
            const auto Second = S->View->Behaviors[1]->BehaviorId;
            Check(First != Second && C()->Edits.Items[0].Value != C()->Edits.Items[1].Value,
                  TEXT("Independent duplicate"));
            auto H = S->Handles.FindRef("Rules").Pin();
            auto A = H->AsArray()->GetElement(0)->GetChildHandle("Actions")->AsArray();
            A->AddItem();
            A->GetElement(1)->SetValue(FName("MissingTestID"));
            Check(C()->CheckRules().Contains(TEXT("MissingTestID")), TEXT("Unknown action ID retained"));
            A->GetElement(1)->SetValue(Second);
            A->SwapItems(0, 1);
            Check(C()->GetRules()[0].Actions == TArray<FName>{Second, First}, TEXT("Swap actions"));
            A->DeleteItem(0);
            Check(Press(TEXT("删除"), 1), TEXT("Remove copy via Slate"));
            break;
        }
        case 7: {
            Compile(BP.Get());
            Check(C() && C()->CheckRules().IsEmpty() && C()->Edits.Items.Num() == 1 && C()->Edits.Items[0].Value &&
                      C()->Edits.Items[0].Value->GetOuter() == C(),
                  TEXT("Compiled local configuration"));
            if (Write && Good)
            {
                auto *Local = DuplicateObject<UBlueprint>(BP.Get(), CreatePackage(*LocalPath),
                                                          *FPackageName::GetShortName(LocalPath));
                FAssetRegistryModule::AssetCreated(Local);
                Compile(Local);
                Check(Save(Local), TEXT("Save local tree"));
            }
            Check(Select(), TEXT("Reselect after compile"));
            break;
        }
        case 8: {
            auto S = FPreview::For(C());
            if (!S || !S->View->Behaviors.Num())
            {
                Check(false, TEXT("Local edit session"));
                break;
            }
            C()->Modify();
            C()->Edits = {};
            Tool()->GetInspector()->GetPropertyView()->ForceRefresh();
            Check(Choose(C(), DA.Get()), TEXT("Choose preset"));
            break;
        }
        case 9:
            FrameBP();
            Check(Radius(C(), 200) && !C()->OwnLayer(), TEXT("Reading inherited fields"));
            Check(Set(C(), 300) && Radius(C(), 300), TEXT("BP 300"));
            break;
        case 10: {
            Check(Snap("BP_Defaults"), TEXT("BP screenshot"));
            auto S = FPreview::For(C());
            if (!S)
            {
                Check(false, TEXT("BP preview session"));
                break;
            }
            Check(Press(TEXT("预览燃烧")) && Press(TEXT("预览倒塌")), TEXT("BP preview buttons"));
            Check(S->Playing && S->Flame.IsValid(), TEXT("BP burn + play"));
            UE_LOG(LogTemp, Display, TEXT("GIS_PREVIEW %s"), *S->Message);
            Last = S;
            Next = Now + .35;
            break;
        }
        case 11: {
            auto S = Last.Pin();
            Check(S && S->Active() && S->Fraction > 0, TEXT("BP ticker"));
            if (S)
            {
                Check(Press(TEXT("暂停")), TEXT("Pause via Slate"));
                S->Scrub(.5f);
            }
            break;
        }
        case 12:
            Snap("BP_Preview");
            Compile(BP.Get());
            Check(!Last.IsValid() || !Last.Pin()->Active(), TEXT("Compile cleans preview"));
            Check(Radius(C(), 300), TEXT("BP recompile 300"));
            if (Write && Good)
                Check(Save(BP.Get()), TEXT("Save template"));
            break;
        case 13:
            Tools()->CloseAllEditorsForAsset(BP.Get());
            break;
        case 14: {
            if (Write)
            {
                auto *Package = BP->GetPackage();
                BP.Reset();
                TArray<UPackage *> Packs = {Package};
                Check(UPackageTools::UnloadPackages(Packs), TEXT("Unload template from memory"));
                BP.Reset(LoadObject<UBlueprint>(nullptr, *(BPPath + "." + FPackageName::GetShortName(BPPath))));
            }
            Check(Radius(C(), 300), TEXT("After closing Blueprint editor"));
            if (Good)
                Check(Tools()->OpenEditorForAsset(BP.Get()), TEXT("Reopen Blueprint editor"));
            break;
        }
        case 15: {
            Check(Select(), TEXT("Reopened node selected"));
            break;
        }
        case 16: {
            auto S = FPreview::For(C());
            Check(S && S->Resolve() && S->Resolve()->GetActorUpVector().Z > .999, TEXT("Upright after reopen"));
            if (S)
            {
                S->Play("Collapse");
                S->Scrub(.45f);
                Last = S;
            }
            Tools()->CloseAllEditorsForAsset(BP.Get());
            break;
        }
        case 17: {
            Check(!Last.IsValid() || !Last.Pin()->Active(), TEXT("Close removes preview"));
            Child.Reset(MakeBP(ChildPath, BP->GeneratedClass));
            auto *Inherited =
                Cast<FComp>(Child->GetInheritableComponentHandler(true)->CreateOverridenComponentTemplate(
                    FComponentKey(Node(BP.Get()))));
            Check(Radius(Inherited, 300), TEXT("Child inherits"));
            if (!Inherited)
                break;
            Inspect(Inherited);
            Check(Set(Inherited, 125) && Radius(Inherited, 125) && Radius(C(), 300), TEXT("Child override isolated"));
            Inspect(nullptr);
            Compile(Child.Get());
            Check(Radius(ChildComponent(), 125), TEXT("Child compile"));
            break;
        }
        case 18: {
            Panel.Reset();
            auto *W = UEditorLoadingAndSavingUtils::NewBlankMap(false);
            if (!W)
            {
                Check(false, TEXT("New level"));
                break;
            }
            W->GetWorldSettings()->DefaultGameMode = AGameModeBase::StaticClass();
            W->SpawnActor<APlayerStart>(FVector(700, -1250, 530), FRotator(-16, 90, 0));
            W->SpawnActor<ASkyAtmosphere>();
            auto *Floor = W->SpawnActor<AStaticMeshActor>(FVector(600, 0, -53), FRotator::ZeroRotator);
            Floor->SetActorLabel(TEXT("Workshop Floor"));
            auto *Base = Floor->GetStaticMeshComponent();
            Base->SetMobility(EComponentMobility::Movable);
            Base->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
            Base->SetWorldScale3D(FVector(32, 22, 1));
            auto *Light = W->SpawnActor<ADirectionalLight>();
            Light->SetActorRotation(FRotator(-48, 45, 0));
            Light->GetLightComponent()->SetMobility(EComponentMobility::Movable);
            Light->GetLightComponent()->SetIntensity(4);
            CastChecked<UDirectionalLightComponent>(Light->GetLightComponent())->SetAtmosphereSunLight(true);
            auto *Fill = W->SpawnActor<ADirectionalLight>();
            Fill->SetActorRotation(FRotator(-28, -139, 0));
            Fill->GetLightComponent()->SetMobility(EComponentMobility::Movable);
            Fill->GetLightComponent()->SetCastShadows(false);
            Fill->GetLightComponent()->SetIntensity(1.3f);
            CastChecked<UDirectionalLightComponent>(Fill->GetLightComponent())->SetAtmosphereSunLight(false);
            for (int32 I = 1; I <= 3; ++I)
            {
                const FVector Pos((I - 1) * 680, 0, 0);
                auto *A = W->SpawnActor<AActor>(I < 3 ? BP->GeneratedClass.Get() : AStaticMeshActor::StaticClass(),
                                                Pos, FRotator::ZeroRotator);
                A->Tags.Add(*FString::Printf(TEXT("Workshop%d"), I));
                A->SetActorLabel(FString::Printf(TEXT("Tree_0%d"), I));
                if (auto *Plain = Cast<AStaticMeshActor>(A))
                {
                    auto *M = Plain->GetStaticMeshComponent();
                    M->SetMobility(EComponentMobility::Movable);
                    M->SetStaticMesh(Mesh.Get());
                    M->SetWorldScale3D(FVector(500. / Mesh->GetBoundingBox().GetSize().Z));
                    auto *Value = NewObject<FComp>(A, "Interaction", RF_Transactional);
                    A->AddInstanceComponent(Value);
                    Value->RegisterComponent();
                }
            }
            Check(Radius(At(1), 300) && Radius(At(2), 300) && At(3), TEXT("Place two and add to plain mesh"));
            SelectLevel(1);
            break;
        }
        case 19:
            Check(Set(At(1), 60) && Radius(At(1), 60) && Radius(At(2), 300), TEXT("Instance 60/300"));
            break;
        case 20: {
            Snap("Level_Override");
            auto S = FPreview::For(At(1));
            if (!S)
            {
                Check(false, TEXT("Level details"));
                break;
            }
            S->Burn("Burn");
            S->Play("Collapse");
            Last = S;
            Check(S->Playing && S->Flame.IsValid(), TEXT("Level burn + fall"));
            Next = Now + .35;
            break;
        }
        case 21:
            if (auto S = Last.Pin())
            {
                Check(S->Fraction > 0, TEXT("Level ticker"));
                S->Scrub(.52f);
            }
            else
                Check(false, TEXT("Level session"));
            break;
        case 22:
            Snap("Level_Preview");
            if (auto S = Last.Pin())
                S->Stop();
            Check(At(1)->GetOwner()->GetActorUpVector().Z > .999 && At(2)->GetOwner()->GetActorUpVector().Z > .999,
                  TEXT("Untouched originals"));
            break;
        case 23:
            Snap("Restored");
            if (auto S = Last.Pin())
                S->Play("Collapse");
            SelectLevel(3);
            break;
        case 24:
            Check(!Last.IsValid() || !Last.Pin()->Active(), TEXT("Selection cleanup"));
            Check(Choose(At(3), DA.Get()), TEXT("Plain mesh preset"));
            break;
        case 25:
            Check(Set(At(3), 90) && Radius(At(3), 90), TEXT("Plain mesh local edit"));
            Check(Choose(At(3), nullptr), TEXT("Clear preset"));
            break;
        case 26: {
            FString Warning;
            At(3)->GetBehaviors(false, &Warning);
            Check(!Warning.IsEmpty() && !Area(At(3)), TEXT("Dormant override reported"));
            Check(Choose(At(3), DA.Get()) && Radius(At(3), 90), TEXT("Rebind keeps edit"));
            break;
        }
        case 27: {
            Snap("Plain");
            Inspect(C());
            Check(Set(C(), 350) && Set(C(), .25f, "CrownFire.Period"), TEXT("Edit BP again"));
            Panel.Reset();
            Compile(BP.Get());
            Check(Radius(At(1), 60, .25f) && Radius(At(2), 350, .25f) && Radius(ChildComponent(), 125, .25f),
                  TEXT("Propagate after recompile"));
            SelectLevel(1);
            break;
        }
        case 28:
            Check(Restore(At(1)) && Radius(At(1), 350, .25f), TEXT("Instance reset to parent"));
            break;
        case 29:
            Snap("Inherited");
            Inspect(C());
            Check(Restore(C()) && Restore(C(), "CrownFire.Period"), TEXT("BP reset both fields"));
            Panel.Reset();
            Compile(BP.Get());
            Check(Radius(At(1), 200) && Radius(At(2), 200) && Radius(ChildComponent(), 125),
                  TEXT("BP reset propagated"));
            Check(At(2) && !At(2)->Edits.Items.Num(), TEXT("No stale template copies on untouched instance"));
            SelectLevel(1);
            break;
        case 30: {
            Check(Set(At(1), 60) && Radius(At(1), 60), TEXT("Persist first override"));
            auto S = FPreview::For(At(1));
            if (S)
            {
                S->Play("Collapse");
                Last = S;
            }
            GEditor->UndoTransaction();
            Check(Radius(At(1), 200) && (!S || !S->Active()), TEXT("Undo and cleanup"));
            break;
        }
        case 301: {
            GEditor->RedoTransaction();
            Check(Radius(At(1), 60), TEXT("Redo"));
            auto *First = At(1);
            auto *Patch = First && First->OwnLayer() ? First->OwnLayer()->Find("CrownFire") : nullptr;
            Check(Patch && IsValid(Patch->Value) && Patch->Value->GetOuter() == First &&
                      !Patch->Value->HasAnyFlags(RF_Transient),
                  TEXT("Redo owns a persistent inline object"));
            break;
        }
        case 31: {
            auto *D = NewObject<UInteractionDefinition>(
                CreatePackage(*ExportPath), *FPackageName::GetShortName(ExportPath), RF_Public | RF_Standalone);
            FAssetRegistryModule::AssetCreated(D);
            At(1)->CopyTo(D);
            Check(At(1)->Definition == DA.Get() && D->CheckRules().IsEmpty() && !DA->GetPackage()->IsDirty(),
                  TEXT("Source unchanged on export"));
            if (Write && Good)
            {
                Check(Save(D) && Save(BP.Get()) && Save(Child.Get()), TEXT("Save assets"));
                auto S = FPreview::For(At(1));
                if (S)
                    S->Play("Collapse");
                Check(UEditorLoadingAndSavingUtils::SaveMap(GEditor->GetEditorWorldContext().World(), MapPath),
                      TEXT("Save level"));
                Check(S && !S->Active(), TEXT("Save stops preview"));
            }
            break;
        }
        case 32: {
            auto S = FPreview::For(At(1));
            if (S)
            {
                S->Play("Collapse");
                S->Scrub(.48f);
                S->Stop();
            }
            Check(S && (!Write || !At(1)->GetPackage()->IsDirty()) && !DA->GetPackage()->IsDirty(),
                  TEXT("Preview dirties nothing"));
            UE_LOG(LogTemp, Display, TEXT("GIS_WORKSHOP write=%d frames=%d"), Write, Frame);
            break;
        }
        default:
            return true;
        }
        if (!Good)
        {
            Snap(TEXT("Failed"));
            return true;
        }
        switch (Step)
        {
        case 6:
            Step = 61;
            break;
        case 62:
            Step = 7;
            break;
        case 30:
            Step = 301;
            break;
        case 301:
            Step = 31;
            break;
        default:
            ++Step;
        }
        return false;
    }
};
} // namespace GroveWorkshop
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveWorkshopTest, "GroveInteraction.Workshop",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGroveWorkshopTest::RunTest(const FString &)
{
    if (!FParse::Param(FCommandLine::Get(), TEXT("unattended")))
    {
        AddError(TEXT(
            "Workshop changes the current map. Run in a separate unattended editor with the fixture arguments."));
        return false;
    }
    auto Walk = MakeShared<GroveWorkshop::FWalk>();
    if (!Walk->Init() || !FParse::Value(FCommandLine::Get(), TEXT("GroveScreens="), Walk->Dir))
        return false;
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Walk] { return Walk->Run(*this); }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveReopenTest, "GroveInteraction.Reopen",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGroveReopenTest::RunTest(const FString &)
{
    if (!FParse::Param(FCommandLine::Get(), TEXT("unattended")))
        return false;
    using namespace GroveWorkshop;
    FWalk W;
    if (!W.Init())
        return false;
    auto LoadBP = [](FString Path) {
        return LoadObject<UBlueprint>(nullptr, *(Path + "." + FPackageName::GetShortName(Path)));
    };
    W.BP.Reset(LoadBP(W.BPPath));
    W.Child.Reset(LoadBP(W.ChildPath));
    auto *Local = GroveWorkshop::Template(LoadBP(W.LocalPath));
    TestTrue(TEXT("Local template and rule persisted"),
             Local && Local->CheckRules().IsEmpty() && Local->Edits.Items.Num() == 1 && Local->Edits.Items[0].Value &&
                 Local->Edits.Items[0].Value->GetOuter() == Local &&
                 Cast<UAreaEffectBehavior>(Local->Edits.Items[0].Value) &&
                 CastChecked<UAreaEffectBehavior>(Local->Edits.Items[0].Value)->Radius == 185);
    TestTrue(TEXT("Parent and child persisted"), Radius(W.C(), 200) && Radius(W.ChildComponent(), 125));
    auto *D =
        LoadObject<UInteractionDefinition>(nullptr, *(W.ExportPath + "." + FPackageName::GetShortName(W.ExportPath)));
    auto *Copy = NewObject<FComp>();
    Copy->Definition = D;
    TestTrue(TEXT("Standalone preset reloaded"),
             D && D->CheckRules().IsEmpty() && Radius(Copy, 60) && Area(Copy)->GetOuter() == D);
    if (D)
        for (auto &B : D->Behaviors)
            if (auto *Fire = Cast<UBurnBehavior>(B))
                TestTrue(TEXT("FX remains shared"),
                         Fire->BurnFX && W.DA->Behaviors.ContainsByPredicate([Fire](const auto &P) {
                             auto *Original = Cast<UBurnBehavior>(P);
                             return Original && Original != Fire && Original->BurnFX == Fire->BurnFX;
                         }));
    if (!UEditorLoadingAndSavingUtils::LoadMap(
            FPackageName::LongPackageNameToFilename(W.MapPath, FPackageName::GetMapPackageExtension())))
        return false;
    TestTrue(TEXT("First BP instance"), Radius(At(1), 60));
    TestTrue(TEXT("Second BP instance"), Radius(At(2), 200));
    TestTrue(TEXT("Ordinary StaticMeshActor"), Radius(At(3), 90));
    if (auto *First = At(1))
    {
        First->GetOwner()->RerunConstructionScripts();
        auto *Fresh = At(1);
        auto *Patch = Fresh && Fresh->OwnLayer() ? Fresh->OwnLayer()->Find("CrownFire") : nullptr;
        TestTrue(TEXT("Recreated component owns restored data"),
                 Radius(Fresh, 60) && Patch && IsValid(Patch->Value) && Patch->Value->GetOuter() == Fresh &&
                     !Patch->Value->HasAnyFlags(RF_Transient));
    }
    for (int I = 1; I <= 3; ++I)
        if (auto *C = At(I))
        {
            auto *A = C->GetOwner();
            TestTrue(TEXT("Upright, no preview components"), A->GetActorUpVector().Z > .999 &&
                                                                 !A->IsTemporarilyHiddenInEditor() &&
                                                                 !A->FindComponentByClass<UNiagaraComponent>());
        }
    return true;
}
#include "InteractionModels.inl"
#include "PresentationWalk.inl"
#endif
