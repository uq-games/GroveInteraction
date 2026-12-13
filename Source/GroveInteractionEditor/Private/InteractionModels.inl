// Real SCS and Level Editor exercise. No mesh normalisation or mobility edits before panel repair.
namespace GroveWorkshop
{
struct FModels : FWalk
{
    TStrongObjectPtr<UStaticMesh> Other;
    TWeakObjectPtr<AStaticMeshActor> Plain;
    TStrongObjectPtr<UInteractionDefinition> Legacy;
    TStrongObjectPtr<UBlueprint> Parent;
    static bool HasText(TSharedRef<SWidget> Widget, const FString &Part)
    {
        if (Widget->GetType() == "STextBlock" && StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString().Contains(Part))
            return true;
        auto *Children = Widget->GetChildren();
        for (int I = 0; I < Children->Num(); ++I)
            if (HasText(Children->GetChildAt(I), Part))
                return true;
        return false;
    }
    uint64 ShowAfter = 0;
    bool Start()
    {
        FString Second;
        if (!Init() || !FParse::Value(FCommandLine::Get(), TEXT("GroveSecond="), Second) ||
            !FParse::Value(FCommandLine::Get(), TEXT("GroveScreens="), Dir))
            return false;
        Other.Reset(LoadObject<UStaticMesh>(nullptr, *Second));
        if (!Other.IsValid())
            return false;
        FString LegacyPath;
        if (FParse::Value(FCommandLine::Get(), TEXT("GroveLegacy="), LegacyPath))
        {
            Legacy.Reset(LoadObject<UInteractionDefinition>(nullptr, *LegacyPath));
            if (!Legacy.IsValid())
                return false;
        }
        IFileManager::Get().MakeDirectory(*(Dir / TEXT("Frames")), true);
        MapPath = Root / TEXT("Assets/Maps/L_GroveModels");
        BPPath = Root / TEXT("Blueprints/Combat/Interaction/BP_GroveModel");
        ChildPath = BPPath + TEXT("Child");
        Write = FParse::Param(FCommandLine::Get(), TEXT("GroveCreate")) && !FPackageName::DoesPackageExist(MapPath) &&
                !FPackageName::DoesPackageExist(BPPath) && !FPackageName::DoesPackageExist(ChildPath);
        if (!Write)
        {
            auto Tail = TEXT("_") + FGuid::NewGuid().ToString().Left(6);
            BPPath += Tail;
            ChildPath += Tail;
        }
        return true;
    }
    UStaticMeshComponent *TreeTemplate() const
    {
        for (auto *N : BP->SimpleConstructionScript->GetAllNodes())
            if (auto *M = Cast<UStaticMeshComponent>(N->ComponentTemplate))
                return M;
        return nullptr;
    }
    bool ClickLevel(const FString &Text)
    {
        auto Window = FGlobalTabmanager::Get()->GetRootWindow();
        int32 Skip = 0;
        return Window && Click(Window.ToSharedRef(), Text, Skip);
    }
    void FocusPlain()
    {
        SelectLevel(3);
        if (auto *V = GCurrentLevelEditingViewportClient)
        {
            const FVector Eye(250, -1210, 570);
            V->ViewFOV = 63;
            V->SetViewLocation(Eye);
            V->SetViewRotation((FVector(250, 0, 255) - Eye).Rotation());
            V->Invalidate();
        }
    }
    bool Pose(TSharedPtr<FPreview> P, float Fraction, FVector Direction)
    {
        if (!P || !P->Resolve() || !P->Flame.IsValid() || P->Copies.Num() != 1)
            return false;
        P->Direction = Direction.X > 0 ? 1 : Direction.X < 0 ? 2 : 3;
        P->Scrub(Fraction);
        if (!P->Copies.Num())
            return false;
        auto *M = P->Copies[0].Get();
        auto *F = Cast<UCollapseBehavior>(P->Find("Collapse"));
        auto *B = Cast<UBurnBehavior>(P->Find("Burn"));
        auto G = FInteractionGeometry::Resolve(P->Resolve(), NAME_None, F, B);
        auto Box = M->GetStaticMesh()->GetBoundingBox();
        FVector Foot = Box.GetCenter();
        Foot.Z = Box.Min.Z;
        auto Pivot = M->GetComponentTransform().TransformPosition(Foot);
        auto Q = FQuat(FVector::CrossProduct(FVector::UpVector, Direction), HALF_PI * FMath::Square(Fraction));
        auto Top = M->GetComponentTransform().TransformPosition(Foot + FVector(0, 0, Box.GetSize().Z));
        auto FX = P->Flame->GetComponentLocation();
        UE_LOG(LogTemp, Display, TEXT("GIS_MODEL_PREVIEW %s t=%.2f dir=%s base=%s tip=%s fx=%s hit=%s"),
               *M->GetStaticMesh()->GetName(), Fraction, *Direction.ToCompactString(), *Pivot.ToString(),
               *Top.ToString(), *FX.ToString(), *G.Hit(*F, Direction).ToString());
        return G.Bottom.Equals(Pivot, .98) && Top.Equals(Pivot + Q.RotateVector(G.Top - G.Bottom), .98) &&
               FX.Equals(Pivot + Q.RotateVector(G.Flame - G.Bottom), .98) &&
               M->GetUpVector().Equals(Q.GetUpVector(), .01);
    }
    bool WalkModels(FAutomationTestBase &Test)
    {
        double Now = FPlatformTime::Seconds();
        if (Step > 0 && Step <= 39 && Now >= NextFrame)
        {
            Snap(FString::Printf(TEXT("Frames/f%05d"), Frame++));
            NextFrame = Now + .16;
        }
        if (Now < Next || GFrameCounter < ShowAfter)
            return false;
        ShowAfter = GFrameCounter + ((Step == 11 || Step == 15 || Step == 30) ? 6 : 3);
        Next = Now + .72;
        UE_LOG(LogTemp, Display, TEXT("GIS_MODEL_STEP %d"), Step);
        bool Good = true;
        auto Check = [&](bool Ok, const TCHAR *Name) {
            Good &= Test.TestTrue(FString::Printf(TEXT("Model %d %s"), Step, Name), Ok);
        };
        auto Preview = [&] { return FPreview::For(C()); };
        auto Level = [&] { return FPreview::For(At(3)); };
        auto CheckPose = [&](auto P) {
            for (auto D : {FVector::ForwardVector, -FVector::ForwardVector, FVector::RightVector})
                for (float T : {0.f, .25f, .5f, .75f, 1.f})
                    Check(Pose(P, T, D), TEXT("five poses and FX"));
            Check(Pose(P, .5f, FVector::ForwardVector), TEXT("half frame"));
        };
        switch (Step)
        {
        case 0: {
            BP.Reset(MakeBP(BPPath, AActor::StaticClass()));
            auto *SCS = BP->SimpleConstructionScript.Get();
            auto *Pivot = SCS->CreateNode(USceneComponent::StaticClass(), "Pivot");
            SCS->AddNode(Pivot);
            auto *Branch = SCS->CreateNode(USceneComponent::StaticClass(), "Branch");
            Pivot->AddChildNode(Branch);
            auto *Tree = SCS->CreateNode(UStaticMeshComponent::StaticClass(), "TreeMesh");
            Branch->AddChildNode(Tree);
            for (auto *N : {Pivot, Branch, Tree})
                CastChecked<USceneComponent>(N->ComponentTemplate)->SetMobility(EComponentMobility::Static);
            TreeTemplate()->SetStaticMesh(Mesh.Get());
            Compile(BP.Get());
            Check(Tools()->OpenEditorForAsset(BP.Get()), TEXT("Open blueprint"));
            Next = Now + 2;
            break;
        }
        case 1:
            if (!Tool())
            {
                Test.AddError(TEXT("No Blueprint editor"));
                return true;
            }
            Tool()->GetAssociatedTabManager()->TryInvokeTab(FBlueprintEditorTabs::SCSViewportID);
            FrameBP();
            break;
        case 2: {
            Snap("BP_Mesh");
            auto *SCS = BP->SimpleConstructionScript.Get();
            SCS->AddNode(SCS->CreateNode(FComp::StaticClass(), "Interaction"));
            Compile(BP.Get());
            break;
        }
        case 3:
            FrameBP();
            Check(Select(), TEXT("Select component tree node"));
            break;
        case 4:
            Snap("BP_Empty");
            Check(Preview() && Preview()->Resolve(), TEXT("Editable BP component"));
            if (auto P = Preview())
                P->Add(UBurnBehavior::StaticClass());
            Step = 99;
            break;
        case 100:
            Check(C()->GetBehaviors().Num() == 1 && Choose(C(), DA.Get()), TEXT("BP asset handle after local Burn"));
            break;
        case 101:
            Check(C()->CheckRules().IsEmpty() && C()->GetBehaviors().Num() == DA->Behaviors.Num() &&
                      C()->OwnLayer() && C()->OwnLayer()->Find("Burn") && Press(TEXT("恢复上游行为")),
                  TEXT("BP same ID keeps local behavior with explicit restore"));
            Step = 4;
            break;
        case 5: {
            Snap("BP_Static");
            auto P = Preview();
            if (!P)
            {
                Check(false, TEXT("Blueprint panel"));
                break;
            }
            auto G = FInteractionGeometry::Resolve(P->Resolve(), NAME_None);
            Check(G.Mesh.IsValid() && G.Fixed.Num() == 3 && C()->Definition == DA.Get() && C()->GetRules().Num() == 5,
                  TEXT("Static chain and rules"));
            P->Play("Collapse");
            Check(!P->Active() && TreeTemplate()->Mobility == EComponentMobility::Static,
                  TEXT("Read only until click"));
            Check(Press(TEXT("设为可动")), TEXT("Repair SCS"));
            break;
        }
        case 6:
            Check(TreeTemplate()->Mobility == EComponentMobility::Movable, TEXT("Template movable"));
            GEditor->UndoTransaction();
            break;
        case 7:
            Check(TreeTemplate()->Mobility == EComponentMobility::Static, TEXT("Undo repair"));
            GEditor->RedoTransaction();
            break;
        case 8:
            Check(TreeTemplate()->Mobility == EComponentMobility::Movable, TEXT("Redo repair"));
            Compile(BP.Get());
            break;
        case 9:
            FrameBP();
            Check(Select(), TEXT("Reselect after compile"));
            break;
        case 10:
            Check(Press(TEXT("适配并预览")), TEXT("Run adapt"));
            break;
        case 11:
            CheckPose(Preview());
            break;
        case 12:
            Snap("BP_Half");
            if (Preview())
                Last = Preview();
            {
                auto *Property = FindFProperty<FProperty>(UStaticMeshComponent::StaticClass(), "StaticMesh");
                TreeTemplate()->Modify();
                TreeTemplate()->PreEditChange(Property);
                TreeTemplate()->SetStaticMesh(Other.Get());
                FPropertyChangedEvent E(Property);
                TreeTemplate()->PostEditChangeProperty(E);
                Compile(BP.Get());
            }
            break;
        case 13:
            Tool()->UpdatePreviewActor(BP.Get(), true);
            Check(!Last.IsValid() || !Last.Pin()->Active(), TEXT("Compile clears preview"));
            FrameBP();
            Check(Select(), TEXT("Rebuilt panel"));
            break;
        case 14: {
            auto P = Preview();
            if (!P)
            {
                Check(false, TEXT("Preview available"));
                break;
            }
            auto G = FInteractionGeometry::Resolve(P->Resolve(), NAME_None);
            UE_LOG(LogTemp, Display, TEXT("GIS_REPLACE template=%s actor=%s size=%g"),
                   *GetNameSafe(TreeTemplate()->GetStaticMesh()),
                   G.Mesh.IsValid() ? *GetNameSafe(G.Mesh->GetStaticMesh()) : TEXT("missing"), G.Size.Z);
            Check(G.Mesh.IsValid() && G.Mesh->GetStaticMesh() == Other.Get() &&
                      FMath::Abs(G.Size.Z - Other->GetBoundingBox().GetSize().Z) < 1,
                  TEXT("Replacement height"));
            Snap("BP_Changed");
            Check(Press(TEXT("适配并预览")), TEXT("Center adapt"));
            break;
        }
        case 15:
            CheckPose(Preview());
            break;
        case 16:
            Snap("BP_CenterHalf");
            Check(Press(TEXT("停止并恢复")), TEXT("Restore"));
            Tools()->CloseAllEditorsForAsset(BP.Get());
            break;
        case 17: {
            Child.Reset(MakeBP(ChildPath, BP->GeneratedClass));
            auto *Inherit = Cast<FComp>(Child->GetInheritableComponentHandler(true)->CreateOverridenComponentTemplate(
                FComponentKey(Node(BP.Get()))));
            Inspect(Inherit);
            Check(Set(Inherit, 72, "Burn.HeightPercent"), TEXT("Child anchor field"));
            auto P = FPreview::For(Inherit);
            auto H = P ? P->Handles.FindRef("Burn.Anchor").Pin() : nullptr;
            Check(H && H->SetValue(uint8(EGroveAnchor::Height)) == FPropertyAccess::Success,
                  TEXT("Child anchor mode"));
            Inspect(nullptr);
            Compile(Child.Get());
            Inspect(C());
            Check(Set(C(), 8, "Burn.Duration"), TEXT("Change parent duration"));
            Inspect(nullptr);
            Panel.Reset();
            Compile(BP.Get());
            Compile(Child.Get());
            break;
        }
        case 18: {
            auto *W = UEditorLoadingAndSavingUtils::NewBlankMap(false);
            W->GetWorldSettings()->DefaultGameMode = AGameModeBase::StaticClass();
            W->SpawnActor<APlayerStart>(FVector(250, -1210, 570), FRotator(-16, 90, 0));
            W->SpawnActor<ASkyAtmosphere>();
            for (float Yaw : {-45.f, 145.f})
            {
                auto *Light = W->SpawnActor<ADirectionalLight>();
                Light->SetActorRotation(FRotator(-42, Yaw, 0));
                auto *L = CastChecked<UDirectionalLightComponent>(Light->GetLightComponent());
                L->SetMobility(EComponentMobility::Movable);
                L->SetCastShadows(Yaw < 0);
                L->SetIntensity(Yaw < 0 ? 4 : 1.6f);
                L->SetAtmosphereSunLight(Yaw < 0);
            }
            auto *Floor = W->SpawnActor<AStaticMeshActor>(FVector(250, 0, -51), FRotator::ZeroRotator);
            Floor->GetStaticMeshComponent()->SetStaticMesh(
                LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
            Floor->SetActorScale3D(FVector(35, 25, 1));
            auto *A = W->SpawnActor<AStaticMeshActor>();
            A->Tags.Add("Workshop3");
            A->SetActorLabel(TEXT("01 Imported Pine"));
            A->GetStaticMeshComponent()->SetStaticMesh(Mesh.Get());
            Plain = A;
            GEditor->SelectNone(false, true);
            GEditor->SelectActor(A, true, true);
            if (auto *V = GCurrentLevelEditingViewportClient)
            {
                V->SetViewLocation(FVector(250, -1210, 570));
                V->SetViewRotation(FRotator(-16, 90, 0));
                V->SetRealtime(true);
            }
            break;
        }
        case 19: {
            Snap("Level_Imported");
            auto *Value = NewObject<FComp>(Plain.Get(), "Interaction", RF_Transactional);
            Plain->AddInstanceComponent(Value);
            Value->RegisterComponent();
            FocusPlain();
            break;
        }
        case 20: {
            Snap("Level_Empty");
            auto P = Level();
            Check(P && P->Resolve() == Plain.Get(), TEXT("Native level details"));
            if (P)
                P->Add(UBurnBehavior::StaticClass());
            break;
        }
        case 21: {
            auto P = Level();
            Check(P && P->Find("Burn") && At(3)->GetRules().IsEmpty(), TEXT("Burn only, missing rules"));
            if (P)
                P->Add(UCollapseBehavior::StaticClass());
            break;
        }
        case 22:
            Snap("Level_Missing");
            Check(ClickLevel(TEXT("补齐规则")), TEXT("Fill rules"));
            break;
        case 23: {
            Check(At(3)->GetRules().Num() == 2 && At(3)->CheckRules().IsEmpty(), TEXT("two inputs"));
            Snap("Level_Local");
            // Keep the locally authored example as a separate, visible Actor.
            auto *W = Plain->GetWorld();
            auto *A = W->SpawnActor<AStaticMeshActor>(FVector(-1000, 0, 0), FRotator::ZeroRotator);
            A->GetStaticMeshComponent()->SetStaticMesh(Mesh.Get());
            A->GetRootComponent()->SetMobility(EComponentMobility::Movable);
            auto *Local = NewObject<FComp>(A, "Interaction", RF_Transactional);
            A->AddInstanceComponent(Local);
            Local->RegisterComponent();
            auto *D = NewObject<UInteractionDefinition>();
            At(3)->CopyTo(D);
            for (auto &B : D->Behaviors)
                Local->Behaviors.Add(DuplicateObject<UInteractionBehavior>(B, Local));
            Local->Rules = D->Rules;
            A->SetActorLabel(TEXT("04 Local Burn and Collapse"));
            break;
        }
        case 24:
            Check(ClickLevel(TEXT("树木预设")), TEXT("Preset on the same locally configured component"));
            Step = 109;
            break;
        case 110:
            Check(At(3)->CheckRules().IsEmpty() && At(3)->Definition == DA.Get() &&
                      At(3)->GetBehaviors().Num() == DA->Behaviors.Num() && At(3)->GetRules().Num() == 2,
                  TEXT("Keep local rules and coalesce preset IDs"));
            GEditor->UndoTransaction();
            break;
        case 111:
            Check(!At(3)->Definition && At(3)->GetBehaviors().Num() == 2 && At(3)->CheckRules().IsEmpty(),
                  TEXT("Undo restores local authorship"));
            GEditor->RedoTransaction();
            break;
        case 112:
            Check(At(3)->Definition == DA.Get() && At(3)->CheckRules().IsEmpty() &&
                      ClickLevel(TEXT("恢复整组规则")), TEXT("Redo and explicitly adopt preset rules"));
            break;
        case 113:
            Check(At(3)->GetRules().Num() == 5 && ClickLevel(TEXT("恢复 Burn")), TEXT("Restore first item"));
            break;
        case 114:
            Check(ClickLevel(TEXT("恢复 Collapse")), TEXT("Restore second item"));
            break;
        case 115:
            Check(At(3)->CheckRules().IsEmpty() && At(3)->GetRules().Num() == 5 &&
                      (!At(3)->OwnLayer() || At(3)->OwnLayer()->Items.IsEmpty()), TEXT("Clean preset restored"));
            UE_LOG(LogTemp, Display, TEXT("GIS_PRESET_SWITCH bp=1 level=1 undo=1 redo=1"));
            Step = 24;
            break;
        case 25:
            Snap("Level_Static");
            Check(At(3)->Definition == DA.Get() && ClickLevel(TEXT("设为可动")), TEXT("Repair level"));
            break;
        case 26:
            Check(Plain->GetRootComponent()->Mobility == EComponentMobility::Movable, TEXT("Instance repaired"));
            GEditor->UndoTransaction();
            break;
        case 27:
            Check(Plain->GetRootComponent()->Mobility == EComponentMobility::Static, TEXT("Instance undo"));
            GEditor->RedoTransaction();
            break;
        case 28:
            Check(Plain->GetRootComponent()->Mobility == EComponentMobility::Movable, TEXT("Instance redo"));
            FocusPlain();
            break;
        case 29:
            Check(ClickLevel(TEXT("适配并预览")), TEXT("Plain adapt"));
            break;
        case 30:
            CheckPose(Level());
            break;
        case 31:
            Snap("Level_Half");
            Check(ClickLevel(TEXT("停止并恢复")), TEXT("Plain stop"));
            break;
        case 32: {
            auto *W = Plain->GetWorld();
            for (int I : {1, 2})
            {
                auto *A = W->SpawnActor<AActor>(I == 1 ? BP->GeneratedClass.Get() : Child->GeneratedClass.Get(),
                                                FVector(900, 600 * (I - 1), -Other->GetBoundingBox().Min.Z),
                                                FRotator::ZeroRotator);
                A->Tags.Add(*FString::Printf(TEXT("Workshop%d"), I));
                A->SetActorLabel(I == 1 ? TEXT("02 Center Pivot") : TEXT("03 Child Height"));
                if (I == 2)
                {
                    A->SetActorScale3D(FVector(1.2, .9, 4));
                    A->SetActorLocation(FVector(1000, 650, -4 * Other->GetBoundingBox().Min.Z));
                }
            }
            FString Adapter;
            if (FParse::Value(FCommandLine::Get(), TEXT("GroveAdapter="), Adapter))
            {
                auto *Type = LoadClass<AActor>(nullptr, *Adapter);
                Check(Type && W->SpawnActor<AActor>(Type), TEXT("Interactive example"));
            }
            SelectLevel(1);
            break;
        }
        case 33: {
            auto P = FPreview::For(At(1));
            auto H = P ? P->Handles.FindRef("Collapse.AutoLength").Pin() : nullptr;
            Check(H && H->SetValue(false) == FPropertyAccess::Success && Set(At(1), 650, "Collapse.Length"),
                  TEXT("Manual one instance"));
            break;
        }
        case 34:
            SelectLevel(1);
            break;
        case 35: {
            Snap("Level_Manual");
            Check(Restore(At(1), "Collapse.AutoLength") && Restore(At(1), "Collapse.Length"),
                  TEXT("Restore automatic"));
            break;
        }
        case 36: {
            bool Inherited = false;
            for (auto &B : At(2)->GetBehaviors())
                if (auto *Fire = Cast<UBurnBehavior>(B))
                    Inherited =
                        Fire->Anchor == EGroveAnchor::Height && Fire->HeightPercent == 72 && Fire->Duration == 8;
            Check(Inherited, TEXT("Parent duration and child anchor"));
            Check(!DA->GetPackage()->IsDirty() && !Mesh->GetPackage()->IsDirty(), TEXT("Resources unchanged"));
            if (Write && Good)
            {
                Check(Save(BP.Get()) && Save(Child.Get()), TEXT("Persist BP"));
                Check(UEditorLoadingAndSavingUtils::SaveMap(Plain->GetWorld(), MapPath), TEXT("Persist level"));
            }
            FocusPlain();
            break;
        }
        case 37: {
            auto P = Level();
            if (P)
            {
                P->Burn("Burn");
                P->Play("Collapse");
                P->Scrub(.5);
                P->Stop();
            }
            Check(P && !P->Active() && !Plain->IsTemporarilyHiddenInEditor() &&
                      (!Write || !Plain->GetPackage()->IsDirty()),
                  TEXT("Clean preview"));
            if (Legacy.IsValid())
                Check(Choose(At(3), Legacy.Get()), TEXT("Choose 1.1 tree without editing it"));
            break;
        }
        case 38: {
            if (Legacy.IsValid())
            {
                auto P = Level();
                auto *Fall = P ? Cast<UCollapseBehavior>(P->Find("Collapse")) : nullptr;
                Check(Fall && !Fall->AutoLength && Fall->Length == 500 && ClickLevel(TEXT("适配并预览")),
                      TEXT("1.1 remains manual until click"));
            }
            break;
        }
        case 39: {
            if (Legacy.IsValid())
            {
                auto P = Level();
                auto *Fall = P ? Cast<UCollapseBehavior>(P->Find("Collapse")) : nullptr;
                Check(Fall && Fall->AutoLength && Fall->Length == 500 && !Legacy->GetPackage()->IsDirty() &&
                          P->Active(),
                      TEXT("Local migration preserves shared manual value"));
                if (P)
                    P->Stop();
            }
            UE_LOG(LogTemp, Display, TEXT("GIS_MODELS write=%d frames=%d"), Write, Frame);
            break;
        }
        case 40: {
            // Use unsaved blueprints so the destructive negative tests never touch the range.
            const FString Path = BPPath + TEXT("_ReadOnly_") + FGuid::NewGuid().ToString().Left(8);
            Child.Reset();
            BP.Reset(MakeBP(Path, AActor::StaticClass()));
            auto *SCS = BP->SimpleConstructionScript.Get();
            SCS->AddNode(SCS->CreateNode(UStaticMeshComponent::StaticClass(), "ParentMesh"));
            TreeTemplate()->SetStaticMesh(Mesh.Get());
            TreeTemplate()->SetMobility(EComponentMobility::Static);
            Compile(BP.Get());
            Parent.Reset(BP.Get());
            BP.Reset(MakeBP(Path + TEXT("_Child"), Parent->GeneratedClass));
            SCS = BP->SimpleConstructionScript.Get();
            SCS->AddNode(SCS->CreateNode(FComp::StaticClass(), "Interaction"));
            Compile(BP.Get());
            Check(Tools()->OpenEditorForAsset(BP.Get()), TEXT("Open child with inherited static mesh"));
            Next = Now + 2;
            break;
        }
        case 41:
            Check(Select(), TEXT("Select local Interaction on child"));
            break;
        case 42:
            Check(Press(TEXT("树木预设")), TEXT("Apply preset on child"));
            break;
        case 43: {
            auto P = Preview();
            auto G = FInteractionGeometry::Resolve(P ? P->Resolve() : nullptr, NAME_None);
            Check(G.Mesh.IsValid() && G.Fixed.Num() == 1 && Tool() &&
                      HasText(Tool()->GetInspector(), TEXT("继承只读")),
                  TEXT("Inherited mesh warning in Slate"));
            Snap("BP_ReadOnly");
            Check(P && Press(TEXT("设为可动")) && P->Message.Contains(TEXT("父蓝图")) &&
                      G.Mesh.IsValid() && G.Mesh->Mobility == EComponentMobility::Static,
                  TEXT("Repair refuses inherited components"));
            if (Good)
                G.Mesh->SetStaticMesh(nullptr);
            break;
        }
        case 44: {
            auto P = Preview();
            Check(Tool() && HasText(Tool()->GetInspector(), TEXT("缺少普通静态网格")) &&
                      Press(TEXT("适配并预览")) && P && !P->Active() && P->Message.Contains(TEXT("指定模型")),
                  TEXT("Empty model diagnostic and safe preview refusal"));
            Snap("BP_NoMesh");
            if (Good)
            {
                UE_LOG(LogTemp, Display, TEXT("GIS_MODEL_DIAGNOSTICS readonly=1 no_mesh=1"));
                Tools()->CloseAllEditorsForAsset(BP.Get());
            }
            break;
        }
        default:
            return true;
        }
        if (!Good)
        {
            Snap("Failed");
            return true;
        }
        ++Step;
        return false;
    }
};
} // namespace GroveWorkshop
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveModels, "GroveInteraction.Models",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGroveModels::RunTest(const FString &)
{
    auto Walk = MakeShared<GroveWorkshop::FModels>();
    if (!FParse::Param(FCommandLine::Get(), TEXT("unattended")) || !Walk->Start())
    {
        AddError(TEXT("Requires separate unattended editor, two model paths, output and preset"));
        return false;
    }
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Walk] { return Walk->WalkModels(*this); }));
    return true;
}
