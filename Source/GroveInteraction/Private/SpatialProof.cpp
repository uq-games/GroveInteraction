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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveSweepEquivalence, "GroveInteraction.Spatial",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FGroveSweepEquivalence::RunTest(const FString &)
{
    UWorld *World = nullptr;
    for (const auto &Context : GEngine->GetWorldContexts())
        if (Context.WorldType == EWorldType::Game)
            World = Context.World();
    if (!TestNotNull(TEXT("Game world"), World))
        return false;
    auto *Bus = World->GetSubsystem<UInteractionSubsystem>();
    auto *Mode = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.SpatialIndex"));
    if (!TestNotNull(TEXT("Interaction world"), Bus) || !TestNotNull(TEXT("Spatial cvar"), Mode))
        return false;
    const int32 OriginalMode = Mode->GetInt();
    const auto PreviousStats = Bus->SweepStats;
    TGuardValue<int32> Limit(Bus->MaxEventsPerFrame, 2000000);
    auto *Anchor = World->SpawnActor<AActor>();
    TArray<int32> Handles, Received;
    TArray<USceneComponent *> Bodies;
    TArray<FVector> Directions;
    ON_SCOPE_EXIT
    {
        Mode->Set(OriginalMode, ECVF_SetByConsole);
        Bus->SweepStats = PreviousStats;
        for (int32 Handle : Handles)
            Bus->Unregister(Handle);
        Anchor->Destroy();
    };
    constexpr int32 Width = 64, Count = Width * Width, Queries = 1024;
    auto Register = [&](USceneComponent *Body, int32 Index) {
        return Bus->Register(Body, Index % 3 == 0 ? EInteractionGroup::Site : EInteractionGroup::Object,
            FInteractionReceiver::CreateWeakLambda(Anchor, [&](const FInteractionEvent &Event, const FInteractionPath &) {
                Received.Add(Event.Target);
                Directions.Add(Event.Direction);
            }));
    };
    for (int32 I = 0; I < Count; ++I)
    {
        auto *Body = NewObject<USceneComponent>(Anchor);
        if (I == 0)
            Anchor->SetRootComponent(Body);
        Body->RegisterComponent();
        Body->SetWorldLocation(FVector((I % Width - Width / 2) * 200, (I / Width - Width / 2) * 200, I % 7 * 270));
        Bodies.Add(Body);
        Handles.Add(Register(Body, I));
    }
    // Exercise negative cells, boundary equality, moves, duplicate positions and reused map slots.
    Bus->Unregister(Handles[5]);
    Handles[5] = Register(Bodies[5], 5);
    Bodies[5]->SetWorldLocation(FVector(-256, 9000, 700));
    Bodies[8]->SetWorldLocation(FVector(-256, 9000, -900));
    Bodies[33]->SetWorldLocation(FVector(-512, 9000, 0));
    auto Query = [&](FVector A, FVector B, float R, EInteractionGroup Mask, int32 Source = 0) {
        Bus->Sweep(Source, Mask, A, B, R, GroveTags::Heat, 5, FVector::ZeroVector);
    };
    Mode->Set(1, ECVF_SetByConsole);
    Query(FVector(-384, 9000, 0), FVector(-384, 9000, 0), 128, EInteractionGroup::Object, Handles[8]);
    TestTrue(TEXT("XY boundary, mask, source filter, same-frame movement"), Received == TArray<int32>{Handles[5]});
    const auto Delivered = Bus->Delivered;
    Query(FVector::ZeroVector, FVector::ZeroVector, 0, EInteractionGroup::All);
    TestEqual(TEXT("Invalid radius"), Bus->Delivered, Delivered);

    struct FSweep
    {
        FVector A, B;
        EInteractionGroup Mask;
        float R;
    };
    TArray<FSweep> Suite;
    FRandomStream Random(5134);
    for (int32 I = 0; I < Queries; ++I)
    {
        const FVector A(Random.FRandRange(-6450, 6450), Random.FRandRange(-6450, 6450), I * 5);
        const FVector B = I % 2 ? A + Random.VRand() * 510 : A;
        Suite.Add({A, B, I % 3 ? EInteractionGroup::All : EInteractionGroup::Object, float(Random.FRandRange(61, 275))});
    }
    TArray<int32> Reference;
    TArray<FVector> ReferenceDirections;
    FString Csv = TEXT("iteration,mode,objects,queries,candidates,matches,delivered,ms\n");
    for (int32 Round = 0; Round < 10; ++Round)
        for (int32 Pass = 0; Pass < 2; ++Pass)
        {
            const int32 Indexed = (Pass + Round) % 2;
            Mode->Set(Indexed, ECVF_SetByConsole);
            Received.Reset();
            Directions.Reset();
            Bus->SweepStats = {};
            const double Start = FPlatformTime::Seconds();
            for (const auto &Q : Suite)
                Query(Q.A, Q.B, Q.R, Q.Mask);
            const double Ms = (FPlatformTime::Seconds() - Start) * 1000;
            const auto &Stats = Bus->SweepStats;
            if (Round == 0 && Pass == 0)
            {
                Reference = Received;
                ReferenceDirections = Directions;
            }
            TestEqual(TEXT("All pulses drained"), Bus->Pending(), 0);
            TestTrue(TEXT("Nonempty query workload"), Received.Num() > Queries);
            TestTrue(TEXT("Delivery order, target and direction match reference"),
                     Reference == Received && ReferenceDirections == Directions);
            if (Indexed)
            {
                TestEqual(TEXT("All local queries used grid"), Stats.Indexed, int64(Queries));
                TestTrue(TEXT("Broad phase skipped most of the scene"), Stats.Candidates < int64(Count) * Queries / 20);
            }
            if (Round)
                Csv += FString::Printf(TEXT("%d,%d,%d,%d,%lld,%lld,%d,%.5f\n"), Round, Indexed, Count, Queries,
                                       Stats.Candidates, Stats.Matches, Received.Num(), Ms);
        }

    Mode->Set(1, ECVF_SetByConsole);
    Bus->SweepStats = {};
    Received.Reset();
    Query(FVector::ZeroVector, FVector(1.e8, 1.e8, 0), 1.e9f, EInteractionGroup::All);
    TestEqual(TEXT("Large sweep falls back to a single scan"), Bus->SweepStats.Linear, int64(1));
    TestEqual(TEXT("Large sweep matches all"), Received.Num(), Count);

    // A component moved during independent unregistration cannot broadcast TransformUpdated.
    // Refreshing it must preserve the handle, continue to find it, and return to the indexed path once registered.
    TestFalse(TEXT("Invalid position handle"), Bus->RefreshPosition(0));
    const int32 K = 38;
    Bodies[K]->UnregisterComponent();
    const FVector Parked(-66000, 61000, 307);
    Bodies[K]->SetWorldLocation(Parked);
    TestTrue(TEXT("Temporarily unregistered position"), Bus->RefreshPosition(Handles[K]));
    Received.Reset();
    Bus->SweepStats = {};
    Query(Parked, Parked, 12, EInteractionGroup::All);
    TestTrue(TEXT("No false negative during unregistration"),
             Received == TArray<int32>{Handles[K]} && Bus->SweepStats.Linear == 1);
    Bodies[K]->RegisterComponent();
    TestTrue(TEXT("Resync same handle"), Bus->RefreshPosition(Handles[K]) && Bus->RefreshPosition(Handles[K]));
    Bodies[K]->SetWorldLocation(Parked + FVector(4000, 0, 0));
    Received.Reset();
    Bus->SweepStats = {};
    Query(Parked, Parked, 10, EInteractionGroup::All);
    Query(Bodies[K]->GetComponentLocation(), Bodies[K]->GetComponentLocation(), 10, EInteractionGroup::All);
    TestTrue(TEXT("Automatic movement tracking resumes once"),
             Received == TArray<int32>{Handles[K]} && Bus->SweepStats.Indexed == 2);

    // A receiver unregisters another recipient and moves before dispatching a nested pulse.
    const FVector Far(-48000, 48000, 0);
    Bodies[0]->SetWorldLocation(Far);
    Bodies[1]->SetWorldLocation(Far);
    Bus->Unregister(Handles[0]);
    Handles[0] = Bus->Register(Bodies[0], EInteractionGroup::Object,
        FInteractionReceiver::CreateWeakLambda(Anchor, [&](const FInteractionEvent &, const FInteractionPath &) {
            Bus->Unregister(Handles[1]);
            Bodies[0]->SetWorldLocation(FVector::ZeroVector);
            Bodies[2]->SetWorldLocation(Far);
            Query(Far, Far, 30, EInteractionGroup::All);
        }));
    Received.Reset();
    Query(Far, Far, 30, EInteractionGroup::All);
    TestTrue(TEXT("Nested pulse sees new membership, invalidated target skipped"),
             Received == TArray<int32>{Handles[2]});
    FString Directory;
    if (!FParse::Value(FCommandLine::Get(), TEXT("GroveProof="), Directory))
        Directory = FPaths::ProjectSavedDir() / TEXT("GIS/Proof");
    IFileManager::Get().MakeDirectory(*Directory, true);
    TestTrue(TEXT("Save timings"), FFileHelper::SaveStringToFile(Csv, *(Directory / TEXT("Spatial.csv")),
                                                               FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
    UE_LOG(LogTemp, Display, TEXT("GIS_SPATIAL endpoints=%d queries=%d hits=%d"), Count, Queries, Reference.Num());
    return true;
}
#endif
