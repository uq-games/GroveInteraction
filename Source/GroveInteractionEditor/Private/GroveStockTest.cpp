#if WITH_DEV_AUTOMATION_TESTS
#include "GroveFractureTools.h"
#include "Modules/ModuleManager.h"
#include "InteractionPreview.h"
#include "Interaction/InteractionRuleCheck.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/World.h"
#include "IDetailsView.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "PropertyEditorModule.h"
#include "PropertyHandle.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveStockTest, "GroveInteraction.Editor.Stock",
                                EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FGroveStockTest::RunTest(const FString &)
{
    using namespace GrovePluginEditor;
    {
        // Exercise all outcome classes, including the same-key attribute lookup
        // and comparison. This is also the predicate used by the read-only probe.
        using GroveRules::EReason;
        using namespace GroveTags;
        FInteractionRule Rule;
        Rule.Trigger = Impact;
        Rule.MinimumStrength = 12;
        Rule.Required.AddTag(Frozen);
        Rule.Any.AddTag(Falling);
        Rule.Any.AddTag(Fallen);
        Rule.Forbidden.AddTag(Broken);
        Rule.ContextRequired.AddTag(Heat);
        Rule.ContextAny.AddTag(Ice);
        Rule.ContextForbidden.AddTag(Fire);
        auto &C = Rule.Conditions.AddDefaulted_GetRef();
        C.Key = Durability;
        C.Op = EInteractionCompare::Below;
        C.Value = 50;
        FGameplayTagContainer State, Context;
        TMap<FGameplayTag,FInteractionAttribute> Attr;
        auto Decision = [&](FGameplayTag Tag, float Level) {
            return GroveRules::Evaluate(Rule, Tag, Level, State, Context, Attr);
        };
        TestTrue(TEXT("Other input"), Decision(Fire,30).Reason == EReason::Type);
        TestTrue(TEXT("Below threshold"), Decision(Impact,11.99f).Reason == EReason::Strength);
        TestTrue(TEXT("Required tag"), Decision(Impact,12).Reason == EReason::MissingState);
        State.AddTag(Frozen);
        TestTrue(TEXT("Alternative tag"), Decision(Impact,12).Reason == EReason::NoAlternative);
        State.AddTag(Fallen);
        State.AddTag(Broken);
        TestTrue(TEXT("Forbidden tag"), Decision(Impact,12).Reason == EReason::Forbidden);
        State.RemoveTag(Broken);
        TestTrue(TEXT("Required context"), Decision(Impact,12).Reason == EReason::Context);
        Context.AddTag(Heat);
        TestTrue(TEXT("Any context"), Decision(Impact,12).Reason == EReason::Context);
        Context.AddTag(Ice);
        Context.AddTag(Fire);
        TestTrue(TEXT("Forbidden context"), Decision(Impact,12).Reason == EReason::Context);
        Context.RemoveTag(Fire);
        const auto Missing = Decision(Impact,12);
        TestTrue(TEXT("Missing value"), Missing.Reason == EReason::MissingAttribute && Missing.Attribute == Durability);
        FInteractionAttribute &A = Attr.Add(Durability);
        A.Key = Durability;
        A.Set(50);
        TestTrue(TEXT("Exactly at exclusive bound"), Decision(Impact,12).Reason == EReason::Comparison);
        A.Set(49.99f);
        TestTrue(TEXT("Match at threshold"), Decision(Impact,12).Reason == EReason::Match);
    }
    const FString Base = TEXT("/GroveInteraction/Presentation/");
    TestTrue(TEXT("No model yields no candidates"), UGroveFractureTools::FindPatterns(nullptr).IsEmpty());
    auto *World = UWorld::CreateWorld(EWorldType::Editor, false);
    if (!TestNotNull(TEXT("Isolated editor world"), World))
        return false;
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    auto *Actor = World->SpawnActor<AStaticMeshActor>();
    if (!TestNotNull(TEXT("Preview target"), Actor))
        return false;
    auto *Body = Actor->GetStaticMeshComponent();
    Body->SetMobility(EComponentMobility::Movable);
    auto *Owner = NewObject<UInteractionComponent>(Actor, NAME_None, RF_Transient);
    Actor->AddInstanceComponent(Owner);
    auto *Contact = LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_GI_Seat")));
    auto *Model = LoadObject<UStaticMesh>(nullptr, *(Base + TEXT("Meshes/SM_GroveFir")));
    if (!TestNotNull(TEXT("Stock contact"), Contact) || !TestNotNull(TEXT("Stock timber"), Model))
        return false;
    TestTrue(TEXT("No Fracture assets on timber"), UGroveFractureTools::FindPatterns(Model).IsEmpty());
    for (int32 I = 1; I <= 10; ++I)
        for (const TCHAR *Part : {TEXT("Bud"), TEXT("Fork"), TEXT("Fuel")})
        {
            const FString Key = FString::Printf(TEXT("Grove%s%02d"), Part, I);
            const auto *Socket = Model->FindSocket(FName(*Key));
            TestTrue(Key, Socket && Model->GetBoundingBox().IsInsideOrOn(FVector(Socket->RelativeLocation)));
        }
    FDetailsViewArgs Args;
    Args.bUpdatesFromSelection = false;
    auto View = FModuleManager::LoadModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor")).CreateDetailView(Args);
    for (FString Name : {TEXT("Moraine"), TEXT("Ridge"), TEXT("GroveCask")})
    {
        const bool Keg = Name == TEXT("GroveCask");
        auto *Source = LoadObject<UStaticMesh>(nullptr, *(Base + TEXT("Meshes/SM_") + Name));
        if (!TestNotNull(TEXT("Stock model"), Source))
            return false;
        const FSoftObjectPath Path(Base + TEXT("Fractures/DA_") + Name + TEXT(".DA_") + Name);
        const auto Options = UGroveFractureTools::FindPatterns(Source);
        if (!TestTrue(TEXT("Find original bake among registered packages"), Options.Contains(Path)))
            return false;
        auto *Bake = Cast<UGroveFracturePattern>(Path.TryLoad());
        if (!TestTrue(TEXT("Candidate matches only its original"), Bake && Bake->Fits(Source) && !Bake->Fits(Model)))
            return false;
        const FString Preset = Keg ? TEXT("PowderBarrel") : TEXT("ThermalStone");
        Owner->Definition = LoadObject<UInteractionDefinition>(nullptr,
            *(TEXT("/GroveInteraction/Presets/DA_") + Preset));
        if (!TestNotNull(TEXT("Definition"), Owner->Definition.Get()))
            return false;
        Body->SetStaticMesh(Source);
        Owner->Fracture = nullptr;
        Owner->GroundContactMaterial = nullptr;
        View->SetObject(Owner, true);
        auto Bind = [&](const FString &NameKey, UObject *Object) {
            auto Preview = FPreview::For(Owner);
            auto Property = Preview ? Preview->Handles.FindRef(NameKey).Pin() : nullptr;
            return Property && Property->IsValidHandle() &&
                Property->SetValue(Object, EPropertyValueSetFlags::NotTransactable) == FPropertyAccess::Success;
        };
        TestTrue(TEXT("Visible fracture handle accepts the selected package"),
                 Bind(TEXT("Fracture"), Bake) && Owner->Fracture == Bake);
        View->SetObject(Owner, true);
        TestTrue(TEXT("Contact material survives details rebuild"),
                 Bind(TEXT("GroundContactMaterial"), Contact) && Owner->GroundContactMaterial == Contact &&
                 Owner->Fracture == Bake);
        if (Keg)
        {
            auto Preview = FPreview::For(Owner);
            auto *Blast = Preview ? Cast<UExplodeBehavior>(Preview->Find(TEXT("Explode"))) : nullptr;
            TestTrue(TEXT("Stock explosion accepts the matching assembly"), Blast && Blast->UseFracture &&
                     Bake->AssemblyShells == 78 && Bake->OpenAccessories == 0 && Bake->Fragments.Num() == 28);
        }
        UE_LOG(LogTemp, Display, TEXT("GIS_STOCK_LOOKUP model=%s matched=%d parts=%d"), *Name,
               Options.Contains(Path), Bake->Fragments.Num());
        View->SetObject(nullptr, true);
    }
    return true;
}
#endif
