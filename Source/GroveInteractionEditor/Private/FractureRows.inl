// The asset belongs to the selected component. A shared gameplay preset is never rewritten.
void FractureRows(IDetailCategoryBuilder &Category, FSession S, FUtilities Tools,
                  TSharedRef<IPropertyHandle> Handle, TSharedRef<IPropertyHandle> Contact)
{
    S->Handles.Add(TEXT("Fracture"), Handle);
    S->Handles.Add(TEXT("GroundContactMaterial"), Contact);
    Category.AddProperty(Handle)
        .DisplayName(Label(TEXT("原模碎块")))
        .ToolTip(Label(TEXT("选配。模型匹配且预算充足时使用预切碎块，其余情况使用表现轨道中的通用碎片。")));
    Category.AddProperty(Contact)
        .DisplayName(Label(TEXT("静止接触阴影")))
        .ToolTip(Label(TEXT("选配。使用 M_GI_Seat 在完整物体底部生成接触阴影。需要匹配的预切和接收贴花的地面。")));
    auto Library = SNew(SWrapBox).UseAllottedSize(true);
    Library->AddSlot().Padding(2)[SNew(SComboButton)
        .ButtonContent()[SNew(STextBlock).Text(Label(TEXT("查找已有碎块")))]
        .ToolTipText(Label(TEXT("按当前模型查找引用它的预切资产。选择后再次校验原模型，未选择时不加载碎块网格。")))
        .OnGetMenuContent_Lambda([S, Tools, Handle] {
            FMenuBuilder Menu(true, nullptr);
            auto *Body = S->Source.IsValid() ? Model(S).Mesh.Get() : nullptr;
            UStaticMesh *Shape = Body ? Body->GetStaticMesh().Get() : nullptr;
            const auto Candidates = UGroveFractureTools::FindPatterns(Shape);
            if (Candidates.IsEmpty())
                Menu.AddWidget(SNew(STextBlock).Text(Label(Shape
                    ? TEXT("没有找到匹配项。可新建预切或沿接缝拆分。")
                    : TEXT("请先选择模型。"))), FText::GetEmpty());
            for (const auto &Path : Candidates)
            {
                Menu.AddMenuEntry(Label(Path.GetAssetName()), Label(Path.GetLongPackageName()), FSlateIcon(),
                    FUIAction(FExecuteAction::CreateLambda([S, Tools, Handle, Path] {
                        if (!S->Source.IsValid() || !Handle->IsValidHandle() || !GEditor || GEditor->PlayWorld)
                            return;
                        auto *Asset = Cast<UGroveFracturePattern>(Path.TryLoad());
                        auto *Current = S->Source.IsValid() ? Model(S).Mesh.Get() : nullptr;
                        if (!IsValid(Asset) || !Current || !Handle->IsValidHandle() || !Asset->Fits(Current->GetStaticMesh()))
                        {
                            S->Message = TEXT("碎块不再匹配当前模型。原有设置保持不变。");
                            return;
                        }
                        S->Stop();
                        FScopedTransaction Change(Label(TEXT("选择已有原模碎块")));
                        if (Handle->SetValue(Asset) == FPropertyAccess::Success)
                            Redraw(Tools);
                        else
                            Change.Cancel();
                    })));
            }
            return Menu.MakeWidget();
        })];
    Library->AddSlot().Padding(2)[Action(TEXT("使用内置接触阴影"), [S, Tools, Contact] {
        if (!S->Source.IsValid() || !Contact->IsValidHandle() || !GEditor || GEditor->PlayWorld)
            return;
        auto *Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/GroveInteraction/Presentation/Materials/M_GI_Seat"));
        if (!IsValid(Material) || !S->Source.IsValid() || !Contact->IsValidHandle())
            return;
        S->Stop();
        FScopedTransaction Change(Label(TEXT("绑定静止接触阴影")));
        if (Contact->SetValue(Material) == FPropertyAccess::Success)
            Redraw(Tools);
        else
            Change.Cancel();
    }, TEXT("只改当前组件。使用属性的重置按钮可取消。"))];
    Category.AddCustomRow(Label(TEXT("匹配 静止 接触阴影"))).WholeRowContent()[Library];
    auto Count = MakeShared<int32>(16);
    auto Seed = MakeShared<int32>(137);
    auto Relief = MakeShared<int32>(72);
    auto Heat = MakeShared<bool>(true);
    auto Resolution = MakeShared<int32>(128);
    if (const auto *Previous = S->Source->Fracture.Get())
    {
        *Count = FMath::Clamp(Previous->Fragments.Num(), 2, 48);
        if (Previous->AssemblyShells == 0)
        {
            *Seed = Previous->BakeSeed;
            *Relief = FMath::Clamp(Previous->BakeRelief, 0, 100);
            if (Previous->SeamEdges)
                *Resolution = FMath::Clamp(Previous->SeamGrid.GetMax(), 32, 192);
        }
    }
    auto Bar = SNew(SWrapBox).UseAllottedSize(true);
    auto Entry = [&](const TCHAR *Caption, TSharedRef<int32> Value, int32 Low, int32 High) {
        Bar->AddSlot().Padding(3, 5)[SNew(STextBlock).Text(Label(Caption))];
        Bar->AddSlot().Padding(2)[SNew(SNumericEntryBox<int32>)
            .AllowSpin(true).MinValue(Low).MaxValue(High).MinDesiredValueWidth(51)
            .Value_Lambda([Value] { return TOptional<int32>(*Value); })
            .OnValueChanged_Lambda([Value](int32 V) { *Value = V; })];
    };
    Entry(TEXT("块数"), Count, 2, 48);
    Entry(TEXT("种子"), Seed, 0, 999999);
    Entry(TEXT("断面起伏"), Relief, 0, 100);
    Bar->AddSlot().Padding(3, 5)[SNew(SCheckBox)
        .IsChecked_Lambda([Heat] { return *Heat ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
        .OnCheckStateChanged_Lambda([Heat](ECheckBoxState State) { *Heat = State == ECheckBoxState::Checked; })
        .ToolTipText(Label(TEXT("为热冲击烘焙实际断边。关闭可节省纹理内存。沿接缝拆分忽略此项。")))
        [SNew(STextBlock).Text(Label(TEXT("热裂纹")))]];
    Entry(TEXT("最长边"), Resolution, 32, 192);
    auto Create = [S, Tools, Handle, Count, Seed, Relief, Heat, Resolution](bool BySeam) {
        if (!S->Source.IsValid() || !Handle->IsValidHandle() || !GEditor || GEditor->PlayWorld)
            return;
        S->Stop();
        auto Geometry = Model(S);
        auto *Part = Geometry.Mesh.Get();
        TStrongObjectPtr<UStaticMesh> Shape(Part ? Part->GetStaticMesh().Get() : nullptr);
        if (!Shape.IsValid() || !Geometry.Error.IsEmpty())
        {
            S->Message = Geometry.Error.IsEmpty() ? TEXT("请先指定静态网格。") : Geometry.Error;
            return;
        }
        FText Report;
        TArray<int32> Groups;
        if (BySeam)
        {
            Groups = UGroveFractureTools::GroupAssembly(Shape.Get(), *Count, Report);
            if (Groups.IsEmpty())
            {
                S->Message = Report.ToString();
                return;
            }
        }
        FSaveAssetDialogConfig Dialog;
        Dialog.DialogTitleOverride = Label(TEXT("创建碎块资产 · 原网格保持不变"));
        Dialog.DefaultPath = TEXT("/Game");
        Dialog.DefaultAssetName = FString(BySeam ? TEXT("DA_Assembly_") : TEXT("DA_Fracture_")) + Shape->GetName();
        Dialog.ExistingAssetPolicy = ESaveAssetDialogExistingAssetPolicy::Disallow;
        const auto Path = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser")
                              .Get().CreateModalSaveAssetDialog(Dialog);
        if (Path.IsEmpty() || !S->Source.IsValid() || !Handle->IsValidHandle())
            return;
        const auto Package = FPackageName::ObjectPathToPackageName(Path);
        auto *Asset = BySeam ? UGroveFractureTools::BakeAssembly(Shape.Get(), Package, Groups, Report, {})
                             : UGroveFractureTools::Bake(Shape.Get(), Package, *Count, Report, nullptr, *Seed, *Relief,
                                                         *Heat ? *Resolution : 0);
        S->Message = Report.ToString();
        if (!Asset)
            return;
        if (S->Source.IsValid() && Handle->IsValidHandle() && !GEditor->PlayWorld &&
            Geometry.Mesh.IsValid() && Geometry.Mesh->GetStaticMesh() == Shape.Get())
        {
            FScopedTransaction Change(Label(TEXT("绑定原模碎块")));
            if (Handle->SetValue(Asset) == FPropertyAccess::Success)
                Redraw(Tools);
            else
                Change.Cancel();
        }
        GEditor->SyncBrowserToObjects(TArray<UObject *>{Asset});
    };
    Bar->AddSlot().Padding(2)[Action(TEXT("预切并应用…"), [Create] { Create(false); },
        TEXT("在新资产中生成沃罗诺伊碎块。需要封闭的 LOD0。切面使用岩石材质，外表保留材质槽和 UV。完成后请保存新资产。"))];
    Bar->AddSlot().Padding(2)[Action(TEXT("沿接缝拆分…"), [Create] { Create(true); },
        TEXT("按 LOD0 中已分开的部件拆分。块数为上限，相近部件自动归组，薄片随最近的实体移动。忽略种子和起伏。完成后请保存新资产。"))];
    Bar->AddSlot().Padding(2)[Action(TEXT("预览碎裂"), [S] {
        if (auto *Break = FirstModelBehavior<UBreakBehavior>(S))
        {
            TArray<FName> Plan{Break->BehaviorId};
            if (auto *Gather = FirstModelBehavior<URegenerateBehavior>(S))
                Plan.Add(Gather->BehaviorId);
            S->PreviewPlan(MoveTemp(Plan));
        }
        else if (auto *Blast = FirstModelBehavior<UExplodeBehavior>(S))
            S->PreviewPlan({Blast->BehaviorId});
    }, TEXT("用临时副本演示破坏和已有的再生行为，或单独演示爆炸。"))];
    Category.AddCustomRow(Label(TEXT("预切 碎块 种子"))).WholeRowContent()[Bar];
    if (const auto *Blast = FirstModelBehavior<UExplodeBehavior>(S); Blast && !Blast->UseFracture)
        Category.AddCustomRow(Label(TEXT("爆炸碎块"))).WholeRowContent()[
            SNew(STextBlock).AutoWrapText(true).Text(Label(TEXT("爆炸仍使用通用碎片。启用爆炸行为中的 Use Fracture 后，全细节档将优先使用原模碎块。")))];
    if (const auto *Asset = S->Source->Fracture.Get())
    {
        const auto *Part = Model(S).Mesh.Get();
        const bool Matches = Part && Asset->Fits(Part->GetStaticMesh());
        FString Status = Matches
            ? FString::Printf(TEXT("%d 块   ·   %s"), Asset->Fragments.Num(), *Asset->GetName())
            : TEXT("碎块与所选网格不匹配，运行时使用通用碎片。");
        if (Matches && Asset->SeamEdges)
            Status += FString::Printf(TEXT("   ·   断纹 %d × %d × %d"), Asset->SeamGrid.X, Asset->SeamGrid.Y, Asset->SeamGrid.Z);
        if (Matches && Asset->AssemblyShells)
            Status += FString::Printf(TEXT("   ·   原始部件 %d 个   ·   附件 %d 个"), Asset->AssemblyShells, Asset->OpenAccessories);
        Category.AddCustomRow(Label(TEXT("碎块检查"))).WholeRowContent()[
            SNew(STextBlock).AutoWrapText(true).Text(Label(Status))
            .ColorAndOpacity(Matches ? FLinearColor(.44f,.86f,.71f) : FLinearColor(1.f,.73f,.32f))];
    }
}
