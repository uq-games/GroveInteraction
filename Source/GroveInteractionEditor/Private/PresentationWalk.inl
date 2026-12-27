#if WITH_DEV_AUTOMATION_TESTS
#include "AssetCompilingManager.h"
#include "ShaderCompiler.h"
#include "AssetImportTask.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
namespace GroveWorkshop
{
struct FVisualWalk : FModels
{
    bool Level = false, DirtyAtImport = false;
    FString ExternalFile;
    const TCHAR *Ids[10] = {TEXT("Freeze"), TEXT("Burn"),       TEXT("Explode"), TEXT("Break"), TEXT("Collapse"),
                            TEXT("Impact"), TEXT("AreaEffect"), TEXT("Push"),    TEXT("Thaw"),  TEXT("Regenerate")};
    int32 V = 0, Part = 0;
    int32 LayoutRetries = 0;
    bool Open()
    {
        if (!FParse::Value(FCommandLine::Get(), TEXT("GroveProof="), Dir))
            return false;
        IFileManager::Get().MakeDirectory(*Dir, true);
        IFileManager::Get().MakeDirectory(*(Dir / TEXT("Raw")), true);
        Mesh.Reset(LoadObject<UStaticMesh>(nullptr, TEXT("/GroveInteraction/Presentation/Meshes/SM_Moraine")));
        DA.Reset(LoadObject<UInteractionDefinition>(nullptr, *GroveLook::PresetPath(TEXT("FrostStone"))));
        if (FParse::Value(FCommandLine::Get(), TEXT("GroveSource="), ExternalFile))
            Step = -2;
        return Mesh.IsValid() && DA.IsValid();
    }
    void FrameRock()
    {
        auto *A = Level ? static_cast<AActor *>(Plain.Get()) : Tool() ? Tool()->GetPreviewActor() : nullptr;
        if (!A)
            return;
        for (auto *Viewport : GEditor->GetAllViewportClients())
            if (Viewport && Viewport->GetWorld() == A->GetWorld())
            {
                FVector At(24, 0, 78), Eye(193, -520, 245);
                Viewport->SetViewLocation(Eye);
                Viewport->ViewFOV = 51;
                Viewport->SetViewRotation((At - Eye).Rotation());
                Viewport->SetLookAtLocation(At);
                Viewport->SetRealtime(true);
                Viewport->Invalidate();
            }
    }
    bool RunStage(FAutomationTestBase &Test)
    {
        double Now = FPlatformTime::Seconds();
        if (Step && Now >= NextFrame && FParse::Param(FCommandLine::Get(), TEXT("GroveRecord")))
        {
            Snap(FString::Printf(TEXT("Raw/f%05d"), Frame++));
            NextFrame = Now + .22;
        }
        if (Now < Next || GFrameCounter < ShowAfter)
            return false;
        ShowAfter = GFrameCounter + (Level ? 9 : 5);
        Next = Now + .32;
        UE_LOG(LogTemp, Display, TEXT("GIS_VIEW step=%d v=%d part=%d level=%d"), Step, V, Part, Level);
        auto *Current = Level ? At(3) : C();
        auto P = Current ? FPreview::For(Current) : nullptr;
        auto ClickButton = [&](FString Text) { return Level ? ClickLevel(Text) : Press(Text); };
        auto Check = [&](bool Ok, const TCHAR *Name) {
            return Test.TestTrue(FString::Printf(TEXT("View %d %s"), Step, Name), Ok);
        };
        FString Scope = Level ? TEXT("Level") : TEXT("BP");
        switch (Step)
        {
        case -2: {
            if (!Check(FPaths::FileExists(ExternalFile), TEXT("External source")))
                return true;
            auto *Task = NewObject<UAssetImportTask>();
            TStrongObjectPtr<UAssetImportTask> Guard(Task);
            Task->Filename = ExternalFile;
            Task->DestinationPath = TEXT("/Game/Temporary/Import_") + FGuid::NewGuid().ToString().Left(8);
            Task->bAutomated = true;
            Task->bSave = false;
            FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get().ImportAssetTasks({Task});
            Mesh.Reset();
            for (auto *Object : Task->GetObjects())
                if (auto *Imported = Cast<UStaticMesh>(Object))
                    Mesh.Reset(Imported);
            if (!Check(Mesh.IsValid() && Mesh->GetStaticMaterials().Num() >= 2, TEXT("Import with multiple slots")))
                return true;
            FAssetCompilingManager::Get().FinishAllCompilation();
            DirtyAtImport = Mesh->GetPackage()->IsDirty();
            GEditor->SyncBrowserToObjects(TArray<UObject *>{Mesh.Get()});
            UE_LOG(LogTemp, Display, TEXT("GIS_IMPORT_TAKE source=%s mesh=%s slots=%d"), *ExternalFile,
                   *Mesh->GetPathName(), Mesh->GetStaticMaterials().Num());
            Next = FPlatformTime::Seconds() + 1.5;
            break;
        }
        case -1:
            Snap(TEXT("Imported"));
            Next = Now + 1.25;
            break;
        case 0: {
            BP.Reset(
                MakeBP(TEXT("/Game/Temporary/BP_Ice_") + FGuid::NewGuid().ToString().Left(6), AActor::StaticClass()));
            auto *SCS = BP->SimpleConstructionScript.Get();
            SCS->AddNode(SCS->CreateNode(UStaticMeshComponent::StaticClass(), "Moraine"));
            TreeTemplate()->SetStaticMesh(Mesh.Get());
            TreeTemplate()->SetMobility(EComponentMobility::Movable);
            Compile(BP.Get());
            Tools()->OpenEditorForAsset(BP.Get());
            Next = Now + 1.25;
            break;
        }
        case 1: {
            if (!Check(Tool() != nullptr, TEXT("Open editor")))
                return true;
            Tool()->GetAssociatedTabManager()->TryInvokeTab(FBlueprintEditorTabs::SCSViewportID);
            FrameRock();
            break;
        }
        case 2: {
            Snap("BP_Mesh");
            auto *SCS = BP->SimpleConstructionScript.Get();
            SCS->AddNode(SCS->CreateNode(FComp::StaticClass(), "Interaction"));
            Compile(BP.Get());
            break;
        }
        case 3:
            if (!Check(Select(), TEXT("Select SCS component")))
                return true;
            FrameRock();
            break;
        case 4:
            Next = Now + 1.1;
            ShowAfter = GFrameCounter + 12;
            Snap(Scope + TEXT("_Empty"));
            if (!Check(P && ClickButton(TEXT("冰封碎裂")), TEXT("Choose preset")))
                return true;
            break;
        case 5:
            if (!Check(P && Current->Definition == DA.Get(), TEXT("Applied ice")))
                return true;
            Snap(Scope + TEXT("_Ice"));
            P->ContactOffset = FVector(0, -81, 0);
            if (!ClickButton(TEXT("单看表现")))
            {
                UE_LOG(LogTemp, Display, TEXT("GIS_DETAILS offscreen, invoking same preview handler"));
                P->PreviewOne("Freeze");
            }
            break;
        case 6:
            FAssetCompilingManager::Get().FinishAllCompilation();
            if (GShaderCompilingManager)
                GShaderCompilingManager->FinishAllCompilation();
            if (!Check(P && P->Active(), TEXT("Active player")))
                return true;
            P->Scrub(.068f);
            break;
        case 7:
            Snap(Scope + TEXT("_Front"));
            P->Stop();
            Check(Set(Current, .4f, "Freeze.Density"), TEXT("Override density"));
            break;
        case 8:
            Check(Set(Current, 1.16f, "Freeze.Thickness"), TEXT("Override coat"));
            break;
        case 9:
            GEditor->UndoTransaction();
            break;
        case 10:
            GEditor->RedoTransaction();
            break;
        case 11: {
            if (!Check(P && P->Find("Freeze") && FMath::IsNearlyEqual(P->Find("Freeze")->Thickness, 1.16f),
                       TEXT("Redo field")))
                return true;
            auto Style = P->Handles.FindRef("Freeze.Style").Pin();
            auto *Black =
                LoadObject<UInteractionPresentationDefinition>(nullptr, *GroveLook::ProfilePath(TEXT("BlackIce")));
            Check(Style && Style->SetValue(static_cast<UObject *>(Black)) == FPropertyAccess::Success,
                  TEXT("Assign black ice"));
            break;
        }
        case 12:
            if (!P)
                return Test.AddError(TEXT("No style panel")), true;
            P->PreviewOne("Freeze");
            P->Scrub(.37f);
            break;
        case 13:
            Snap(Scope + TEXT("_Black"));
            P->Stop();
            Check(Restore(Current, "Freeze.Style"), TEXT("Restore style"));
            break;
        case 14:
            Check(Restore(Current, "Freeze.Thickness"), TEXT("Restore thickness"));
            break;
        case 15:
            Check(Restore(Current, "Freeze.Density"), TEXT("Restore density"));
            if (!Level && !ExternalFile.IsEmpty())
                Step = 25;
            break;
        case 26:
        case 28: {
            if (!Check(P.IsValid(), TEXT("Rules session")))
                return true;
            P->InputTag = GroveTags::Impact;
            P->Power = 30;
            P->Simulated.AddTag(GroveTags::Frozen);
            // Undo and property restores rebuild the virtualized detail tree. Retry
            // only while the real Slate button is absent. Never replay a click.
            if (!Press(TEXT("按规则预演")))
            {
                if (++LayoutRetries < 8)
                    return false;
                Snap(TEXT("MissingPreview"));
                Test.AddError(FString::Printf(TEXT("View %d: rule preview button unavailable"), Step));
                return true;
            }
            LayoutRetries = 0;
            if (Step == 26 && P->Active())
                P->Scrub(.055f);
            Check(P->Active() == (Step == 26), TEXT("Re-evaluate threshold at constant input"));
            break;
        }
        case 27: {
            Snap(TEXT("Rule30"));
            P->Stop();
            auto Rules = P->Handles.FindRef("Rules").Pin();
            TSharedPtr<IPropertyHandle> Row;
            if (Rules && Rules->AsArray())
                Row = Rules->AsArray()->GetElement(1);
            auto Threshold = Row ? Row->GetChildHandle("MinimumStrength") : nullptr;
            if (!Check(Threshold && Threshold->SetValue(31.f) == FPropertyAccess::Success,
                       TEXT("Set threshold via Details")))
                return true;
            break;
        }
        case 29: {
            Snap(TEXT("Rule31"));
            if (!Check(P && P->View->Rules.IsValidIndex(1) && P->View->Rules[1].MinimumStrength == 31.f,
                       TEXT("Threshold persisted")))
                return true;
            UE_LOG(LogTemp, Display, TEXT("GIS_RULE_REPLAY input=30 Frozen min30=play min31=reject"));
            GEditor->UndoTransaction();
            Step = 15;
            break;
        }
        case 16:
        case 17:
        case 18:
        case 19:
        case 20:
        case 21: {
            UClass *Classes[] = {UBurnBehavior::StaticClass(),       UExplodeBehavior::StaticClass(),
                                 UCollapseBehavior::StaticClass(),   UImpactBehavior::StaticClass(),
                                 UAreaEffectBehavior::StaticClass(), UPushBehavior::StaticClass()};
            if (!Check(P && P->Add, TEXT("Add behavior")))
                return true;
            P->Add(Classes[Step - 16]);
            break;
        }
        case 22: {
            if (!Check(P && P->Resolve() && P->Find(Ids[V]), TEXT("Behavior resolved")))
                return true;
            FString Name = Scope + FString::Printf(TEXT("_V%02d_%d"), V + 1, Part);
            if (Part == 0)
            {
                FrameRock();
                P->Stop();
                P->ContactOffset = FVector(0, -75, 0);
                P->PreviewOne(Ids[V]);
                P->Scrub(0);
                if (!Check(P->PreviewPlayer.IsValid(), TEXT("Player")))
                    return true;
                if (GShaderCompilingManager)
                    GShaderCompilingManager->FinishAllCompilation();
            }
            else
            {
                if (!Check(Snap(Name), TEXT("Real frame")))
                    return true;
                if (Part == 1)
                {
                    float Times[] = {1.3f, .94f, .21f, .29f, .68f, .14f, 1.27f, .16f, .27f, 1.75f};
                    P->Scrub(Times[V] / P->Span);
                }
                else if (Part == 2)
                {
                    if (!Check(P->PreviewPlayer.IsValid() && P->PreviewPlayer->Count() > 0, TEXT("Emitted handles")))
                        return true;
                    P->Scrub(.89f);
                }
                else if (Part == 3)
                    P->Stop();
                else if (Part == 4)
                {
                    Check(!P->Active() && !P->Resolve()->IsTemporarilyHiddenInEditor(), TEXT("Restored"));
                    UE_LOG(LogTemp, Display, TEXT("GIS_EDITOR_GRID %s %d OK"), *Scope, V + 1);
                    ++V;
                    Part = -1;
                }
            }
            ++Part;
            if (V < 10)
                return false;
            break;
        }
        case 23: {
            if (!P)
            {
                Test.AddError(TEXT("Inactive details"));
                return true;
            }
            for (int I = 0; I < 25; ++I)
            {
                P->PreviewOne("Freeze");
                P->Stop();
                Check(!P->Active(), TEXT("Stop cycle"));
            }
            Check(Mesh->GetPackage()->IsDirty() == DirtyAtImport && !DA->GetPackage()->IsDirty(),
                  TEXT("Shared config untouched"));
            if (Level)
            {
                auto *Blueprint = MakeBP(TEXT("/Game/Temporary/BP_GroveVariant_") + FGuid::NewGuid().ToString().Left(7),
                                         UInteractionBehavior::StaticClass());
                if (!Check(Blueprint != nullptr, TEXT("Custom BP")))
                    return true;
                Compile(Blueprint);
                auto *Actor = P->Resolve();
                auto *B = NewObject<UInteractionBehavior>(Current, Blueprint->GeneratedClass, NAME_None, RF_Transient);
                B->BehaviorId = "WinterTest";
                auto *Style =
                    LoadObject<UInteractionPresentationDefinition>(nullptr, *GroveLook::ProfilePath(TEXT("Freeze")));
                B->Presentation = EGrovePresentation::Custom;
                B->Style = Style;
                auto *Variant =
                    DuplicateObject<UInteractionPresentationDefinition>(Style, GetTransientPackage(), NAME_None);
                Variant->Tint = FLinearColor(.21f, .56f, .18f);
                auto *Player = NewObject<UInteractionPresentationPlayer>(Current);
                for (auto *Look : {Style, Variant})
                {
                    B->Style = Look;
                    B->LoadedStyle = GroveLook::Profile(B);
                    Player->Bind(Actor, NAME_None, true);
                    FInteractionEvent Event;
                    Event.Hit = Actor->GetActorLocation();
                    Player->Play(B, Event, {}, {});
                    Check(Player->Count() > 0 && B->LoadedStyle == Look, TEXT("Custom presentation lookup"));
                    Player->Clear();
                }
                Check(Style->Tint != Variant->Tint, TEXT("Independent profile"));
                UE_LOG(LogTemp, Display, TEXT("GIS_CUSTOM_BP type=%s id=%s"), *B->GetClass()->GetName(),
                       *B->BehaviorId.ToString());
                UE_LOG(LogTemp, Display, TEXT("GIS_EDITOR_DONE frames=%d"), Frame);
                return true;
            }
            P->PreviewOne("Freeze");
            Compile(BP.Get());
            Check(!P->Active(), TEXT("Compile release"));
            Tools()->CloseAllEditorsForAsset(BP.Get());
            break;
        }
        case 24: {
            Level = true;
            V = 0;
            auto *W = UEditorLoadingAndSavingUtils::NewBlankMap(false);
            W->SpawnActor<ASkyAtmosphere>();
            auto *L = W->SpawnActor<ADirectionalLight>();
            L->SetActorRotation(FRotator(-49, 120, 0));
            L->GetLightComponent()->SetIntensity(1.1f);
            auto *A = W->SpawnActor<AStaticMeshActor>();
            Plain = A;
            A->Tags.Add("Workshop3");
            A->GetStaticMeshComponent()->SetStaticMesh(Mesh.Get());
            A->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
            auto *O = NewObject<FComp>(A, "Interaction", RF_Transactional);
            A->AddInstanceComponent(O);
            O->RegisterComponent();
            SelectLevel(3);
            FrameRock();
            Step = 3;
            break;
        }
        }
        ++Step;
        return false;
    }
};
} // namespace GroveWorkshop
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveVisualWalk, "GroveInteraction.VisualEditor",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGroveVisualWalk::RunTest(const FString &)
{
    auto Walk = MakeShared<GroveWorkshop::FVisualWalk>();
    if (!FParse::Param(FCommandLine::Get(), TEXT("unattended")) || !Walk->Open())
        return false;
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Walk] { return Walk->RunStage(*this); }));
    return true;
}
#endif
