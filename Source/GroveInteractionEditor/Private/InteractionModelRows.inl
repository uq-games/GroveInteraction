// Included inside InteractionDetails' private namespace to share its transaction and field-mask writers.
template <class T> T *FirstModelBehavior(FSession S)
{
    for (auto &B : S->View->Behaviors)
        if (auto *Item = Cast<T>(B))
            return Item;
    return nullptr;
}
FInteractionGeometry Model(FSession S)
{
    return FInteractionGeometry::Resolve(S->Resolve(), S->Source.IsValid() ? S->Source->MeshComponent : NAME_None,
                                         FirstModelBehavior<UCollapseBehavior>(S),
                                         FirstModelBehavior<UBurnBehavior>(S));
}

TArray<FInteractionRule> MissingInputs(FSession S)
{
    TArray<FInteractionRule> Rows;
    auto *Burn = FirstModelBehavior<UBurnBehavior>(S);
    auto *Fall = FirstModelBehavior<UCollapseBehavior>(S);
    // Deliberate Heat-only or fuse recipes must not gain an extra ignition route.
    if (Burn && !Fall && S->View->Rules.ContainsByPredicate([&](const auto &R) {
        return R.Actions.Contains(Burn->BehaviorId) || R.BehaviorId==Burn->BehaviorId;
    })) Burn=nullptr;
    auto Missing = [&](FGameplayTag Tag, UInteractionBehavior *B) {
        return B && !S->View->Rules.ContainsByPredicate([&](const auto &R) {
            return R.Trigger == Tag && (R.Actions.Contains(B->BehaviorId) || R.BehaviorId == B->BehaviorId);
        });
    };
    if (Missing(GroveTags::Fire, Burn))
    {
        auto &R = Rows.AddDefaulted_GetRef();
        R.Trigger = GroveTags::Fire;
        R.Actions.Add(Burn->BehaviorId);
    }
    const bool Fire = Missing(GroveTags::FireImpact, Burn), Down = Missing(GroveTags::FireImpact, Fall);
    if (Fire || Down)
    {
        auto &R = Rows.AddDefaulted_GetRef();
        R.Trigger = GroveTags::FireImpact;
        R.MinimumStrength = 30;
        if (Fire)
            R.Actions.Add(Burn->BehaviorId);
        if (Down)
            R.Actions.Add(Fall->BehaviorId);
    }
    for(auto& B:S->View->Behaviors){
        if(!B || B==Burn || B==Fall || S->View->Rules.ContainsByPredicate([&](auto& R){return R.Actions.Contains(B->BehaviorId)||R.BehaviorId==B->BehaviorId;}))continue;
        FGameplayTag Tag=GroveTags::Impact;float Min=30;
        if(B->IsA<UFreezeBehavior>()){Tag=GroveTags::Ice;Min=0;}
        else if(auto* Clear=Cast<UExtinguishBehavior>(B)){
            Tag=Clear->AreaTarget.IsNone()?GroveTags::Water.GetTag():GroveTags::WaterGround.GetTag();Min=0;}
        else if(B->IsA<UBurnBehavior>()||B->IsA<UExplodeBehavior>()){Tag=GroveTags::Fire;Min=0;}
        else if(B->IsA<UAreaEffectBehavior>()||B->IsA<UCollapseBehavior>())Tag=GroveTags::FireImpact;
        else if(B->IsA<URegenerateBehavior>()){Tag=GroveTags::Heat;Min=0;}
        auto& R=Rows.AddDefaulted_GetRef();R.Trigger=Tag;R.MinimumStrength=Min;R.Actions.Add(B->BehaviorId);
        if(B->IsA<URegenerateBehavior>())R.Required.AddTag(GroveTags::Broken);
    }
    return Rows;
}

USceneComponent *EditablePart(UInteractionComponent *C, USceneComponent *Part)
{
    if (!C || !Part)
        return nullptr;
    if (!C->IsTemplate())
        return Part->GetOwner() == C->GetOwner() ? Part : nullptr;
    auto *Class = C->GetTypedOuter<UBlueprintGeneratedClass>();
    if (!Class || !Class->SimpleConstructionScript)
        return nullptr;
    for (auto *N : Class->SimpleConstructionScript->GetAllNodes())
        if (N && N->GetVariableName() == Part->GetFName())
            return Cast<USceneComponent>(N->ComponentTemplate);
    return nullptr;
}
void FixModel(FSession S, FUtilities Tools)
{
    S->Stop();
    auto *C = S->Source.Get();
    auto G = Model(S);
    if (!C || !G.Conflict.IsEmpty() || !G.Error.IsEmpty() || G.Fixed.IsEmpty())
    {
        S->Message = G.Problem();
        return;
    }
    TArray<USceneComponent *> Parts;
    for (auto W : G.Fixed)
    {
        auto *EditPart = EditablePart(C, W.Get());
        if (!EditPart)
        {
            S->Message = TEXT("继承或构造脚本组件只读，请打开定义它的父蓝图修改。");
            return;
        }
        Parts.Add(EditPart);
    }
    FScopedTransaction Tx(Label(TEXT("交互 · 设为可动")));
    auto *Class = C->GetTypedOuter<UBlueprintGeneratedClass>();
    auto *BP = Class ? Cast<UBlueprint>(Class->ClassGeneratedBy) : nullptr;
    if (BP)
        BP->Modify();
    else if (auto *A = C->GetOwner())
        A->Modify();
    for (auto *Part : Parts)
    {
        Part->SetFlags(RF_Transactional);
        Part->Modify();
    }
    for (auto *Part : Parts)
        Part->SetMobility(EComponentMobility::Movable);
    if (BP)
    {
        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
        // Let Slate finish dispatching the click before reconstruction invalidates the inspector.
        FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateLambda([Weak = TWeakObjectPtr<UBlueprint>(BP)](float) {
                if (auto *Asset = Weak.Get())
                    if (auto *Editor =
                            GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->FindEditorForAsset(Asset, false);
                        Editor && Editor->GetEditorName() == "BlueprintEditor")
                        static_cast<FBlueprintEditor *>(Editor)->UpdatePreviewActor(Asset, true);
                return false;
            }));
    }
    Redraw(Tools);
}

FString ModelSummary(FSession S)
{
    if (!S->Source.IsValid())
        return {};
    auto G = Model(S);
    if (!G.Error.IsEmpty())
        return G.Error;
    auto *Mesh = G.Mesh.Get();
    FString Info =
        FString::Printf(TEXT("%s → %s · 高 %.1f 宽 %.1f cm · 树脚偏移 %s"),
                        S->Source->MeshComponent.IsNone() ? TEXT("自动") : TEXT("手选"), *Mesh->GetName(), G.Size.Z,
                        FMath::Max(G.Size.X, G.Size.Y), *(G.Bottom - G.Initial.GetLocation()).ToCompactString());
    if (auto *F = FirstModelBehavior<UCollapseBehavior>(S))
    {
        const auto Dir = F->ResolveDirection(G.Initial, S->Input(Mesh->GetOwner()));
        const auto Plan = G.SolveFall(*F, Dir);
        const auto Tip = Plan.Tip;
        Info += FString::Printf(TEXT("\n%s %.1f cm · 枢轴 %s · 落点 %s · 整体转动"),
                                F->AutoLength ? TEXT("自动") : TEXT("手动"), FVector::Dist2D(G.Start(*F), Tip),
                                *G.Pivot.ToCompactString(), *Tip.ToCompactString());
        if (!F->AutoLength)
            Info += TEXT("（从 Actor 原点计算，可能偏离树梢）");
        else if (F->TerrainRadius > 0)
            Info += FString::Printf(TEXT("\n地面支撑 %d / 7 · 倒伏角 %.1f°"), Plan.Samples, Plan.Angle);
    }
    if (auto *B = FirstModelBehavior<UBurnBehavior>(S))
    {
        if (B->BurnFX || B->Style || B->Presentation==EGrovePresentation::Auto)
            Info += FString::Printf(TEXT("\n火焰 %s × %.2f"), *G.Flame.ToCompactString(), G.Scale);
        else
            Info += TEXT("\n未选 Niagara，仅有逻辑。");
    }
    if (Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision ||
        Mesh->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block)
        Info += TEXT(" 未阻挡 Visibility，可直接调用 Interact。");
    return Info + G.Warning;
}

// Both preset entry points must validate before the property handle changes an archetype.
bool CanApplyPreset(FSession S, const UInteractionDefinition *Preset)
{
    auto *C = S->Source.Get();
    if (!C)
        return false;
    S->Message.Reset();
    if (!Preset)
        return true;
    for (const auto *Layer : C->Layers())
        for (const auto &Patch : Layer->Items)
            if (Patch.Added && !Patch.Removed && Patch.Value)
                for (const auto &Item : Preset->Behaviors)
                    if (Item && Item->BehaviorId == Patch.Id && Item->GetClass() != Patch.Value->GetClass())
                    {
                        S->Message = Patch.Id.ToString() +
                            TEXT(" 与预设行为类型不同，未切换预设。请先在新增该行为的层级改名并检查规则。 ");
                        return false;
                    }
    return true;
}

void ModelRows(IDetailCategoryBuilder &Category, FSession S, FUtilities Tools, TSharedRef<IPropertyHandle> MeshHandle)
{
    const auto *Fall = FirstModelBehavior<UCollapseBehavior>(S);
    const auto *Burn = FirstModelBehavior<UBurnBehavior>(S);
    auto Bar = SNew(SWrapBox).UseAllottedSize(true);
    Bar->AddSlot().Padding(1)[Action(
        TEXT("树木预设"),
        [S] {
            auto *D =
                LoadObject<UInteractionDefinition>(nullptr, TEXT("/GroveInteraction/Tree/DA_AutoTree.DA_AutoTree"));
            if (!D)
            {
                S->Message = TEXT("未找到 DA_AutoTree，请安装插件 Content。");
                return;
            }
            if (!CanApplyPreset(S, D))
                return;
            S->Stop();
            S->Definition->SetValue(static_cast<UObject *>(D));
        },
        TEXT("DA_AutoTree · Fire 点燃，FireImpact ≥ 30 点燃并倒塌，落地冲击和火区，Water 灭火。保留本层修改。"))];
    auto Pick = [S, MeshHandle, Tools](FName Name) {
        S->Stop();
        MeshHandle->SetValue(Name);
        Redraw(Tools);
    };
    Bar->AddSlot().Padding(
        1)[SNew(SComboButton)
               .OnGetMenuContent_Lambda([S, Pick] {
                   FMenuBuilder Menu(true, nullptr);
                   for (auto W : Model(S).Choices)
                       if (auto *M = W.Get())
                       {
                           FVector Size = M->GetStaticMesh()->GetBoundingBox().GetSize() * M->GetComponentScale();
                           auto Text = FString::Printf(TEXT("%s · %.0f × %.0f × %.0f cm"),
                                                       *M->GetPathName(M->GetOwner()), Size.X, Size.Y, Size.Z);
                           Menu.AddMenuEntry(
                               Label(Text), Label(M->GetPathName()), FSlateIcon(),
                               FUIAction(FExecuteAction::CreateLambda([Pick, Name = M->GetFName()] { Pick(Name); })));
                       }
                   return Menu.MakeWidget();
               })
               .ButtonContent()[SNew(STextBlock).Text(Label(TEXT("手选网格")))]];
    Bar->AddSlot().Padding(1)[Action(TEXT("恢复自动"), [Pick] { Pick(NAME_None); })];
    if (MeshHandle->CanResetToDefault())
        Bar->AddSlot().Padding(1)[Action(TEXT("继承网格"), [MeshHandle, Tools] {
            MeshHandle->ResetToDefault();
            Redraw(Tools);
        })];
    if (Fall)
    {
        Bar->AddSlot().Padding(1)[Action(
            TEXT("设为可动"), [S, Tools] { FixModel(S, Tools); },
            TEXT("一次事务修复列出的 Static / Stationary 组件，可撤销。"))];
        Bar->AddSlot().Padding(1)[Action(
            TEXT("适配并预览"),
            [S, Tools] {
                auto *F = FirstModelBehavior<UCollapseBehavior>(S);
                auto G = Model(S);
                if (!G.Problem().IsEmpty())
                {
                    S->Message = G.Problem();
                    return;
                }
                if (!F->AutoLength)
                {
                    F->AutoLength = true;
                    WriteField(S, Tools, F->BehaviorId, "AutoLength", EPropertyChangeType::ValueSet);
                }
                if (auto *B = FirstModelBehavior<UBurnBehavior>(S))
                    S->Burn(B->BehaviorId);
                S->Play(F->BehaviorId);
            },
            TEXT("显式切换到自动长度并预览。保留手写数值及枢轴选择。"))];
    }
    if (Fall || Burn)
        Bar->AddSlot().Padding(1)[Action(TEXT("停止并恢复"), [S] { S->Stop(); })];
    Category.AddCustomRow(Label(TEXT("作用网格"))).WholeRowContent()[Bar];

    Category.AddCustomRow(Label(TEXT("模型")))
        .WholeRowContent()[SNew(STextBlock).AutoWrapText(true).Text_Lambda([S] { return Label(ModelSummary(S)); })];
    if (Fall)
        Category.AddCustomRow(Label(TEXT("诊断")))
            .WholeRowContent()
                [SNew(STextBlock).AutoWrapText(true).ColorAndOpacity(FLinearColor(1, .23f, .12f)).Text_Lambda([S] {
                    if (!S->Source.IsValid())
                        return FText();
                    auto G = Model(S);
                    auto Text = G.Problem();
                    for (auto W : G.Fixed)
                        if (!EditablePart(S->Source.Get(), W.Get()))
                        {
                            Text += TEXT(" · 继承只读，请在父蓝图修改");
                            break;
                        }
                    return Label(Text);
                })];
    auto Rows = MissingInputs(S);
    if (!Rows.IsEmpty())
    {
        FString Info = TEXT("缺少触发规则  ");
        for (auto &R : Rows)
        {
            Info += R.Trigger.ToString()+FString::Printf(TEXT(" ≥ %.0f %s → "),R.MinimumStrength,*R.Required.ToStringSimple());
            Info += FString::JoinBy(R.Actions, TEXT(" + "), [](FName Name) { return Name.ToString(); }) + TEXT("  ");
        }
        Category.AddCustomRow(Label(TEXT("补齐规则")))
            .WholeRowContent()[SNew(SVerticalBox) +
                               SVerticalBox::Slot()
                                   .AutoHeight()[SNew(STextBlock).AutoWrapText(true).Text(Label(Info))] +
                               SVerticalBox::Slot().AutoHeight()[Action(TEXT("补齐规则"), [S, Tools] {
                                   Edit(S, Tools, [S](auto *, auto &Layer) {
                                       Layer.Rules = S->View->Rules;
                                       Layer.Rules.Append(MissingInputs(S));
                                       Layer.OwnRules = true;
                                   });
                               })]];
    }
}
