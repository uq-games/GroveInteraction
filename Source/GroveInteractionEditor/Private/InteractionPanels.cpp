#include "InteractionPanels.h"
#include "Interaction/Interaction.h"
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

class SGrovePanel : public SCompoundWidget
{
    TSharedPtr<SScrollBox> Rows;
    FString Search, Summary, Snapshot;
    bool InvalidOnly = false, Dirty = true;
    double Next = 0;

    void Field(TSharedRef<SHorizontalBox> Bar, FString Hint, FString *Value)
    {
        Bar->AddSlot().FillWidth(1).Padding(
            3)[SNew(SSearchBox).HintText(Txt(Hint)).OnTextChanged_Lambda([this, Value](const FText &T) {
            *Value = T.ToString();
            Dirty = true;
        })];
    }
    void Add(TSharedRef<SHorizontalBox> Bar, const FString &Name, TFunction<void()> Fn)
    {
        Bar->AddSlot().AutoWidth().Padding(2)[Button(Name, Fn)];
    }
    void Catalog()
    {
        auto &Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
        TArray<FAssetData> Assets;
        Registry.GetAssetsByClass(UInteractionDefinition::StaticClass()->GetClassPathName(), Assets, true);
        FString Keys;
        for (auto &Asset : Assets)
            Keys += Asset.GetObjectPathString();
        if (!Dirty && Snapshot == Keys)
            return;
        Dirty = false;
        Snapshot = Keys;
        Rows->ClearChildren();
        int32 Visible = 0;
        for (auto &Asset : Assets)
        {
            if (!Asset.GetObjectPathString().Contains(Search))
                continue;
            auto *D = Cast<UInteractionDefinition>(Asset.GetAsset());
            if (!D)
                continue;
            const FString Error = D->CheckRules();
            if (InvalidOnly && Error.IsEmpty())
                continue;
            ++Visible;
            auto Line = SNew(SHorizontalBox);
            Line->AddSlot()
                .VAlign(VAlign_Center)
                .Padding(5)[SNew(STextBlock).Text(Txt(D->GetName())).ToolTipText(Txt(D->GetPathName()))];
            Add(Line, TEXT("Edit"), [Asset] {
                if (auto *Obj = Asset.GetAsset())
                    GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Obj);
            });
            Add(Line, TEXT("Copy"), [this, Asset] {
                if (auto *Obj = Asset.GetAsset())
                    FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools")
                        .Get()
                        .DuplicateAssetWithDialog(Obj->GetName() + TEXT("_Copy"), Asset.PackagePath.ToString(), Obj);
                Dirty = true;
            });
            Add(Line, TEXT("Locate"), [Asset] { GEditor->SyncBrowserToObjects(TArray<FAssetData>{Asset}); });
            Rows->AddSlot().Padding(4)[Line];
            Rows->AddSlot().Padding(
                12, 2, 4, 12)[SNew(STextBlock)
                                  .AutoWrapText(true)
                                  .ColorAndOpacity(Error.IsEmpty() ? Mint : Gold)
                                  .Text(Txt(Error.IsEmpty()
                                                ? FString::Printf(TEXT("Valid    /    %d behaviors    /    %d rules"),
                                                                  D->Behaviors.Num(), D->Rules.Num())
                                                : Error))];
        }
        Summary = FString::Printf(TEXT("%d / %d presets   •   %s"), Visible, Assets.Num(),
                                  InvalidOnly ? TEXT("Invalid only") : TEXT("All"));
    }

  public:
    SLATE_BEGIN_ARGS(SGrovePanel)
    {
    }
    SLATE_END_ARGS()
    void Construct(const FArguments &)
    {
        auto Bar = SNew(SHorizontalBox);
        auto Filters = SNew(SHorizontalBox);
        Field(Filters, TEXT("Asset name / path"), &Search);
        {
            Add(Bar, TEXT("+ New"), [this] {
                CreatePreset(nullptr);
                Dirty = true;
            });
            Add(Bar, TEXT("Validate all"), [this] { Dirty = true; });
            Add(Bar, TEXT("Invalid / All"), [this] {
                InvalidOnly = !InvalidOnly;
                Dirty = true;
            });
        }
        ChildSlot[SNew(SBorder).Padding(
            8)[SNew(SVerticalBox) + SVerticalBox::Slot().AutoHeight()[Bar] +
               SVerticalBox::Slot().AutoHeight()[Filters] +
               SVerticalBox::Slot().AutoHeight().Padding(
                   5)[SNew(STextBlock).AutoWrapText(true).ColorAndOpacity(Mint).Text_Lambda([this] {
                   return Txt(Summary);
               })] +
               SVerticalBox::Slot().FillHeight(1)[SAssignNew(Rows, SScrollBox)]]];
    }
    virtual void Tick(const FGeometry &, const double Time, const float) override
    {
        if (Next > Time && !Dirty)
            return;
        Next = Time + 1.;
        Catalog();
    }
};

void RegisterPanels()
{
    for (FName Id : {Presets})
    {
        FText Title = Txt(TEXT("Preset Manager"));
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
