#include "Interaction/Interaction.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveTimerProof, "GroveInteraction.Timers",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FGroveTimerProof::RunTest(const FString &)
{
    UWorld *World = nullptr;
    for (const auto &Context : GEngine->GetWorldContexts())
        if (Context.WorldType == EWorldType::Game)
            World = Context.World();
    auto *Bus = World ? World->GetSubsystem<UInteractionSubsystem>() : nullptr;
    auto *Mode = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.NativeTimers"));
    if (!TestNotNull(TEXT("Game world subsystem"), Bus) || !TestNotNull(TEXT("Timers cvar"), Mode))
        return false;
    const int32 Old = Mode->GetInt();
    TGuardValue<int32> Limit(Bus->MaxEventsPerFrame, 100000);
    TArray<UInteractionComponent *> Subjects;
    TArray<UInteractionBehavior *> Clocks;
    ON_SCOPE_EXIT
    {
        Mode->Set(Old, ECVF_SetByCode);
        for (auto *C : Subjects)
            if (IsValid(C))
                C->GetOwner()->Destroy();
    };
    auto *Style = LoadObject<UInteractionDefinition>(nullptr, *GroveLook::PresetPath(TEXT("FrostStone")));
    if (!TestNotNull(TEXT("Frost definition"), Style))
        return false;
    constexpr int32 Count = 1000;
    for (int32 I = 0; I < Count; ++I)
    {
        auto *Actor = World->SpawnActor<AActor>();
        auto *Root = NewObject<USceneComponent>(Actor);
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        Root->SetWorldLocation(FVector((I / 25) * 150., (I % 25) * 150., 60));
        auto *C = NewObject<UInteractionComponent>(Actor);
        Subjects.Add(C);
        C->Definition = Style;
        C->RegisterComponent();
        auto *B = Cast<UFreezeBehavior>(C->Instances.FindRef(TEXT("Freeze")).Get());
        if (!B)
        {
            AddError(TEXT("Missing freeze instance"));
            return false;
        }
        B->Lifetime = 24.f;
        B->Presentation = EGrovePresentation::Silent;
        B->LoadedStyle = nullptr;
        Clocks.Add(B);
        C->Interact(GroveTags::Ice, 30.f);
    }
    if (!TestTrue(TEXT("All timers start, no playback or pending messages"),
                  !Bus->Pending() && !Subjects.ContainsByPredicate([](const UInteractionComponent *C) {
                      return C->Visuals || !C->Tags.HasTag(GroveTags::Frozen);
                  })))
        return false;

    // Simulated fixed deltas, real elapsed CPU time. No asset creation, event submission or rendering
    // in the measured region. Same actors, alternating order, one warm pair and nine measured pairs.
    FString Csv(TEXT("iteration,mode,objects,ticks,ms,age\n"));
    constexpr int32 Steps = 128;
    for (int32 Round = 0; Round <= 9; ++Round)
        for (int32 Half = 0; Half < 2; ++Half)
        {
            const int32 Enabled = (Round + Half) % 2;
            Mode->Set(Enabled, ECVF_SetByCode);
            const double Start = FPlatformTime::Seconds();
            for (int32 Step = 0; Step < Steps; ++Step)
                Bus->Tick(1.f / Steps);
            const double Ms = 1000. * (FPlatformTime::Seconds() - Start);
            const float Expected = float(2 * Round + Half + 1);
            if (!TestFalse(TEXT("Every timer agrees at the pair boundary"),
                           Clocks.ContainsByPredicate([Expected](const auto *B) {
                               return B->Age != Expected || B->Stacks != 1 || !B->Path.IsValid();
                           })))
                return false;
            if (Round)
                Csv.Appendf(TEXT("%d,%d,%d,%d,%.5f,%.2f\n"),Round,Enabled,Count,Steps,Ms,Expected);
        }
    Bus->Tick(4.f);
    TestFalse(TEXT("Expiry closes paths and revokes the granted tag"),
              Subjects.ContainsByPredicate([](const auto *C) {
                  const auto *B = C->Instances.FindRef(TEXT("Freeze")).Get();
                  return C->Tags.HasTag(GroveTags::Frozen) || !B || B->Age != 24 || B->Stacks || B->Path.IsValid();
              }));
    FString Out;
    if (!FParse::Value(FCommandLine::Get(), TEXT("GroveProof="), Out))
        Out = FPaths::ProjectSavedDir() / TEXT("GIS/Proof");
    IFileManager::Get().MakeDirectory(*Out,true);
    TestTrue(TEXT("Write timer evidence"), FFileHelper::SaveStringToFile(Csv, *(Out / TEXT("Timers.csv")),
                                                        FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
    UE_LOG(LogTemp, Display, TEXT("GIS_TIMERS pairs=9 objects=%d ticks=%d lifetime=24"),Count,Steps);
    return true;
}
#endif
