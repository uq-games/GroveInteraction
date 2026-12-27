// Reuse per-field patches; a presentation edit never serializes a live MID or changes the DA.
void ChooseLook(FSession S, FUtilities Tools, FName Id, UInteractionPresentationDefinition *D, EGrovePresentation Mode)
{
    auto *B = S->Find(Id);
    if (!B)
        return;
    S->Stop();
    Edit(S, Tools, [=](UInteractionComponent *C, FInteractionLayer &L) {
        auto *Patch = L.Items.FindByPredicate([&](const auto &P) { return P.Id == Id; });
        if (!Patch)
        {
            Patch = &L.Items.AddDefaulted_GetRef();
            Patch->Id = Id;
        }
        if (!Patch->Value)
            Patch->Value = StoreBehavior(C, B);
        Patch->Value->Modify();
        Patch->Value->Style = D;
        Patch->Value->Presentation = Mode;
        if (!Patch->Added)
        {
            Patch->Fields.AddUnique("Presentation");
            Patch->Fields.AddUnique("Style");
        }
    });
}
void LookRow(IDetailGroup &Group, FSession S, FUtilities Tools, UInteractionBehavior *B)
{
    auto Id = B->BehaviorId;
    auto *D = GroveLook::Profile(B);
    auto Bar = SNew(SWrapBox).UseAllottedSize(true);
    Bar->AddSlot()
        [SNew(SComboButton)
             .ButtonContent()[SNew(STextBlock)
                                  .Text(Label(D ? D->Title + TEXT("  /  ") + D->GetName()
                                              : B->Presentation == EGrovePresentation::Legacy ? TEXT("旧版表现")
                                                                                              : TEXT("静音或未指定")))]
             .OnGetMenuContent_Lambda([S, Tools, Id] {
                 FMenuBuilder Menu(true, nullptr);
                 auto Option = [&](FString Text, UInteractionPresentationDefinition *Style, EGrovePresentation Mode) {
                     Menu.AddMenuEntry(Label(Text), FText(), FSlateIcon(), FUIAction(FExecuteAction::CreateLambda([=] {
                                           ChooseLook(S, Tools, Id, Style, Mode);
                                       })));
                 };
                 Option(TEXT("内置 · 根据类解析"), nullptr, EGrovePresentation::Auto);
                 Option(TEXT("静音 · 仅玩法"), nullptr, EGrovePresentation::Silent);
                 auto &Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
                 TArray<FAssetData> Profiles;
                 Registry.GetAssetsByClass(UInteractionPresentationDefinition::StaticClass()->GetClassPathName(),
                                           Profiles, true);
                 Profiles.Sort([](const FAssetData &L, const FAssetData &R) {
                     return L.PackageName.LexicalLess(R.PackageName);
                 });
                 for (const auto &Asset : Profiles)
                 {
                     if (!Asset.IsValid() || Asset.IsRedirector())
                         continue;
                     const FSoftObjectPath Path = Asset.GetSoftObjectPath();
                     FString DisplayTitle;
                     Asset.GetTagValue(TEXT("Title"), DisplayTitle);
                     if (auto *Loaded = Cast<UInteractionPresentationDefinition>(Path.ResolveObject()))
                         DisplayTitle = Loaded->Title;
                     const FString Caption = (DisplayTitle.IsEmpty() ? FString() : DisplayTitle + TEXT(" · ")) + Asset.AssetName.ToString();
                     Menu.AddMenuEntry(Label(Caption), Label(Path.ToString()), FSlateIcon(),
                         FUIAction(FExecuteAction::CreateLambda([S, Tools, Id, Path] {
                             if (auto *Picked = Cast<UInteractionPresentationDefinition>(Path.TryLoad()))
                                 ChooseLook(S, Tools, Id, Picked, EGrovePresentation::Custom);
                         })));
                 }
                 return Menu.MakeWidget();
             })];
    if (B->Presentation == EGrovePresentation::Legacy)
        Bar->AddSlot()[Action(
            TEXT("升级表现"),
            [=] {
                ChooseLook(S, Tools, Id,
                           LoadObject<UInteractionPresentationDefinition>(nullptr,
                                                                          *GroveLook::ProfilePath(GroveLook::Type(B))),
                           EGrovePresentation::Custom);
            },
            TEXT("替换旧 FX 和点光，保留玩法与旧字段。撤销可恢复。"))];
    if (D)
    {
        Bar->AddSlot()[Action(
            TEXT("浏览"),
            [S, Id] {
                if (auto *Asset = GroveLook::Profile(S->Find(Id)))
                    GEditor->SyncBrowserToObjects(TArray<UObject *>{Asset});
            },
            TEXT("共享资产的修改影响所有使用者。只改当前物件请另存为。"))];
        Bar->AddSlot()[Action(TEXT("表现另存为…"), [=] {
            if (auto *Asset = GroveLook::Profile(S->Find(Id)))
            {
                FSaveAssetDialogConfig Dialog;
                Dialog.DialogTitleOverride = Label(TEXT("表现副本 · 应用到本层"));
                Dialog.DefaultPath = TEXT("/Game");
                Dialog.DefaultAssetName = Asset->GetName() + TEXT("_Variant");
                Dialog.ExistingAssetPolicy = ESaveAssetDialogExistingAssetPolicy::Disallow;
                auto Path = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser")
                                .Get()
                                .CreateModalSaveAssetDialog(Dialog);
                if (!Path.IsEmpty())
                {
                    auto Object = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools")
                                      .Get()
                                      .DuplicateAsset(FPackageName::ObjectPathToObjectName(Path),
                                                      FPackageName::GetLongPackagePath(Path), Asset);
                    if (auto *Copy = Cast<UInteractionPresentationDefinition>(Object))
                        ChooseLook(S, Tools, Id, Copy, EGrovePresentation::Custom);
                }
            }
        })];
    }
    Bar->AddSlot()[Action(TEXT("恢复表现"), [=] {
        Edit(S, Tools, [=](auto *C, auto &L) {
            for (auto &P : L.Items)
                if (P.Id == Id && P.Value)
                {
                    const UInteractionBehavior *Base = B->GetClass()->GetDefaultObject<UInteractionBehavior>();
                    for (auto &Parent : C->GetBehaviors(true))
                        if (Parent && Parent->BehaviorId == Id && Parent->GetClass() == B->GetClass())
                            Base = Parent;
                    P.Value->Modify();
                    for (FName Name : {FName("Style"), FName("Presentation"), FName("Density"), FName("Thickness"),
                                       FName("Growth"), FName("VisualScale"), FName("TrackScales")})
                    {
                        P.Fields.Remove(Name);
                        if (P.Added)
                            B->GetClass()->FindPropertyByName(Name)->CopyCompleteValue_InContainer(P.Value.Get(), Base);
                    }
                }
        });
    })];
    Group.AddWidgetRow().WholeRowContent()[Bar];
    FString Info;
    if (B->Presentation == EGrovePresentation::Legacy)
        Info = TEXT("升级差异 · 旧字段保留，改用默认表现；移动限制和规则不变。");
    if (D)
    {
        Info = FString::Printf(TEXT("厚度 %.2f    密度 %.2f    生长 %.2f 秒    %s"),
                               B->Thickness < 0 ? D->Thickness : B->Thickness, B->Density < 0 ? D->Density : B->Density,
                               B->Growth < 0 ? D->Growth : B->Growth, *D->Diagnose());
        for (auto &Pair : B->TrackScales)
            if (!D->Tracks.ContainsByPredicate([&](const auto &T) { return T.TrackId == Pair.Key; }))
                Info += TEXT(" 未使用轨道 ") + Pair.Key.ToString() + TEXT("，可从 Track Scales 删除");
    }
    else if (B->Presentation == EGrovePresentation::Custom)
        Info = TEXT("缺少自定表现，选择 Style 或改为内置。");
    if (D && S->Source.IsValid() && S->Resolve() && D->Tracks.ContainsByPredicate([](const FGroveTrack &Track) {
            return Track.Module == EGroveModule::Surface;
        }))
    {
        const auto G = FInteractionGeometry::Resolve(S->Resolve(), S->Source->MeshComponent);
        if (auto *Target = G.Mesh.Get())
        {
            TArray<FString> Skipped;
            for (int32 I = 0; I < Target->GetNumMaterials(); ++I)
                if (!UInteractionPresentationPlayer::CanCoat(Target, I))
                    Skipped.Add(FString::FromInt(I));
            if (Skipped.Num())
                Info += TEXT("\n保留遮罩、透明或已有叠加的材质槽 ") + FString::Join(Skipped, TEXT(", ")) +
                        TEXT("。其余不透明槽继续显示表面效果。");
        }
    }
    if (B->IsA<UPushBehavior>())
        Info += TEXT(" 击退需要可移动角色或模拟物理的根组件，预览只作示意。");
    if (!Info.IsEmpty())
        Group.AddWidgetRow().WholeRowContent()[SNew(STextBlock).AutoWrapText(true).Text(Label(Info))];
}
void Recipes(IDetailCategoryBuilder &Category, FSession S, FUtilities Tools)
{
    auto Bar = SNew(SWrapBox).UseAllottedSize(true);
    auto Apply = [S](FString Key) {
        auto *D = LoadObject<UInteractionDefinition>(nullptr, *GroveLook::PresetPath(Key));
        if (!D || !CanApplyPreset(S, D))
            return;
        S->Stop();
        S->Definition->SetValue(static_cast<UObject *>(D));
    };
    Bar->AddSlot()[Action(
        TEXT("冰封碎裂"), [Apply] { Apply(TEXT("FrostStone")); },
        TEXT("冰冻 + 达 30 的冲击 → 破坏、再生；水解冻。保留本层覆盖，可撤销。"))];
    Bar->AddSlot()[Action(
        TEXT("热冲击"), [Apply] { Apply(TEXT("ThermalStone")); },
        TEXT("冰封后受火，或燃烧时受冰、水，进入 2.5 秒脆化。脆化时冲击 12 可碎裂，单独冰封需要 30。"))];
    Bar->AddSlot()[SNew(SComboButton)
                       .ButtonContent()[SNew(STextBlock).Text(Label(TEXT("玩法预设")))]
                       .OnGetMenuContent_Lambda([S, Apply] {
                           FMenuBuilder Menu(true, nullptr);
                           const TCHAR *Names[] = {TEXT("冰封碎裂"), TEXT("火药桶"),   TEXT("燃烧倒树"), TEXT("干草"),
                                                   TEXT("火区"),     TEXT("击退目标"), TEXT("岩石"),     TEXT("热岩"),
                                                   TEXT("热冲击")};
                           int I = 0;
                           for (auto Key :
                                {TEXT("FrostStone"), TEXT("PowderBarrel"), TEXT("FireTree"), TEXT("DryGrass"),
                                 TEXT("FirePatch"), TEXT("PushTarget"), TEXT("Rock"), TEXT("HotRock"), TEXT("ThermalStone")})
                           {
                               auto *D = LoadObject<UInteractionDefinition>(nullptr, *GroveLook::PresetPath(Key));
                               FString Tip = TEXT("保留本层修改与规则整组覆盖。应用后检查未解析的动作 ID。\n");
                               if (D)
                                   for (auto &B : D->Behaviors)
                                   {
                                       auto *Old = S->Find(B->BehaviorId);
                                       Tip += B->BehaviorId.ToString() +
                                              (!Old                               ? TEXT(" 新增  ")
                                               : Old->GetClass() != B->GetClass() ? TEXT(" 异类冲突  ")
                                               : Local(S, B->BehaviorId)          ? TEXT(" 保留本层  ")
                                                                                  : TEXT(" 替换来源  "));
                                   }
                               Menu.AddMenuEntry(Label(FString(Names[I++]) + TEXT(" / ") + Key), Label(Tip),
                                                 FSlateIcon(),
                                                 FUIAction(FExecuteAction::CreateLambda([Apply, Key] { Apply(Key); })));
                           }
                           return Menu.MakeWidget();
                       })];
    Category.AddCustomRow(Label(TEXT("玩法预设"))).WholeRowContent()[Bar];
}
