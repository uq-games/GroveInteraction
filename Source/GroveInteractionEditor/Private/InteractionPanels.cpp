#include "InteractionPanels.h"
#include "GrovePresetCatalog.h"
#include "GroveRuleProbe.h"
#include "Interaction/Interaction.h"
#include "Interfaces/IPluginManager.h"
#include "UObject/UObjectGlobals.h"
#include "Brushes/SlateDynamicImageBrush.h"
#include "Containers/Queue.h"
#include "Styling/AppStyle.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/SBoxPanel.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Factories/DataAssetFactory.h"
#include "DrawDebugHelpers.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Framework/Docking/TabManager.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Subsystems/EditorAssetSubsystem.h"
#include "Misc/MessageDialog.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Text/STextBlock.h"

namespace GrovePluginEditor
{
static const FName Presets("GrovePresets");
static FText Txt(const FString &T)
{
    return FText::FromString(T);
}
static const FLinearColor Mint(.33f, .89f, .72f), Gold(1, .68f, .25f);

void CreatePreset(UInteractionComponent *Source)
{
    TWeakObjectPtr<UInteractionComponent> Safe = Source;
    auto *Factory = NewObject<UDataAssetFactory>();
    Factory->DataAssetClass = UInteractionDefinition::StaticClass();
    auto &Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
    auto *New = Cast<UInteractionDefinition>(Tools.CreateAssetWithDialog(
        TEXT("DA_Interaction"), TEXT("/Game"), UInteractionDefinition::StaticClass(), Factory, NAME_None, false));
    if (!New)
        return;
    if (Safe.IsValid())
        Safe->CopyTo(New);
    New->MarkPackageDirty();
    if (!GEditor->GetEditorSubsystem<UEditorAssetSubsystem>()->SaveLoadedAsset(New, false))
        FMessageDialog::Open(EAppMsgType::Ok, Txt(TEXT("保存失败。配置保留在新资产中，请检查目标路径后重试。")));
    GEditor->SyncBrowserToObjects(TArray<UObject *>{New});
    GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(New);
}

static TSharedRef<SButton> Button(const FString &Label, TFunction<void()> Click)
{
    return SNew(SButton).ContentPadding(FMargin(8, 4)).Text(Txt(Label)).OnClicked_Lambda([Click] {
        Click();
        return FReply::Handled();
    });
}

class SGrovePanel final : public SCompoundWidget
{
    using FEntry = Catalog::FEntry;
    using FItem = TSharedPtr<FEntry>;
    // Registry notifications can arrive from a worker. The callbacks may only
    // signal work, never load packages, touch Slate or capture the widget.
    struct FNotifications
    {
        TAtomic<bool> Scan{true};
        TQueue<FName, EQueueMode::Mpsc> Edited;
    };
    TSharedRef<FNotifications, ESPMode::ThreadSafe> Signals = MakeShared<FNotifications, ESPMode::ThreadSafe>();
    FDelegateHandle Added, Removed, Renamed, Updated, Files;
    TArray<FItem> Items;
    TArray<FItem> VisibleItems;
    TArray<FName> VisibleErrors;
    FItem Shown;
    FName Highlighted;
    uint32 ShownRevision = 0;
    int32 ShownPhoto = INDEX_NONE;
    bool ShownChecked = false;
    bool Probing = false;
    FName Selection = Catalog::Thermal;
    int32 Photo = 1;
    int32 Cursor = 0;
    int32 Pending = 0;
    bool InvalidOnly = false, Refilter = true, Compact = false, Narrow = false;
    FString Search, Summary, ResourceDir;
    TSharedPtr<SScrollBox> Rows, Details;
    TSharedPtr<SBox> Contents;
    TMap<FString, TSharedPtr<FSlateDynamicImageBrush>> Brushes;

    static TSharedRef<STextBlock> Label(const FString &Text, FLinearColor Color = Catalog::Paper,
                                        int32 Size = 10, bool Heavy = false)
    {
        return SNew(STextBlock).Text(Txt(Text)).ColorAndOpacity(Color)
            .Font(FCoreStyle::GetDefaultFontStyle(Heavy ? "Bold" : "Regular", Size)).AutoWrapText(true);
    }

    static TSharedRef<SBorder> Pane(FLinearColor Tint, FMargin Padding, TSharedRef<SWidget> Body = SNullWidget::NullWidget)
    {
        return SNew(SBorder).BorderImage(FAppStyle::GetBrush("WhiteBrush"))
            .BorderBackgroundColor(Tint).Padding(Padding)[Body];
    }

    TSharedRef<SWidget> Picture(const FString &Name)
    {
        auto &Brush = Brushes.FindOrAdd(Name);
        if (!Brush)
        {
            const FString File = ResourceDir / Name + TEXT(".png");
            if (ResourceDir.IsEmpty() || !FPaths::FileExists(File))
                return Name == TEXT("Icon128") ? SNullWidget::NullWidget : Picture(TEXT("Icon128"));
            const auto Size = Name == TEXT("Icon128") ? FVector2D(128,128) : FVector2D(480,270);
            Brush = MakeShared<FSlateDynamicImageBrush>(FName(*File), Size);
        }
        return SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
            [SNew(SImage).Image_Lambda([Shared = Brush]() -> const FSlateBrush * {return Shared.Get();})];
    }

    TSharedRef<SWidget> Frame(const FEntry &Item, int32 Index)
    {
        return Picture(Item.Sample ? FString::Printf(TEXT("Catalog/%s_%d"), Item.Sample->Preset, Index)
                                   : FString(TEXT("Icon128")));
    }

    void Changed(UObject *Object, FPropertyChangedEvent &)
    {
        QueueObject(Object);
    }

    void Transacted(UObject *Object, const FTransactionObjectEvent &)
    {
        QueueObject(Object);
    }

    void QueueObject(UObject *Object)
    {
        if (Object && (Object->IsA<UInteractionDefinition>() || Object->GetTypedOuter<UInteractionDefinition>()))
            Signals->Edited.Enqueue(Object->GetOutermost()->GetFName());
    }

    void Listen()
    {
        auto &Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
        auto Rescan = [Wake = Signals](const FAssetData &) { Wake->Scan.Store(true); };
        Added = Registry.OnAssetAdded().AddLambda(Rescan);
        Removed = Registry.OnAssetRemoved().AddLambda(Rescan);
        Renamed = Registry.OnAssetRenamed().AddLambda([Wake = Signals](const FAssetData &, const FString &) {
            Wake->Scan.Store(true);
        });
        Updated = Registry.OnAssetUpdated().AddLambda([Wake = Signals](const FAssetData &Asset) {
            Wake->Edited.Enqueue(Asset.PackageName);
        });
        Files = Registry.OnFilesLoaded().AddLambda([Wake = Signals]{ Wake->Scan.Store(true); });
        FCoreUObjectDelegates::OnObjectPropertyChanged.AddSP(this, &SGrovePanel::Changed);
        FCoreUObjectDelegates::OnObjectTransacted.AddSP(this, &SGrovePanel::Transacted);
    }

    void Scan()
    {
        TArray<FAssetData> Data;
        auto &Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
        Registry.GetAssetsByClass(UInteractionDefinition::StaticClass()->GetClassPathName(), Data, true);
        TMap<FSoftObjectPath,FItem> Prior;
        for (auto &Item : Items)
            Prior.Add(Item->Asset.GetSoftObjectPath(),Item);
        TArray<FItem> Next;
        for (auto &Asset : Data)
        {
            if (auto *Existing = Prior.Find(Asset.GetSoftObjectPath()))
            {
                (*Existing)->Asset = Asset;
                Next.Add(*Existing);
            }
            else
                Next.Add(MakeShared<FEntry>(Asset));
        }
        Next.Sort([](const FItem &A, const FItem &B) {
            if (A->Order != B->Order)
                return A->Order < B->Order;
            return A->Asset.PackageName.LexicalLess(B->Asset.PackageName);
        });
        if (Items != Next)
        {
            Items = MoveTemp(Next);
            Cursor = Pending = 0;
            for (auto &Item : Items)
                Pending += !Item->Checked;
            Refilter = true;
        }
    }

    void Review()
    {
        Cursor = 0;
        Pending = Items.Num();
        for (auto &Item : Items)
            Item->Checked = false;
        Refilter = true;
    }

    void BackgroundCheck()
    {
        FName Name;
        TSet<FName> Touch;
        while (Signals->Edited.Dequeue(Name))
            Touch.Add(Name);
        if (!Touch.IsEmpty())
        {
            for (auto &Item : Items)
                if (Item->Checked && Touch.Contains(Item->Asset.PackageName))
                {
                    Item->Checked = false;
                    ++Pending;
                    Cursor = 0;
                }
        }
        if (!Pending)
            return;
        // A synchronous GetAsset can be expensive on a cold disk. Process at most
        // two definitions per Slate frame and never load during a save or GC.
        const double Limit = FPlatformTime::Seconds() + .003;
        for (int32 N = 0; Cursor < Items.Num() && N < 2; )
        {
            FItem Item = Items[Cursor++];
            if (Item->Checked)
                continue;
            Item->Inspect();
            --Pending;
            ++N;
            Refilter = true;
            if (FPlatformTime::Seconds() >= Limit)
                break;
        }
    }

    TSharedRef<SWidget> EntryRow(const FItem &Item)
    {
        using namespace Catalog;
        const bool Chosen = Item->Asset.PackageName == Selection;
        const bool Error = Item->Checked && !Item->Error.IsEmpty();
        const auto Caption = SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight()[Label(Item->Label, Error ? Fault : Chosen ? Gold : Paper, 10, true)]
            + SVerticalBox::Slot().AutoHeight().Padding(0,3,0,0)[Label(
                Error ? FString(TEXT("规则异常")) : Item->Sample ? Item->Name : Item->Asset.PackagePath.ToString(),
                Error ? Fault : Muted, 8)];
        auto Row = SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth()
              [SNew(SBox).WidthOverride(3)[Pane(Chosen ? Gold : Error ? Fault : FLinearColor::Transparent, FMargin(0))]]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8,7,11,7)
              [SNew(SBox).WidthOverride(80).HeightOverride(45)[Frame(*Item,1)]]
            + SHorizontalBox::Slot().VAlign(VAlign_Center).Padding(0,6,7,6)[Caption];
        return SNew(SButton).ButtonStyle(FAppStyle::Get(), "SimpleButton").ContentPadding(0)
            .ToolTipText(Txt(Item->Asset.GetObjectPathString()))
            .OnClicked_Lambda([this, Item] {
                if (Selection != Item->Asset.PackageName)
                {
                    Probing = false;
                    Selection = Item->Asset.PackageName;
                    Photo = 1;
                    Details->ScrollToStart();
                    Refilter = true;
                }
                return FReply::Handled();
            })[Pane(Chosen ? Highlight : Raised, FMargin(0),Row)];
    }

    void ToggleProbe()
    {
        Probing = !Probing;
        Shown.Reset();
        Refilter = true;
        Details->ScrollToStart();
    }

    void InspectItem(const FItem &Item)
    {
        using namespace Catalog;
        Details->ClearChildren();
        if (!Item)
        {
            Details->AddSlot().Padding(20)[Label(Pending ? TEXT("正在校验预设…") :
                InvalidOnly ? TEXT("筛选范围内没有异常规则。") : TEXT("没有匹配的预设。可搜索名称、路径、事件或行为。"), Muted)];
            return;
        }
        const bool CanProbe = Item->Checked && !Item->Rules.IsEmpty() && Item->Error.IsEmpty();
        if (Probing && CanProbe)
        {
            Details->AddSlot()
              [SNew(SGroveRuleProbe).Entry(Item).OnBack(FSimpleDelegate::CreateSP(this,&SGrovePanel::ToggleProbe))];
            return;
        }
        auto Text = SNew(SVerticalBox);
        const auto Asset = Item->Asset;
        Text->AddSlot().AutoHeight()[Label(Item->Label, Paper, 16, true)];
        auto Path = Label(Item->Name, Muted, 9);
        Path->SetToolTipText(Txt(Asset.GetObjectPathString()));
        Text->AddSlot().AutoHeight().Padding(0,4,0,10)[Path];
        if (Item->Sample)
            Text->AddSlot().AutoHeight().Padding(0,0,0,9)[Label(Item->Sample->Description,Paper,10)];
        const FString Status = !Item->Checked ? TEXT("等待校验") : Item->Error.IsEmpty() ?
            FString::Printf(TEXT("校验通过     %d 个行为     %d 条规则"), Item->Behaviors, Item->Rules.Num()) :
            FString(TEXT("发现配置异常"));
        Text->AddSlot().AutoHeight().Padding(0,0,0,10)
            [Label(Status,Item->Error.IsEmpty()?Mint:Fault,9)];
        auto Tools = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(4,4));
        Tools->AddSlot()[Button(TEXT("编辑"),[Asset] {
            if (auto *Object = Asset.GetAsset())
                GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Object);
        })];
        Tools->AddSlot()[Button(TEXT("创建副本"),[Asset] {
            if (auto *Object = Asset.GetAsset())
            {
                const FString Folder = Asset.PackagePath.ToString();
                FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get()
                    .DuplicateAssetWithDialog(Object->GetName() + TEXT("_Copy"),
                                              Folder.StartsWith(TEXT("/GroveInteraction")) ? TEXT("/Game") : Folder, Object);
            }
        })];
        Tools->AddSlot()[Button(TEXT("定位"),[Asset] {
            GEditor->SyncBrowserToObjects(TArray<FAssetData>{Asset});
        })];
        Text->AddSlot().AutoHeight()[Tools];

        auto Top = SNew(SHorizontalBox);
        if (Item->Sample)
        {
            auto Strip = SNew(SHorizontalBox);
            for (int32 I = 0; I < 3; ++I)
                Strip->AddSlot().FillWidth(1).Padding(1,0)
                [
                    SNew(SButton).ButtonStyle(FAppStyle::Get(), "SimpleButton")
                    .ContentPadding(FMargin(0)).HAlign(HAlign_Fill)
                    .OnClicked_Lambda([this,I] { Photo = I; Refilter = true; return FReply::Handled(); })
                    [
                        Pane(I == Photo ? Highlight : Surface, FMargin(2,5),
                            SNew(SBox).HAlign(HAlign_Center)[Label(Item->Sample->Steps[I],I==Photo ? Gold : Muted, 9)])
                    ]
                ];
            auto PictureCard = SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [SNew(SBox).HeightOverride(Compact ? 170.f : 177.f)[Frame(*Item,Photo)]]
                + SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)[Strip];
            PictureCard->SetToolTipText(Txt(TEXT("内置演示的实机帧。修改预设后，请在组件详情中预览实际效果。")));
            if (Compact)
                Details->AddSlot().Padding(0,0,0,12)[PictureCard];
            else
                Top->AddSlot().FillWidth(1.22f).VAlign(VAlign_Center).Padding(0,0,15,0)[PictureCard];
        }
        Top->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[Text];
        Details->AddSlot()[Top];
        if (!Item->Checked)
            return;
        if (!Item->Error.IsEmpty())
            Details->AddSlot().Padding(0,10,0,0)[Pane(Raised,FMargin(10,8),Label(Item->Error,Fault))];
        auto RuleHeader = SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1)[Label(TEXT("匹配规则"), Paper, 11, true)]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Label(TEXT("按优先级降序"),Muted,9)];
        if (CanProbe)
            RuleHeader->AddSlot().AutoWidth().Padding(10,0,0,0)
                [Button(TEXT("试算规则"),[this] { ToggleProbe(); })];
        Details->AddSlot().Padding(0,16,0,9)[RuleHeader];
        auto Row = [&](const FString &Input,const FString &When,const FString &Action, bool Head)
        {
            return SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(.27f).VAlign(VAlign_Center).Padding(0,0,6,0)
                    [Label(Input,Head?Muted:Gold,9,!Head)]
                + SHorizontalBox::Slot().FillWidth(.39f).VAlign(VAlign_Center).Padding(0,0,7,0)
                    [Label(When,Head?Muted:Paper,9)]
                + SHorizontalBox::Slot().FillWidth(.34f).VAlign(VAlign_Center)
                    [Label(Action,Head?Muted:Mint,9)];
        };
        Details->AddSlot().Padding(10,0,10,5)
            [Row(TEXT("输入 / 强度"),TEXT("条件"),TEXT("动作"),true)];
        for (const auto &Line : Item->Rules)
        {
            auto Cell = Row(Line.Trigger,Line.Condition,Line.Result,false);
            Cell->SetToolTipText(Txt(FString::Printf(TEXT("优先级 %d%s\n%s"), Line.Priority,
                Line.Stop ? TEXT(" · 匹配后停止") : TEXT(""), *Line.Raw)));
            Details->AddSlot().Padding(0,0,0,2)[Pane(Raised,FMargin(10,8),Cell)];
        }
        if (Item->Rules.IsEmpty())
            Details->AddSlot().Padding(10)[Label(TEXT("尚未配置输入规则"),Muted,9)];
    }

    void Filter()
    {
        Refilter = false;
        const FString Key = Search.TrimStartAndEnd();
        TArray<FItem> Visible;
        TArray<FName> Errors;
        FItem Current;
        int32 Failed = 0;
        for (const auto &Item : Items)
        {
            const bool Error = Item->Checked && !Item->Error.IsEmpty();
            Failed += Error;
            if ((InvalidOnly && !Error) || (!Key.IsEmpty() && !Item->SearchKey.Contains(Key)))
                continue;
            Visible.Add(Item);
            if (Error)
                Errors.Add(Item->Asset.PackageName);
            if (Item->Asset.PackageName == Selection)
                Current = Item;
        }
        if (!Current && !Visible.IsEmpty())
        {
            Probing = false;
            Current = Visible[0];
            Selection = Current->Asset.PackageName;
            Photo = 1;
            Details->ScrollToStart();
        }
        Summary = FString::Printf(TEXT("%d / %d 份     异常 %d"), Visible.Num(), Items.Num(), Failed);
        if (Pending)
            Summary += FString::Printf(TEXT("     待检 %d"), Pending);
        // Tick runs after Slate's layout pass. Measure newly inserted children
        // before this paint, and retain the existing widgets during a batch scan.
        if (Visible != VisibleItems || Highlighted != Selection || VisibleErrors != Errors)
        {
            Highlighted = Selection;
            VisibleItems = MoveTemp(Visible);
            VisibleErrors = MoveTemp(Errors);
            Rows->ClearChildren();
            for (const auto &Item : VisibleItems)
                Rows->AddSlot().Padding(0,0,0,2)[EntryRow(Item)];
            Rows->SlatePrepass(GetPrepassLayoutScaleMultiplier());
        }
        if (!Current || Shown != Current || ShownPhoto != Photo ||
            ShownChecked != Current->Checked || ShownRevision != Current->Revision)
        {
            Shown = Current;
            ShownChecked = Current && Current->Checked;
            ShownRevision = Current ? Current->Revision : 0;
            ShownPhoto = Photo;
            InspectItem(Current);
            Details->SlatePrepass(GetPrepassLayoutScaleMultiplier());
        }
    }

    void LayoutPanes()
    {
        using namespace Catalog;
        Shown.Reset();
        VisibleItems.Reset();
        auto List = SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(2,2,0,8)
            [SNew(SSearchBox).HintText(Txt(TEXT("名称、路径、事件或行为")))
                .InitialText(Txt(Search)).OnTextChanged_Lambda([this](const FText &T) {
                    Search = T.ToString();
                    Refilter = true;
                    Rows->ScrollToStart();
                })]
            + SVerticalBox::Slot().AutoHeight().Padding(4,1,0,8)
            [SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Regular",9)).ColorAndOpacity(Muted)
                .Text_Lambda([this]{return Txt(Summary);})]
            + SVerticalBox::Slot().FillHeight(1)[SAssignNew(Rows,SScrollBox)];
        auto Display = Pane(Surface,FMargin(15,12), SAssignNew(Details,SScrollBox));
        if (Narrow)
            Contents->SetContent(SNew(SVerticalBox)
                + SVerticalBox::Slot().FillHeight(.38f).Padding(0,0,0,7)[List]
                + SVerticalBox::Slot().FillHeight(.62f)[Display]);
        else
            Contents->SetContent(SNew(SHorizontalBox)
                + SHorizontalBox::Slot().FillWidth(.31f).Padding(0,0,12,0)[List]
                + SHorizontalBox::Slot().FillWidth(.69f)[Display]);
        Refilter = true;
    }

  public:
    SLATE_BEGIN_ARGS(SGrovePanel) {}
    SLATE_END_ARGS()

    void Construct(const FArguments &)
    {
        using namespace Catalog;
        if (const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("GroveInteraction")))
            ResourceDir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Resources"));
        Listen();
        auto Bar = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6,6));
        Bar->AddSlot()[Button(TEXT("新建预设"),[] { CreatePreset(nullptr); })];
        Bar->AddSlot()[Button(TEXT("全部校验"),[this] { Review(); })];
        Bar->AddSlot()[SNew(SButton).ContentPadding(FMargin(8,4)).OnClicked_Lambda([this] {
            InvalidOnly = !InvalidOnly;
            Refilter = true;
            Rows->ScrollToStart();
            return FReply::Handled();
        }).Text_Lambda([this] { return Txt(InvalidOnly ? TEXT("显示全部") : TEXT("只看异常")); })];
        auto Head = SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
            [SNew(SBox).WidthOverride(32).HeightOverride(34)[Picture(TEXT("Icon128"))]]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(9,0,17,0)
            [Label(TEXT("交互预设"),Paper,13,true)]
            + SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Bar];
        ChildSlot
        [
            SNew(SBorder).Padding(12).BorderImage(FAppStyle::GetBrush("WhiteBrush"))
            .BorderBackgroundColor(FLinearColor(.013f,.017f,.017f))
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0,0,0,11)[Head]
                + SVerticalBox::Slot().FillHeight(1)[SAssignNew(Contents,SBox)]
            ]
        ];
        LayoutPanes();
    }

    virtual ~SGrovePanel() override
    {
        FCoreUObjectDelegates::OnObjectPropertyChanged.RemoveAll(this);
        FCoreUObjectDelegates::OnObjectTransacted.RemoveAll(this);
        if (auto *Module = FModuleManager::GetModulePtr<FAssetRegistryModule>("AssetRegistry"))
            if (auto *Registry = Module->TryGet())
            {
                Registry->OnAssetAdded().Remove(Added);
                Registry->OnAssetRemoved().Remove(Removed);
                Registry->OnAssetRenamed().Remove(Renamed);
                Registry->OnAssetUpdated().Remove(Updated);
                Registry->OnFilesLoaded().Remove(Files);
            }
    }

    virtual void Tick(const FGeometry &Size, const double, const float) override
    {
        if (UE::IsSavingPackage() || IsGarbageCollecting() || !GEditor)
            return;
        const float Width = Size.GetLocalSize().X;
        if (Width > 0 && ((Width < 845) != Compact || (Width < 620) != Narrow))
        {
            Compact = Width < 845;
            Narrow = Width < 620;
            LayoutPanes();
        }
        if (Signals->Scan.Exchange(false))
            Scan();
        BackgroundCheck();
        if (Refilter)
            Filter();
    }
};

void RegisterPanels()
{
    for (FName Id : {Presets})
    {
        FText Title = Txt(TEXT("交互预设 · Preset Manager"));
        FGlobalTabmanager::Get()
            ->RegisterNomadTabSpawner(Id, FOnSpawnTab::CreateLambda([Id](const FSpawnTabArgs &) {
                                          return SNew(SDockTab).TabRole(ETabRole::NomadTab)[SNew(SGrovePanel)];
                                      }))
            .SetDisplayName(Title)
            .SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.FolderOpen"))
            .SetMenuType(ETabSpawnerMenuType::Hidden);
        FToolMenuOwnerScoped Owner("GroveInteractionPanels");
        auto &Section = UToolMenus::Get()
                            ->ExtendMenu("LevelEditor.MainMenu.Window")
                            ->FindOrAddSection("GroveInteraction", Txt(TEXT("Grove Interaction")));
        Section.AddMenuEntry(Id, Title, Title, FSlateIcon(), FUIAction(FExecuteAction::CreateLambda([Id] {
                                 FGlobalTabmanager::Get()->TryInvokeTab(Id);
                             })));
    }
}
void UnregisterPanels()
{
    if (UToolMenus::IsToolMenuUIEnabled())
        UToolMenus::UnregisterOwner("GroveInteractionPanels");
    for (FName Id : {Presets})
    {
        if (auto Tab = FGlobalTabmanager::Get()->FindExistingLiveTab(Id))
            Tab->RequestCloseTab();
        FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(Id);
    }
}
} // namespace GrovePluginEditor
