#include "Interaction/PresentationPlayer.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/DirectionalLight.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "UnrealClient.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RenderTimer.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Sound/SoundWave.h"
#include "DynamicRHI.h"
#include "RHI.h"

namespace GroveReview
{
using namespace GroveTags;
using FC = UInteractionComponent;
using FD = UInteractionDefinition;
const FString Base = TEXT("/GroveInteraction/Presentation/");
FString Output()
{
    FString Out;
    if (!FParse::Value(FCommandLine::Get(), TEXT("GroveProof="), Out))
        Out = FPaths::ProjectSavedDir() / TEXT("GIS/Proof");
    IFileManager::Get().MakeDirectory(*Out, true);
    return Out;
}
UWorld *World()
{
    for (auto &Context : GEngine->GetWorldContexts())
        if (Context.WorldType == EWorldType::Game || Context.WorldType == EWorldType::PIE)
            return Context.World();
    return nullptr;
}
struct FStage
{
    UWorld *W = nullptr;
    UInteractionSubsystem *Bus = nullptr;
    ACameraActor *Camera = nullptr;
    TArray<TWeakObjectPtr<AActor>> All;
    TArray<FC *> Items;
    FString Out;
    void Aim(FVector At, float Distance, bool High = false)
    {
        auto Eye = At + (High ? FVector(.03, -.63, .97) : FVector(.35, -1, .36)) * Distance;
        Camera->SetActorLocationAndRotation(Eye, (At - Eye).Rotation());
    }
    AStaticMeshActor *Mesh(FString Shape, FVector Position, FVector Scale = FVector(1))
    {
        auto *A = W->SpawnActor<AStaticMeshActor>(Position, FRotator::ZeroRotator);
        All.Add(A);
        auto *M = A->GetStaticMeshComponent();
        M->SetMobility(EComponentMobility::Movable);
        UStaticMesh *SM = LoadObject<UStaticMesh>(
            nullptr, *(Shape.StartsWith(TEXT("/")) ? Shape : Base + TEXT("Meshes/SM_") + Shape));
        if (!SM)
            UE_LOG(LogTemp, Error, TEXT("GIS_MISSING %s"), *Shape);
        M->SetStaticMesh(SM);
        M->SetWorldScale3D(Scale);
        return A;
    }
    bool Init()
    {
        W = World();
        if (!W || !W->GetFirstPlayerController())
            return false;
        Out = Output();
        Bus = W->GetSubsystem<UInteractionSubsystem>();
        Camera = W->SpawnActor<ACameraActor>();
        All.Add(Camera);
        auto *Cam = Camera->GetCameraComponent();
        Cam->SetFieldOfView(48);
        Cam->bConstrainAspectRatio = false;
        auto &PP = Cam->PostProcessSettings;
        PP.bOverride_AutoExposureMethod = true;
        PP.AutoExposureMethod = AEM_Manual;
        PP.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
        PP.AutoExposureApplyPhysicalCameraExposure = false;
        PP.bOverride_AutoExposureBias = true;
        PP.AutoExposureBias = -.35f;
        PP.bOverride_MotionBlurAmount = true;
        PP.MotionBlurAmount = 0;
        PP.bOverride_BloomIntensity = true;
        PP.BloomIntensity = .42f;
        auto *PC = W->GetFirstPlayerController();
        PC->SetViewTarget(Camera);
        if (PC->GetPawn())
        {
            PC->GetPawn()->SetActorHiddenInGame(true);
            PC->GetPawn()->SetActorEnableCollision(false);
        }
        for (int i = 0; i < 3; ++i)
        {
            auto *Sun = W->SpawnActor<ADirectionalLight>();
            All.Add(Sun);
            auto *L = CastChecked<UDirectionalLightComponent>(Sun->GetLightComponent());
            L->SetMobility(EComponentMobility::Movable);
            L->SetWorldRotation(FRotator(i == 0 ? -51 : -22, i == 0 ? 126 : (i == 1 ? -63 : 21), 0));
            L->SetCastShadows(i == 0);
            L->SetIntensity(i == 0 ? 4.3f : i == 1 ? 2.2f : 1.1f);
            L->SetLightColor(i == 0 ? FLinearColor(1, .78f, .57f) : FLinearColor(.44f, .7f, 1));
        }
        auto *Floor = Mesh(TEXT("/Engine/BasicShapes/Cube"), FVector(0, 0, -51), FVector(180, 180, 1));
        Floor->GetStaticMeshComponent()->SetMaterial(
            0, LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_Floor"))));
        Aim(FVector(0, 0, 76), 513);
        return true;
    }
    FC *Add(FString Preset, FVector Where = FVector::ZeroVector, FString Shape = TEXT("Moraine"), float Size = 1)
    {
        auto *Object = Mesh(Shape, Where, FVector(Size));
        auto *C = NewObject<FC>(Object);
        if (!Preset.IsEmpty())
            C->Definition = LoadObject<FD>(nullptr, *GroveLook::PresetPath(Preset));
        Items.Add(C);
        return C;
    }
    void Reset()
    {
        for (auto *C : Items)
            if (IsValid(C))
                C->ResetInteraction();
    }
    void Shutdown()
    {
        if (Bus)
            Bus->CanAdvance.Unbind();
        for (auto A : All)
            if (A.IsValid())
                A->Destroy();
        All.Reset();
        Items.Reset();
    }
};
const TCHAR *Types[] = {TEXT("Freeze"), TEXT("Burn"),       TEXT("Explode"), TEXT("Break"),      TEXT("Collapse"),
                        TEXT("Impact"), TEXT("AreaEffect"), TEXT("Push"),    TEXT("Extinguish"), TEXT("Regenerate")};
struct FFilm : FStage
{
    int32 Case = 0, Frame = -1, Num = 0, MaxCase = 12;
    uint64 Last = 0;
    bool Peak = false, Record = false;
    FC *C = nullptr;
    bool Tick(FAutomationTestBase &Test)
    {
        if (Last == GFrameCounter)
            return false;
        Last = GFrameCounter;
        if (Frame < 0)
        {
            if (!Test.TestTrue(TEXT("World and camera"), Init()))
                return true;
            FParse::Value(FCommandLine::Get(), TEXT("GroveCases="), MaxCase);
            MaxCase = FMath::Clamp(MaxCase, 1, 12);
            Record = FParse::Param(FCommandLine::Get(), TEXT("GroveRecord"));
            if (FParse::Param(FCommandLine::Get(), TEXT("GroveAudit")))
            {
                auto &Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
                Registry.WaitForCompletion();
                TArray<FAssetData> Assets;
                Registry.GetAssetsByPath("/GroveInteraction", Assets, true);
                int Styles = 0, Sounds = 0, Effects = 0, Presets = 0, Materials = 0;
                for (const auto &Entry : Assets)
                {
                    auto *O = Entry.GetAsset();
                    if (!Test.TestNotNull(*Entry.PackageName.ToString(), O))
                        continue;
                    if (auto *Style = Cast<UInteractionPresentationDefinition>(O))
                    {
                        Styles++;
                        Test.TestTrue(TEXT("Track content"), Style->Diagnose().IsEmpty());
                    }
                    if (auto *Wave = Cast<USoundWave>(O))
                    {
                        Sounds++;
                        Test.TestTrue(TEXT("Wave content"), Wave->Duration > 0);
                    }
                    if (O->IsA<UNiagaraSystem>())
                        Effects++;
                    if (O->IsA<UInteractionDefinition>())
                        Presets++;
                    if (O->IsA<UMaterialInterface>())
                        Materials++;
                }
                UE_LOG(LogTemp, Display,
                       TEXT("GIS_COOK_LOAD assets=%d styles=%d presets=%d materials=%d audio=%d niagara=%d"),
                       Assets.Num(), Styles, Presets, Materials, Sounds, Effects);
                Test.TestTrue(TEXT("Packaged library"),
                              Styles >= 14 && Sounds >= 12 && Effects >= 16 && Presets >= 9 && Materials >= 21);
            }
            Frame = 0;
        }
        if (Frame == 0)
        {
            bool Tree = Case == 4 || Case == 5;
            const TCHAR *Presets[] = {TEXT("FrostStone"), TEXT("DryGrass"),   TEXT("PowderBarrel"), TEXT("Rock"),
                                      TEXT("FireTree"),   TEXT("FireTree"),   TEXT("FirePatch"),    TEXT("PushTarget"),
                                      TEXT("DryGrass"),   TEXT("FrostStone"), TEXT("FrostStone"),   TEXT("HotRock")};
            bool High = FParse::Param(FCommandLine::Get(), TEXT("GroveHigh"));
            Aim(Tree ? FVector(220, 0, 220) : FVector(Case == 7 ? 120 : 24, 0, Case == 6 ? 0 : 75),
                Tree        ? 1120
                : Case == 6 ? 895
                : Case == 2 ? 960
                : Case == 7 ? 760
                : Case == 1 ? 695
                            : 510,
                High);
            bool Push = Case == 7;
            C = Add(Presets[Case], Push ? FVector(0, 0, 55) : FVector::ZeroVector,
                    Tree   ? TEXT("WestPine")
                    : Push ? TEXT("/Engine/BasicShapes/Cube")
                           : TEXT("Moraine"));
            if (!Test.TestTrue(TEXT("Installed preset"), C->Definition != nullptr))
                return true;
            if (Tree)
            {
                auto *Pine = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                auto *Leaves = LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_GI_Needles")));
                Test.TestTrue(TEXT("Two slots including masked crown"), Pine->GetNumMaterials() >= 2 &&
                              Leaves && Leaves->GetBlendMode() == BLEND_Masked);
                Pine->SetMaterial(1, Leaves);
            }
            if (Push)
            {
                auto *Cube = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                Cube->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_Rust"))));
                Cube->SetSimulatePhysics(true);
            }
            C->RegisterComponent();
            if (!Test.TestTrue(TEXT("Registered"), C->GetHandle() != 0))
                return true;
            if (Case == 10)
            {
                auto *B = C->Instances.FindRef("Freeze").Get();
                B->LoadedStyle =
                    LoadObject<UInteractionPresentationDefinition>(nullptr, *GroveLook::ProfilePath(TEXT("BlackIce")));
            }
            Peak = false;
        }
        if (Frame < 30)
            W->GetFirstPlayerController()->SetViewTarget(Camera);
        auto FireAt = [&](FGameplayTag In, int Power = 30) {
            C->InteractAt(In, Power, FVector(1, 0, 0), FVector(31, -78, 72), FVector(0, -1, 0));
        };
        if (Frame == 20)
        {
            switch (Case)
            {
            case 0:
            case 9:
            case 10:
                FireAt(Ice);
                break;
            case 1:
            case 8:
            case 11:
                FireAt(Heat);
                break;
            case 2:
                FireAt(Fire);
                break;
            case 3:
            case 7:
                FireAt(Impact);
                break;
            case 4:
            case 5:
                FireAt(FireImpact);
                break;
            case 6:
                C->InteractAt(FireImpact, 30, FVector::ForwardVector, FVector::ZeroVector, FVector::UpVector);
                break;
            }
        }
        if (Case == 9 && Frame == 48)
        {
            FireAt(Impact, 29);
            Test.TestTrue(TEXT("29 frozen intact"), C->Tags.HasTag(Frozen) && !C->Tags.HasTag(Broken));
        }
        if ((Case == 9 || Case == 11) && Frame == 59)
            FireAt(Impact);
        if ((Case == 8 || Case == 10) && Frame == 65)
            FireAt(Water);
        if (Case == 6 && Frame == 94)
            C->InteractAt(FireImpact, 30, FVector::ForwardVector, FVector(165, 40, 0), FVector::UpVector);
        if (Frame == 144 && Case == 1)
            FireAt(Water);
        const int32 End[] = {166, 181, 119, 86, 176, 135, 266, 65, 132, 186, 130, 128};
        const TCHAR *Expected = Case >= 10 ? Types[Case == 10 ? 0 : 3] : Types[Case];
        if (C->Visuals)
        {
            for (auto &V : C->Visuals->Clips)
                if (V.Started && V.Style.IsValid() && (Case >= 10 || V.Style->GetName().EndsWith(Expected)))
                    Peak = true;
        }
        if (Frame == 40 && (Case == 4 || Case == 5))
            Test.TestTrue(TEXT("Only the trunk receives the coat"), C->Visuals &&
                          C->Visuals->IsCoatedSlot(0) && !C->Visuals->IsCoatedSlot(1));
        if (Frame == End[Case])
        {
            Test.TestTrue(FString::Printf(TEXT("Rendered resources %s"), Expected), Peak);
            if (Case == 9)
                Test.TestTrue(TEXT("Regenerated"),
                              !C->GetOwner()->IsHidden() && C->GetOwner()->GetActorEnableCollision());
            if (Case == 2)
                Test.TestTrue(TEXT("Single blast"), C->Explosions == 1);
            if (Case == 0)
                Test.TestTrue(TEXT("Natural melt"), !C->Tags.HasTag(Frozen));
            C->ResetInteraction();
            Test.TestTrue(
                TEXT("Hard release"),
                !C->Visuals &&
                    !CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent())->GetOverlayMaterial());
        }
        bool Save = Record || Frame == 17 || Frame == 22 || Frame == 30 || Frame == 40 || Frame == 54 || Frame == 63 ||
                    Frame == 75 || Frame == 95 || Frame == 129 || Frame == End[Case] + 10;
        if (Save)
        {
            FString Path = Out / FString::Printf(TEXT("V%02d_%04d.png"), Case + 1, Frame);
            FScreenshotRequest::RequestScreenshot(Path, false, false);
            ++Num;
        }
        if (Frame % 6 == 0)
            UE_LOG(LogTemp, Display, TEXT("GIS_SHOT %d %d objects=%d tags=%s"), Case + 1, Frame,
                   C->Visuals ? C->Visuals->Count() : 0, *C->Tags.ToStringSimple());
        if (++Frame > End[Case] + 13)
        {
            UE_LOG(LogTemp, Display, TEXT("GIS_FILM case=%d name=%s peak=%d restored=%d"), Case + 1, Expected, Peak,
                   !C->Visuals);
            C->GetOwner()->Destroy();
            Items.Reset();
            C = nullptr;
            Frame = 0;
            if (++Case >= MaxCase)
            {
                Shutdown();
                UE_LOG(LogTemp, Display, TEXT("GIS_CAPTURED %d"), Num);
                return true;
            }
        }
        return false;
    }
};
} // namespace GroveReview
GROVEINTERACTION_API void GroveQueueFilm(FAutomationTestBase *Test)
{
    auto Film = MakeShared<GroveReview::FFilm>();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Film, Test] { return Film->Tick(*Test); }));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveFilm, "GroveInteraction.Film",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveFilm::RunTest(const FString &)
{
    GroveQueueFilm(this);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveCompare, "GroveInteraction.Compare",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveCompare::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.Init())
        return false;
    auto *C = Stage.Add("FrostStone");
    C->RegisterComponent();
    auto *M = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
    UStaticMesh *Original = M->GetStaticMesh();
    auto *External = M->GetMaterial(0);
    auto *Q = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    int Previous = Q->GetInt();
    for (int I = 0; I < 5; ++I)
    {
        Q->Set(I == 2 ? 1 : I == 4 ? 0 : 2, ECVF_SetByCode);
        C->ResetInteraction();
        if (I == 1 || I == 3)
            for (auto &It : C->Instances)
            {
                It.Value->Presentation = I == 1 ? EGrovePresentation::Silent : EGrovePresentation::Custom;
                It.Value->Style = nullptr;
                It.Value->LoadedStyle = GroveLook::Profile(It.Value);
            }
        FString Trace;
        auto Call = [&](FGameplayTag T, int Power = 30) {
            C->Interact(T, Power, FVector::ForwardVector);
            Trace += FString::Printf(TEXT("%d%d%d%d"), C->Tags.HasTag(Frozen), C->Tags.HasTag(Broken),
                                     C->GetOwner()->IsHidden(), C->GetOwner()->GetActorEnableCollision());
        };
        Call(Impact);
        Call(Ice);
        Call(Impact, 29);
        Call(Water);
        Call(Ice);
        Call(Impact);
        TestEqual(TEXT("State sequence"), Trace, FString("000110011001000110010110"));
        UE_LOG(LogTemp, Display, TEXT("GIS_TRACE mode=%d states=%s"), I, *Trace);
        for (int j = 0; j < 35; j++)
            Stage.Bus->Tick(.1f);
        TestFalse(TEXT("Recovery"), C->GetOwner()->IsHidden());
    }
    Q->Set(Previous, ECVF_SetByCode);
    C->ResetInteraction();
    if (!GUsingNullRHI && Previous > 0)
    {
        auto *Masked = LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_GI_Needles")));
        auto *Second = M->GetMaterial(1);
        TestTrue(TEXT("Non-opaque fixture"), M->GetNumMaterials() >= 2 && Masked && Masked->GetBlendMode() == BLEND_Masked);
        M->SetMaterial(1, Masked);
        const auto At = M->GetComponentLocation();
        C->InteractAt(Ice, 30, FVector::ForwardVector, At + FVector(23,0,5), FVector::UpVector);
        auto *Player = C->Visuals.Get();
        if (TestNotNull(TEXT("Active frost"), Player))
        {
            TestTrue(TEXT("Mixed slots"), Player->IsCoatedSlot(0) && !Player->IsCoatedSlot(1));
            const auto Local = M->GetComponentTransform().InverseTransformPosition(At + FVector(23,0,5));
            M->SetWorldLocation(At + FVector(128,0,0));
            Stage.Bus->Tick(.1f);
            TestTrue(TEXT("Local contact follows movement"), Player->Clips.ContainsByPredicate([&](auto &Clip) {
                return Clip.ContactBound && Clip.LocalContact.Equals(Local, .001);
            }));
            M->SetWorldLocation(At);
            M->SetMaterial(1, Second);
            M->SetOverlayMaterial(External, true, 0);
            Stage.Bus->Tick(.1f);
            TestTrue(TEXT("Yield only the occupied slot"), !Player->IsCoatedSlot(0) && Player->IsCoatedSlot(1));
            M->SetOverlayMaterial(nullptr, true, 0);
            Stage.Bus->Tick(.1f);
            TestTrue(TEXT("Reacquire released slot"), Player->IsCoatedSlot(0) && Player->IsCoatedSlot(1));
            M->SetOverlayMaterial(External);
            Stage.Bus->Tick(.1f);
            TestFalse(TEXT("External overlay wins"), Player->HasPreviewSurface());
            M->SetOverlayMaterial(nullptr);
            Stage.Bus->Tick(.1f);
            TestTrue(TEXT("Reacquire after external overlay"), Player->HasPreviewSurface());
        }
        C->ResetInteraction();
        TestTrue(TEXT("No surface ownership leak"), Stage.Bus->SurfaceOwners.IsEmpty());
        auto *Regen = C->Instances.FindRef("Regenerate").Get();
        if (TestNotNull(TEXT("Regeneration profile"), Regen) && Regen->LoadedStyle)
        {
            auto *Look = DuplicateObject<UInteractionPresentationDefinition>(Regen->LoadedStyle.Get(), Regen);
            Regen->LoadedStyle = Look;
            for (auto &Track : Look->Tracks)
                if (Track.Module == EGroveModule::Reveal)
                    Track.Mesh = Original;
            C->Interact(Ice, 30, FVector::ForwardVector);
            C->Interact(Impact, 30, FVector::ForwardVector);
            int32 VisibleScans = 0;
            if (C->Visuals)
                for (const auto &Clip : C->Visuals->Clips)
                    if (Clip.Track.Module == EGroveModule::Reveal && Clip.Started)
                        ++VisibleScans;
            TestEqual(TEXT("Both outline and regeneration exist before unbinding"), VisibleScans, 2);
            M->SetStaticMesh(nullptr);
            Stage.Bus->Tick(.2f);
            TestTrue(TEXT("Missing mesh never spawns reveal"), C->Visuals &&
                      !C->Visuals->Clips.ContainsByPredicate([](const auto &Clip) {
                          return Clip.Track.Module == EGroveModule::Reveal && Clip.Started;
                      }));
            M->SetStaticMesh(Original);
            Stage.Bus->Tick(.2f);
            TestTrue(TEXT("Only active scan rebinds"), C->Visuals && C->Visuals->Clips.ContainsByPredicate([](const auto &Clip) {
                return Clip.Track.Module == EGroveModule::Reveal && Clip.Started &&
                       Clip.Track.Phase == EGroveVisualPhase::Active && Clip.Age >= .39f;
            }));
        }
        C->ResetInteraction();
        UE_LOG(LogTemp, Display, TEXT("GIS_V140_COMPARE mixed+overlay+motion+reveal checked"));
    }
    M->SetOverlayMaterial(External);
    C->Interact(Ice, 30, FVector::ForwardVector);
    C->ResetInteraction();
    TestTrue(TEXT("Keep external overlay"), M->GetOverlayMaterial() == External);
    M->SetOverlayMaterial(nullptr);
    for (int I = 0; I < 20; I++)
    {
        C->Interact(Ice, 30, FVector::ForwardVector);
        if (I == 0 && !GUsingNullRHI)
        {
            TestTrue(TEXT("Applied frost"), C->Visuals && C->Visuals->HasPreviewSurface());
            M->SetStaticMesh(nullptr);
            Stage.Bus->Tick(.2f);
            M->SetStaticMesh(Original);
            Stage.Bus->Tick(.2f);
            TestTrue(TEXT("Frost rebound"), C->Visuals && C->Visuals->HasPreviewSurface());
            M->SetOverlayMaterial(External);
            Stage.Bus->Tick(.1f);
            C->ResetInteraction();
            TestTrue(TEXT("Respects late replacement"), M->GetOverlayMaterial() == External);
            M->SetOverlayMaterial(nullptr);
        }
        else
        {
            C->Interact(Impact, 30, FVector::ForwardVector);
            Stage.Bus->Tick(.1f);
            C->ResetInteraction();
        }
        TestTrue(TEXT("No residue"), !C->Visuals && !M->GetOverlayMaterial() && !C->GetOwner()->IsHidden());
    }
    Stage.Shutdown();
    return true;
}
#include "NiagaraSystemInstanceController.h"
#include "NiagaraSystemInstance.h"
#include "NiagaraEmitterInstance.h"
namespace GroveReview
{
struct FMeasure : FStage
{
    int Group = -1, Frame = 0, Quality = 0, Count = 0, Running = 0, Particles = 0, Nodes = 0, Drops = 0;
    double Start = 0, Trigger = 0, Memory = 0;
    TArray<double> Game, Render, Gpu;
    uint64 Last = 0;
    FString Csv;
    bool Tick(FAutomationTestBase &Test)
    {
        if (Last == GFrameCounter)
            return false;
        Last = GFrameCounter;
        if (Group < 0)
        {
            if (!Test.TestTrue(TEXT("Perf world"), Init()))
                return true;
            Group = 0;
            Csv = TEXT("quality,objects,scenario,active,seconds,frames,game_ms,p95_game_ms,render_ms,p95_render_ms,gpu_"
                       "ms,p95_gpu_ms,particle_peak,node_peak,texture_MiB,discarded,after\n");
        }
        const int Scenario = (Group / 3) % 4;
        if (!Frame)
        {
            Count = Group < 12 ? 100 : Group < 24 ? 500 : 1000;
            Quality = Group % 3;
            IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"))->Set(Quality, ECVF_SetByConsole);
            Running = !Scenario ? 0 : Scenario == 1 ? Count / 10 : Count;
            Aim(FVector(0, 0, 90), 1450, true);
            for (int i = 0; i < Count; ++i)
            {
                int width = FMath::CeilToInt(FMath::Sqrt(float(Count)));
                float step = Scenario == 3 ? 9 : 82;
                auto *O = Add(TEXT("FrostStone"),
                              FVector((i % width - width * .5f) * step, (i / width - width * .5f) * step, 5),
                              TEXT("Moraine"), .28f);
                O->RegisterComponent();
                auto *B = O->Instances.FindRef("Freeze").Get();
                B->Lifetime = Scenario == 2 ? 1.4f : 65.f;
            }
            Game.Reset();
            Render.Reset();
            Gpu.Reset();
            Particles = Nodes = Drops = 0;
            Memory = 0;
            Trigger = -100;
            Start = FPlatformTime::Seconds() + 3;
            UE_LOG(LogTemp, Display, TEXT("GIS_MEASURE %d n=%d q=%d mode=%d"), Group, Count, Quality, Scenario);
        }
        double Age = FPlatformTime::Seconds() - Start;
        if (Trigger < 0 || (Scenario == 2 && Age - Trigger >= 2.5))
        {
            for (int i = 0; i < Running; ++i)
                Items[i]->Interact(Ice, 30);
            Trigger = FMath::Max(.01, Age);
        }
        ++Frame;
        if (Age < 0)
            return false;
        Game.Add(FPlatformTime::ToMilliseconds(GGameThreadTime));
        Render.Add(FPlatformTime::ToMilliseconds(GRenderThreadTime));
        Gpu.Add(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
        if (Frame % 12 == 0 || Frame == 2)
        {
            int Total = 0, Parts = 0, Lost = 0;
            for (auto *O : Items)
                if (auto *Player = O->Visuals.Get())
                {
                    Total += Player->Count();
                    Lost += Player->Dropped;
                    for (auto &C : Player->Clips)
                        if (auto *N = Cast<UNiagaraComponent>(C.Node.Get()))
                            if (auto Ctrl = N->GetSystemInstanceController(); Ctrl && Ctrl->IsValid())
                            {
                                Ctrl->WaitForConcurrentTickAndFinalize(false);
                                if (auto *Inst = Ctrl->GetSystemInstance_Unsafe())
                                    for (auto &E : Inst->GetEmitters())
                                        Parts += E->GetNumParticles();
                            }
                }
            Particles = FMath::Max(Particles, Parts);
            Nodes = FMath::Max(Nodes, Total);
            Drops = FMath::Max(Drops, Lost);
            FTextureMemoryStats Mem;
            RHIGetTextureMemoryStats(Mem);
            Memory = FMath::Max(Memory, double(Mem.StreamingMemorySize + Mem.NonStreamingMemorySize) / (1024. * 1024.));
        }
        if (Age < 30)
            return false;
        for (auto *O : Items)
            O->GetOwner()->Destroy();
        Items.Reset();
        All.SetNum(5);
        int After = 0;
        for (auto &P : Bus->VisualCounts)
            After += FMath::Abs(P.Value);
        Test.TestEqual(TEXT("Budget released"), After, 0);
        Csv += FString::Printf(TEXT("%d,%d,%d,%d,%.3f,%d"), Quality, Count, Scenario, Running, Age, Game.Num());
        for (auto *Stats : {&Game, &Render, &Gpu})
        {
            Stats->Sort();
            Csv += FString::Printf(TEXT(",%.4f,%.4f"), (*Stats)[Stats->Num() / 2],
                                   (*Stats)[FMath::FloorToInt(.95 * Stats->Num())]);
        }
        Csv += FString::Printf(TEXT(",%d,%d,%.1f,%d,%d\n"), Particles, Nodes, Memory, Drops, After);
        FFileHelper::SaveStringToFile(Csv, *(Out / TEXT("Performance.csv")),
                                      FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        Frame = 0;
        if (++Group == 36)
        {
            Shutdown();
            return true;
        }
        return false;
    }
};
} // namespace GroveReview
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveMeasure, "GroveInteraction.Measure",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveMeasure::RunTest(const FString &)
{
    auto Run = MakeShared<GroveReview::FMeasure>();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Run] { return Run->Tick(*this); }));
    return true;
}
#endif
