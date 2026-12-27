#include "Interaction/PresentationPlayer.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "GroveFootprint.h"
#include "GroveGround.h"
#include "GroveFragmentMotion.h"
#include "GroveRunoff.h"
#include "GroveFrostRenderer.h"
#include "GroveFuelPath.h"
#include "Engine/Texture2D.h"
#include "Engine/VolumeTexture.h"
#include "Components/PointLightComponent.h"
#if WITH_EDITOR
#include "TextureCompiler.h"
#include "StaticMeshCompiler.h"
#endif
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/DirectionalLight.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/GarbageCollection.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "UnrealClient.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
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
    // Keep exactly the shader resources that were prepared for this test, not a
    // game-wide cache. Between rounds there may be no actors holding the profile.
    TArray<TStrongObjectPtr<UMaterialInterface>> PreparedFrost;
    UWorld *W = nullptr;
    UInteractionSubsystem *Bus = nullptr;
    ACameraActor *Camera = nullptr;
    TWeakObjectPtr<UStaticMeshComponent> FloorBody;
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
    bool Init(bool PrepareFrost = false)
    {
        W = World();
        if (!W || !W->GetFirstPlayerController())
            return false;
#if WITH_EDITOR
        if (PrepareFrost && !GUsingNullRHI)
        {
            // The synchronous batch proof runs a whole simulated day within a
            // single engine tick. Only warm test assets before that tick. No
            // render or shader wait is allowed on a gameplay hit.
            for (const TCHAR *Key : {TEXT("Materials/M_GI_Surface"), TEXT("Materials/M_GI_IceBatch")})
            {
                auto *Material = LoadObject<UMaterialInterface>(nullptr, *(Base + Key));
                if (!Material)
                    return false;
                PreparedFrost.Emplace(Material);
                Material->EnsureIsComplete();
                if (!Material->IsComplete() || Material->IsCompiling())
                    return false;
                UE_LOG(LogTemp, Display, TEXT("GIS_WARM material=%s ready=%d compiling=%d"), Key,
                       int(Material->IsComplete()), int(Material->IsCompiling()));
            }
        }
#endif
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
        FloorBody = Floor->GetStaticMeshComponent();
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
    // Synchronous checks may simulate several seconds before the next world step.
    // Establish the same floor for all of them, before adding any interactive props.
    // Film, profiling and gameplay never use this fixture-only barrier.
    bool InitSynchronous(FAutomationTestBase &Test, bool PrepareFrost = false)
    {
        if (!Init(PrepareFrost))
            return false;
        if (!GUsingNullRHI && !PrepareGround(Test))
        {
            Shutdown();
            return false;
        }
        return true;
    }
    bool PrepareGround(FAutomationTestBase &Test)
    {
        // This test runs synchronously, before the next world step. New editor
        // projects may still be compiling the engine cube's collision data.
        auto *Deck = FloorBody.Get();
        if (!Test.TestNotNull(TEXT("Test ground is available"), Deck))
            return false;
        auto TraceFloor = [&]() {
            FHitResult Hit;
            return GroveGround::Probe(W, Camera, Hit, FVector(0,-76,107), FVector(0,-76,-1084), .57)
                && Hit.GetComponent() == Deck;
        };
        const bool Immediate = TraceFloor();
        if (!Immediate)
        {
#if WITH_EDITOR
            UStaticMesh *Meshes[] = { Deck->GetStaticMesh() };
            FStaticMeshCompilingManager::Get().FinishCompilation(Meshes);
#endif
            Deck->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
            Deck->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
            Deck->RecreatePhysicsState();
        }
        UE_LOG(LogTemp, Display, TEXT("GIS_TEST_FLOOR initial=%d ready=%d physics=%d"),
               Immediate, TraceFloor(), Deck->IsPhysicsStateCreated());
        return Test.TestTrue(TEXT("The test floor is traceable"), TraceFloor());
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
        PreparedFrost.Reset();
    }
};
// Reconstruct the shader signal from the public instance buffer and page
// material, not from the cached C++ copy of the coating.
float ReadCoverage(UInstancedStaticMeshComponent *Batch, int32 Index)
{
    if (!Batch || Index < 0 || Batch->NumCustomDataFloats != FGroveFrostSlot::Width)
        return -1;
    const int32 Offset = Index * FGroveFrostSlot::Width + FGroveFrostSlot::Coverage;
    const auto &Data = Batch->PerInstanceSMCustomData;
    if (!Data.IsValidIndex(Offset+2))
        return -1;
    float Time = 0;
    if (Data[Offset+1] && (!Batch->GetMaterial(0) || !Batch->GetMaterial(0)->GetScalarParameterValue(
            FMaterialParameterInfo(TEXT("GroveFrostTime")), Time)))
        return -1;
    float Delta = Time - Data[Offset+2];
    if (Delta < -64.f)
        Delta += 128.f;
    return FMath::Clamp(Data[Offset] + Data[Offset+1]*FMath::Max(Delta, 0.f), 0.f, 1.f);
}
const TCHAR *Types[] = {TEXT("Freeze"), TEXT("Burn"),       TEXT("Explode"), TEXT("Break"),      TEXT("Collapse"),
                        TEXT("Impact"), TEXT("AreaEffect"), TEXT("Push"),    TEXT("Extinguish"), TEXT("Regenerate")};
struct FFilm : FStage
{
    int32 Case = 0, Frame = -1, Num = 0, MaxCase = 12;
    int32 PeakPieces = 0, PeakBranches = 0;
    uint64 Last = 0;
    bool Peak = false, Record = false, ReferenceModels = false;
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
            ReferenceModels = FParse::Param(FCommandLine::Get(), TEXT("GroveOriginalFixtures"));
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
            Aim(Tree ? FVector(220, 0, ReferenceModels ? 220 : 261) : FVector(Case == 7 ? 120 : 24, 0, Case == 6 ? 0 : 75),
                Tree        ? (ReferenceModels ? 1120 : 1230)
                : Case == 6 ? 895
                : Case == 2 ? (ReferenceModels ? 960 : 1060)
                : Case == 7 ? 760
                : Case == 1 ? 695
                            : 510,
                High);
            const bool Push = Case == 7;
            const bool Cask = Push || Case == 2 || Case == 8;
            const FString Model = ReferenceModels ?
                (Tree ? TEXT("WestPine") : Push ? TEXT("/Engine/BasicShapes/Cube") : TEXT("Moraine")) :
                (Tree ? TEXT("GroveFir") : Cask ? TEXT("GroveCask") : TEXT("Ridge"));
            C = Add(Presets[Case], Push ? FVector(0, 0, ReferenceModels ? 55 : 4) : FVector::ZeroVector, Model);
            if (Case == 6 && !ReferenceModels)
                C->GetOwner()->GetRootComponent()->SetVisibility(false);
            if (!ReferenceModels && !Tree && !Push && Case != 6)
            {
                C->Fracture = LoadObject<UGroveFracturePattern>(nullptr, *(Base +
                    (Cask ? TEXT("Fractures/DA_GroveCask") : TEXT("Fractures/DA_Ridge"))));
                C->GroundContactMaterial = LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_GI_Seat")));
                const auto *RootMesh = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                if (!Test.TestTrue(TEXT("Compatible embedded fragments"), C->Fracture &&
                                   C->Fracture->Fits(RootMesh->GetStaticMesh())))
                    return true;
            }
            if (!Test.TestTrue(TEXT("Installed preset"), C->Definition != nullptr))
                return true;
            if (Tree)
            {
                auto *Pine = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                auto *Leaves = LoadObject<UMaterialInterface>(nullptr, *(Base + (ReferenceModels ?
                    TEXT("Materials/M_GI_Needles") : TEXT("Materials/M_Sprigs"))));
                Test.TestTrue(TEXT("Two slots including masked crown"), Pine->GetNumMaterials() >= 2 &&
                              Leaves && Leaves->GetBlendMode() == BLEND_Masked);
                Pine->SetMaterial(1, Leaves);
            }
            if (Push)
            {
                auto *Cube = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                if (ReferenceModels)
                    Cube->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_Rust"))));
                Cube->SetSimulatePhysics(true);
            }
            C->RegisterComponent();
            if (Tree && !ReferenceModels)
                if (auto *Fall = Cast<UCollapseBehavior>(C->Instances.FindRef(TEXT("Collapse")).Get()))
                    Fall->TerrainRadius = 49.f;
            if (!Test.TestTrue(TEXT("Registered"), C->GetHandle() != 0))
                return true;
            if (Case == 10)
            {
                auto *B = C->Instances.FindRef("Freeze").Get();
                B->LoadedStyle =
                    LoadObject<UInteractionPresentationDefinition>(nullptr, *GroveLook::ProfilePath(TEXT("BlackIce")));
            }
            Peak = false;
            PeakPieces = PeakBranches = 0;
        }
        if (Frame < 30)
            W->GetFirstPlayerController()->SetViewTarget(Camera);
        auto FireAt = [&](FGameplayTag In, int Power = 30) {
            auto *Body = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
            FHitResult Contact;
            const FVector Eye = Camera->GetActorLocation();
            const FVector AimPoint = Body->Bounds.Origin -
                FVector(0, 0, (Case == 4 || Case == 5) ? Body->Bounds.BoxExtent.Z * .49 : 0.);
            FCollisionQueryParams Query(SCENE_QUERY_STAT(GroveFixture), true);
            if (!ReferenceModels && Body->LineTraceComponent(Contact, Eye, AimPoint + (AimPoint - Eye).GetSafeNormal() * 100., Query))
                C->InteractAt(In, Power, FVector::ForwardVector, Contact.ImpactPoint, Contact.ImpactNormal);
            else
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
            int32 Moving = 0, Branches = 0;
            for (auto &V : C->Visuals->Clips)
            {
                if (V.Started && V.Style.IsValid() && (Case >= 10 || V.Style->GetName().EndsWith(Expected)))
                    Peak = true;
                if (V.Started && V.Node.IsValid() && !V.Finished)
                {
                    Moving += int32(V.Piece.IsValid());
                    Branches += int32(V.Fuel.IsValid());
                }
            }
            PeakPieces = FMath::Max(PeakPieces, Moving);
            PeakBranches = FMath::Max(PeakBranches, Branches);
        }
        if (Frame == 40 && (Case == 4 || Case == 5))
            Test.TestTrue(TEXT("Only the trunk receives the coat"), C->Visuals &&
                          C->Visuals->IsCoatedSlot(0) && !C->Visuals->IsCoatedSlot(1));
        if (Frame == End[Case])
        {
            Test.TestTrue(FString::Printf(TEXT("Rendered resources %s"), Expected), Peak);
            if (!ReferenceModels && FParse::Param(FCommandLine::Get(), TEXT("GroveAudit")) &&
                (Case == 2 || Case == 3 || Case == 4 || Case == 5))
            {
                UE_LOG(LogTemp, Display, TEXT("GIS_STOCK_VIEW case=%d parts=%d fuel=%d"),
                       Case + 1, PeakPieces, PeakBranches);
                if (Case == 2)
                    Test.TestEqual(TEXT("Solid staves, heads and rings"), PeakPieces, 28);
                else if (Case == 3)
                    Test.TestEqual(TEXT("Stock granite pieces"), PeakPieces, 18);
                else
                    Test.TestTrue(TEXT("Fire travels along the stock tree"), PeakBranches > 0);
            }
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

// Capture both paths from the same fixed camera. Isolate the surface from
// stochastic particles, use staggered contacts and include swap-removal.
namespace GroveReview
{
struct FFrostView : FStage
{
    int32 Frame = 0;
    uint64 Last = 0;
    bool Batch = false;
    // A correct CPU buffer does not guarantee the instancing permutation
    // actually drew. Measure only pixels that belonged to the warm stones
    // before ice arrived, excluding the blue floor and the environment.
    bool Inspect(FAutomationTestBase &Test)
    {
        auto Load = [&](int32 Index, FImage &Image) {
            const FString File = Out / FString::Printf(TEXT("Ice_%04d.png"), Index);
            return Test.TestTrue(*FString::Printf(TEXT("Readable screenshot %d"), Index),
                FImageUtils::LoadImage(*File, Image) && Image.Format == ERawImageFormat::BGRA8 &&
                Image.SizeX > 0 && Image.SizeY > 0);
        };
        FImage Before;
        if (!Load(30, Before))
            return false;
        const auto BasePixels = Before.AsBGRA8();
        auto Cover = [&](int32 Index) {
            FImage Sample;
            if (!Load(Index, Sample) || Sample.SizeX != Before.SizeX || Sample.SizeY != Before.SizeY)
                return -1.f;
            const auto Pixels = Sample.AsBGRA8();
            int64 Stone = 0, IcePixels = 0;
            for (int64 I = 0; I < BasePixels.Num(); ++I)
            {
                const FColor A = BasePixels[I], B = Pixels[I];
                if (A.R > A.B + 18 && A.R > 40)
                {
                    ++Stone;
                    IcePixels += B.B > B.R + 8 && B.B > 109 && B.B > A.B + 45;
                }
            }
            return Stone > BasePixels.Num()/10 ? float(IcePixels)/Stone : -1.f;
        };
        const float Growing = Cover(64), Full = Cover(98), Removed = Cover(112), Returned = Cover(151);
        UE_LOG(LogTemp, Display, TEXT("GIS_FROST_PIXELS batch=%d growing=%.4f peak=%.4f removed=%.4f restored=%.4f"),
               Batch, Growing, Full, Removed, Returned);
        return Test.TestTrue(TEXT("Ice appears on screen, recedes on reset and returns"),
            Growing > .13f && Full > .36f && Full > Growing + .07f && Removed > .19f &&
            Removed + .033f < Full && Returned > Removed + .033f && FMath::Abs(Returned - Full) < .1f);
    }
    bool Tick(FAutomationTestBase &Test)
    {
        if (Last == GFrameCounter)
            return false;
        Last = GFrameCounter;
        if (!Frame)
        {
            if (!Test.TestTrue(TEXT("Frost view needs a rendered world"), !GUsingNullRHI && Init(true)))
                return true;
            Batch = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceFrost"))->GetInt() != 0;
            const FVector Eye(106,-763,632);
            Camera->SetActorLocationAndRotation(Eye, (FVector(0,0,36) - Eye).Rotation());
            for (int32 I = 0; I < 12; ++I)
            {
                auto *C = Add(TEXT("FrostStone"), FVector((I%4 - 1.5)*178,(I/4-1)*153,1), TEXT("Moraine"));
                auto *Body = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                Body->SetWorldScale3D(FVector(.51+.06*(I%3), .40+.07*(I%5), .46+.075*(I%6)));
                Body->SetWorldRotation(FRotator(0, I*47, 0));
                C->RegisterComponent();
                auto *B = C->Instances.FindRef("Freeze").Get();
                if (!Test.TestTrue(TEXT("Loaded freeze tracks"), B && B->LoadedStyle))
                {
                    Shutdown();
                    return true;
                }
                B->Lifetime = 12;
                for (const auto &T : B->LoadedStyle->Tracks)
                    if (T.Module != EGroveModule::Surface)
                        B->TrackScales.Add(T.TrackId, 0.f);
            }
        }
        if (Frame < 24)
            W->GetFirstPlayerController()->SetViewTarget(Camera);
        for (int32 I = 0; I < Items.Num(); ++I)
        {
            auto *C = Items[I];
            if (Frame == 36+I*3 || (Frame == 119 && (I == 1 || I == 7)))
            {
                auto *Body = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
                const FVector P = Body->Bounds.Origin + FVector(9*(I%5-2),-21,17);
                C->InteractAt(Ice, 30, FVector::ForwardVector, P, FVector(0,-.6,.8));
            }
            if (Frame == 103 && (I == 1 || I == 7))
                C->ResetInteraction();
            if (Frame == 103 && I == 9)
                C->GetOwner()->AddActorWorldRotation(FRotator(0, 57, 0));
        }
        switch (Frame)
        {
        case 30: case 42: case 52: case 64: case 76: case 98: case 112: case 127: case 151:
        {
            int32 Coats = 0, Shared = 0;
            for (auto *C : Items)
                if (auto *P = C->Visuals.Get())
                {
                    Coats += P->HasPreviewSurface();
                    Shared += P->SharedFrostMesh() != nullptr;
                }
            if (Frame >= 76)
                Test.TestEqual(TEXT("Only the intended items were reset"), Coats, Frame == 112 ? 10 : 12);
            Test.TestEqual(TEXT("Selected path on every instance"), Shared, Batch ? Coats : 0);
            const auto Path = Out / FString::Printf(TEXT("Ice_%04d.png"), Frame);
            FScreenshotRequest::RequestScreenshot(Path, false, false);
            UE_LOG(LogTemp, Display, TEXT("GIS_FROST_VIEW frame=%d surfaces=%d shared=%d"), Frame, Coats, Shared);
            break;
        }
        }
        if (++Frame < 155)
            return false;
        Inspect(Test);
        Shutdown();
        Test.TestTrue(TEXT("Released all frost pages"), !Bus->FrostRenderer || !Bus->FrostRenderer->Count());
        return true;
    }
};
} // namespace GroveReview
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveFrostView, "GroveInteraction.FrostView",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveFrostView::RunTest(const FString &)
{
    auto Run = MakeShared<GroveReview::FFrostView>();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Run] { return Run->Tick(*this); }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveThermal, "GroveInteraction.Thermal",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveThermal::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    ON_SCOPE_EXIT { Stage.Shutdown(); };
    auto *C = Stage.Add("ThermalStone");
    if (!TestNotNull(TEXT("ThermalStone preset"), C->Definition.Get()))
        return false;
    C->RegisterComponent();
    if (!TestTrue(TEXT("Registered"), C->GetHandle() != 0))
        return false;
    auto Has = [&](FGameplayTag Tag) { return C->Tags.HasTagExact(Tag); };
    auto Step = [&](int32 Frames) {
        for (int32 I = 0; I < Frames; ++I)
            Stage.Bus->Tick(1.f / 30.f);
    };
    C->Interact(Ice);
    C->Interact(Impact, 29);
    TestTrue(TEXT("29 cannot break a normal freeze"), Has(Frozen) && !Has(Broken));
    Step(36);
    if (!GUsingNullRHI)
        TestTrue(TEXT("A renderable subject receives the ice coat"), C->Visuals && C->Visuals->HasPreviewSurface());
    if (!GUsingNullRHI && C->Visuals && C->Visuals->HasPreviewSurface())
    {
        auto *Player = C->Visuals.Get();
        auto NumWrites = [&]() { return Player->SurfaceWrites + Player->InstanceWrites + Player->ClockWrites; };
        const int32 Writes = NumWrites();
        const int32 Skipped = Player->RestingUpdatesSkipped;
        Step(30);
        TestEqual(TEXT("Settled ice does not write parameters"), NumWrites(), Writes);
        TestTrue(TEXT("Settled crystal transforms are skipped"), Player->RestingUpdatesSkipped > Skipped);
        const auto *Crystal = Player->Clips.FindByPredicate([](const FGroveClip &Clip) {
            return Clip.Track.Module == EGroveModule::Cluster && Clip.GrowthComplete && Clip.Node.IsValid();
        });
        if (TestNotNull(TEXT("Bound crystal"), Crystal))
        {
            auto Node = Crystal->Node;
            const int32 Index = Crystal->Instance;
            auto Location = [&]() {
                FTransform Transform = FTransform::Identity;
                if (auto *Group = Cast<UInstancedStaticMeshComponent>(Node.Get()))
                    TestTrue(TEXT("Valid crystal instance"), Group->GetInstanceTransform(Index, Transform, true));
                else if (Node.IsValid())
                    Transform = Node->GetComponentTransform();
                return Transform.GetLocation();
            };
            const FVector Position = Location();
            const FVector Delta(7, -35, 14);
            C->GetOwner()->AddActorWorldOffset(Delta);
            Step(1);
            TestTrue(TEXT("Movement invalidates the resting pose"), Node.IsValid() && Location().Equals(Position + Delta, .01));
            C->GetOwner()->AddActorWorldOffset(-Delta);
            Step(1);
        }
        const int32 BeforeRefresh = NumWrites();
        C->InteractAt(Ice, 30, FVector::ForwardVector, FVector(31, -78, 72), -FVector::RightVector);
        TestTrue(TEXT("New hit invalidates surface cache"), NumWrites() > BeforeRefresh);
        TestEqual(TEXT("Refresh does not duplicate instances"), Player->Updates, 1);
    }
    C->Interact(Impact, 30);
    TestTrue(TEXT("30 causes shatter and recovery"), Has(Broken) && Has(Restoring) && !Has(Frozen));
    Step(94);
    TestTrue(TEXT("Regeneration restores collision and visibility"), C->Tags.IsEmpty() &&
             !C->GetOwner()->IsHidden() && C->GetOwner()->GetActorEnableCollision());

    auto Shock = [&](FGameplayTag First, FGameplayTag Second) {
        C->ResetInteraction();
        C->Interact(First);
        C->Interact(Second);
        TestTrue(TEXT("Shock preempts the default action"), Has(Brittle) && !Has(Burning) && !Has(Frozen));
        TestTrue(TEXT("Window length"), FMath::IsNearlyEqual(C->Remaining("ThermalShock"), 2.5f));
    };
    Shock(Ice, Fire);
    C->Interact(Impact, 11);
    TestTrue(TEXT("11 is too weak"), Has(Brittle) && !Has(Broken));
    Step(74);
    C->Interact(Impact, 12);
    TestTrue(TEXT("12 breaks inside the window"), Has(Broken) && Has(Restoring) && !Has(Brittle));
    C->Interact(Fire);
    TestFalse(TEXT("Cannot heat during recovery"), Has(Burning));
    Shock(Ice, Heat);
    Step(76);
    C->Interact(Impact, 12);
    TestTrue(TEXT("Window expired"), !Has(Brittle) && !Has(Broken));
    Shock(Fire, Ice);
    C->Interact(Ice);
    TestTrue(TEXT("Re-freezing closes the window"), Has(Frozen) && !Has(Brittle));
    Shock(Fire, Water);
    C->Interact(Water);
    TestFalse(TEXT("Rinse closes the window"), Has(Brittle));
    if (!GUsingNullRHI)
    {
        C->ResetInteraction();
        Step(1);
        const FVector Hit(11,-72,66);
        const FVector Axis = FVector(.17,-.94,.3).GetSafeNormal();
        C->InteractAt(Ice, 30, FVector::ForwardVector, Hit, Axis);
        auto Flash = [C]() -> const UPointLightComponent * {
            if (!C->Visuals)
                return nullptr;
            for (const auto &Clip : C->Visuals->Clips)
                if (!Clip.Finished && Clip.Track.TrackId == TEXT("Flash") && Clip.Node.IsValid())
                    return Cast<UPointLightComponent>(Clip.Node.Get());
            return nullptr;
        };
        const auto *Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.SoftFlash"));
        const bool Soft = Switch && Switch->GetInt() != 0;
        Step(1);
        if (const auto *Light = Flash())
        {
            TestTrue(TEXT("Contact source radius"), FMath::IsNearlyEqual(Light->SourceRadius,Soft ? 14.f : 0.f));
            TestTrue(TEXT("Contact-side light position"), Light->GetComponentLocation().Equals(
                Hit + (Soft ? 21.7 : 0.) * Axis, .01));
            const float First = Light->Intensity;
            Step(2);
            const auto *Tail = Flash();
            TestTrue(TEXT("Flash fades before release"), Tail && First > 0.f && Tail->Intensity < First);
        }
        else
            AddError(TEXT("No freeze flash on the default rendering path"));
        Step(3);
        TestTrue(TEXT("Flash released while surface is still active"), !Flash() && Has(Frozen));
    }
    C->ResetInteraction();
    Step(1);
    TestTrue(TEXT("Surface released"), Stage.Bus->SurfaceOwners.IsEmpty() && !C->Visuals);
    for (auto &Pair : Stage.Bus->VisualCounts)
        TestEqual(TEXT("Budget released"), Pair.Value, 0);
    UE_LOG(LogTemp, Display, TEXT("GIS_THERMAL rule boundaries, refresh, expiry and cleanup checked"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveBindingProof, "GroveInteraction.Bindings",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveBindingProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    auto *Detail = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    auto *Seams = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.SeamField"));
    auto *RootHeat = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.StemHeat"));
    const int32 Old = Detail->GetInt(), Enabled = Seams->GetInt(), HeatEnabled = RootHeat->GetInt();
    ON_SCOPE_EXIT
    {
        Detail->Set(Old, ECVF_SetByCode);
        Seams->Set(Enabled, ECVF_SetByCode);
        RootHeat->Set(HeatEnabled, ECVF_SetByCode);
        Stage.Shutdown();
    };
    Detail->Set(2, ECVF_SetByCode);
    Seams->Set(1, ECVF_SetByCode);
    RootHeat->Set(1, ECVF_SetByCode);
    auto Tick = [&](int32 Steps) {
        for (int32 N = 0; N < Steps; ++N)
            Stage.Bus->Tick(.01f);
    };
    auto Load = [&](FString Name) {
        return LoadObject<UGroveFracturePattern>(nullptr, *(Base + TEXT("Fractures/DA_") + Name));
    };
    auto *Pattern = Load(TEXT("Ridge"));
    auto *Mismatch = Load(TEXT("Moraine"));
    if (!TestNotNull(TEXT("Baked library model"), Pattern) ||
        !TestNotNull(TEXT("Second model"), Mismatch) ||
        !TestNotNull(TEXT("Cooked seam texture"), Pattern->SeamField.Get()))
        return false;
    auto *Field = Pattern->SeamField.Get();
    if (!TestNotNull(TEXT("Moraine seam texture"), Mismatch->SeamField.Get()))
        return false;
#if WITH_EDITOR
    // During an asynchronous editor load GetSize may still describe the engine's
    // 16-cube placeholder. Wait only inside this asset test, never on an impact.
    UTexture *Loaded[] = { Field, Mismatch->SeamField.Get() };
    FTextureCompilingManager::Get().FinishCompilation(Loaded);
#endif
    if (GUsingNullRHI)
        return true;
    TestTrue(TEXT("Ridge keeps its baked voxel dimensions"),
        Field->GetSizeX() == 128 && Field->GetSizeY() == 88 && Field->GetSizeZ() == 72);
    auto *Second = Mismatch->SeamField.Get();
    TestTrue(TEXT("Moraine keeps a distinct volume"),
        Second && Second != Field && Second->GetSizeX() == 128 && Second->GetSizeY() == 100 && Second->GetSizeZ() == 80);
    auto *Stone = Stage.Add("ThermalStone", FVector(1000, 0, 0), "Ridge");
    Stone->Fracture = Pattern;
    Stone->RegisterComponent();
    Stone->Interact(Ice);
    Stone->Interact(Fire);
    Tick(10);
    if (!TestTrue(TEXT("Renderable thermal shock"), Stone->Tags.HasTag(Brittle) && Stone->Visuals &&
                  Stone->Visuals->Surface))
        return false;
    auto *Mat = Stone->Visuals->Surface.Get();
    auto IsAligned = [&]() {
        FLinearColor P, Scale;
        UTexture *Bound = nullptr;
        return Stone->Visuals->Surface == Mat &&
            Mat->GetVectorParameterValue(FMaterialParameterInfo(TEXT("SeamOrigin")), P) && P.A == 1.f &&
            Mat->GetVectorParameterValue(FMaterialParameterInfo(TEXT("SeamScale")), Scale) &&
            Mat->GetTextureParameterValue(FMaterialParameterInfo(TEXT("SeamMap")), Bound) && Bound == Field &&
            FVector(P.R,P.G,P.B).Equals(Pattern->SeamBounds.Min, .001) &&
            FVector(Scale.R,Scale.G,Scale.B).Equals(FVector::OneVector / Pattern->SeamBounds.GetSize(), .00001);
    };
    auto IsClear = [&]() {
        FLinearColor P;
        return Stone->Visuals->Surface == Mat &&
            Mat->GetVectorParameterValue(FMaterialParameterInfo(TEXT("SeamOrigin")), P) && P.A == 0.f;
    };
    TestTrue(TEXT("Exposure follows the original cut volume"), IsAligned());
    Seams->Set(0, ECVF_SetByCode);
    Tick(1);
    TestTrue(TEXT("Turning seams off clears the same MID"), IsClear());
    Seams->Set(1, ECVF_SetByCode);
    Tick(1);
    TestTrue(TEXT("A warm MID may rebind its field"), IsAligned());
    Stone->Fracture = Mismatch;
    Tick(1);
    TestTrue(TEXT("A mismatched mesh never displays stale seams"), IsClear());
    Stone->Fracture = Pattern;
    Tick(1);
    TestTrue(TEXT("Changing back is reversible"), IsAligned());
    Stone->ResetInteraction();
    auto *Tree = Stage.Add("FireTree", FVector(0, 1200, 0), "WestPine");
    Tree->RegisterComponent();
    auto *Pine = CastChecked<UStaticMeshComponent>(Tree->GetOwner()->GetRootComponent());
    auto Root = [&](EGroveModule Module) -> const FGroveClip * {
        return Tree->Visuals ? Tree->Visuals->Clips.FindByPredicate([Module](const FGroveClip &Clip) {
            return Clip.Track.Module == Module && Clip.Track.Motion == EGroveMotion::StemHeat && Clip.Started &&
                Clip.Node.IsValid() && !Clip.Finished;
        }) : nullptr;
    };
    auto *Model = Pine->GetStaticMesh().Get();
    if (!TestNotNull(TEXT("Timber mesh"), Model))
        return false;
    const auto Bounds = Model->GetBoundingBox();
    const FVector Top = Pine->GetComponentTransform().TransformPosition(Bounds.GetCenter() +
        FVector(0,0,.86 * Bounds.GetExtent().Z));
    Tree->InteractAt(Fire, 30, FVector::ForwardVector, Top, FVector::UpVector);
    Tick(45);
    TestTrue(TEXT("Crown ignition has not reached the root"), !Root(EGroveModule::Light) && !Root(EGroveModule::Ground));
    Tree->Interact(Water);
    Tick(180);
    TestTrue(TEXT("No post-cancellation root light"), !Root(EGroveModule::Light) && !Root(EGroveModule::Ground));
    Tree->ResetInteraction();
    Tree->Interact(Fire);
    Tick(105);
    const auto *Ash = Root(EGroveModule::Ground);
    const auto *Glow = Root(EGroveModule::Light);
    const auto *Lamp = Glow ? Cast<UPointLightComponent>(Glow->Node.Get()) : nullptr;
    UE_LOG(LogTemp, Display, TEXT("GIS_STEM_PROBE ash=%d light=%d intensity=%.2f burning=%d"),
           Ash != nullptr, Lamp != nullptr, Lamp ? Lamp->Intensity : 0.f, Tree->Tags.HasTag(Burning));
    if (!TestTrue(TEXT("Fire reached the lower trunk"), Ash && Lamp && Lamp->Intensity > 0.f))
        return false;
    const FVector Ground = Ash->Node->GetComponentLocation();
    const double Lift = Lamp->GetComponentLocation().Z - Ground.Z;
    TestTrue(TEXT("Light sits above the floor contact"), Lift > 5. && Lift < Ash->Radius && FMath::Abs(Ground.Z) < 3.);
    Tree->InteractAt(Fire, 30, FVector::ForwardVector, Top, FVector::UpVector);
    Tick(4);
    Ash = Root(EGroveModule::Ground);
    TestTrue(TEXT("Refresh never moves a ground mark up the tree"),
        Ash && Ash->Node->GetComponentLocation().Equals(Ground,.02));
    Tree->Interact(Water);
    Tick(57);
    Ash = Root(EGroveModule::Ground);
    TestTrue(TEXT("Cold ash casts no firelight"), Ash && Ash->Residual && Ash->GroundParameters.Y == 0.f &&
        !Root(EGroveModule::Light) && !Tree->Tags.HasTag(Burning));
    Tree->ResetInteraction();
    TestTrue(TEXT("Reset removes the last projected mark"), !Root(EGroveModule::Ground));
    Detail->Set(1, ECVF_SetByCode);
    Tree->Interact(Fire);
    Tick(90);
    TestTrue(TEXT("Low detail skips both root tracks"), !Root(EGroveModule::Light) && !Root(EGroveModule::Ground));
    UE_LOG(LogTemp, Display, TEXT("GIS_BINDINGS field=%dx%dx%d root_lift_cm=%.2f mismatch, cooling, refresh and reset checked"),
           Field->GetSizeX(), Field->GetSizeY(), Field->GetSizeZ(), Lift);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveBatchProof, "GroveInteraction.Batches",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveBatchProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this, true))
        return false;
    auto *Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceFrost"));
    auto *Timed = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.FrostClock"));
    const int32 OldTime = Timed->GetInt();
    auto *Detail = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    const int32 OldSwitch = Switch->GetInt(), OldDetail = Detail->GetInt();
    ON_SCOPE_EXIT
    {
        Switch->Set(OldSwitch, ECVF_SetByCode);
        Timed->Set(OldTime, ECVF_SetByCode);
        Detail->Set(OldDetail, ECVF_SetByCode);
        Stage.Shutdown();
    };
    if (GUsingNullRHI)
        return true;
    Switch->Set(1, ECVF_SetByCode);
    Detail->Set(2, ECVF_SetByCode);
    Timed->Set(1, ECVF_SetByCode);
    // Start near an epoch boundary after an extended simulated session.
    Stage.Bus->Tick(86400.f + 127.94f);
    constexpr int32 Count = 144;
    auto Tick = [&]() { Stage.Bus->Tick(.016f); };
    auto Body = [](FC *C) { return CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent()); };
    auto Shared = [](FC *C) { return C->Visuals ? C->Visuals->SharedFrostMesh() : nullptr; };
    auto Groups = [&]() { return Stage.Bus->FrostRenderer ? Stage.Bus->FrostRenderer->Count() : 0; };
    for (int32 I = 0; I < Count; ++I)
    {
        auto *C = Stage.Add("ThermalStone", FVector(135*(I%12-6),135*(I/12-6),0), "Moraine", .4f);
        C->RegisterComponent();
        auto *M = Body(C);
        M->SetWorldScale3D(FVector(.42, .32 + .09*(I%3), .35 + .08*(I%7)));
        M->SetWorldRotation(FRotator(3, I*47, 5));
        const auto &Pose = M->GetComponentTransform();
        C->InteractAt(Ice, 30, FVector::ForwardVector, Pose.TransformPosition(FVector(I % 20, -12, 21)),
                      -FVector::RightVector);
        if ((I % 17) == 0)
            Tick();
    }
    Tick();
    auto *Page = Shared(Stage.Items[0]);
    auto *First = Stage.Items[0];
    auto *FirstBody = Body(First);
    const auto *Layer = First->Visuals ? First->Visuals->Clips.FindByPredicate([](const FGroveClip &C) {
        return C.Track.Module == EGroveModule::Surface;
    }) : nullptr;
    int32 Active = 0, Batched = 0;
    for (auto *Item : Stage.Items)
    {
        Active += Item->Visuals && Item->Visuals->HasPreviewSurface();
        Batched += Shared(Item) != nullptr;
    }
    UE_LOG(LogTemp, Display, TEXT("GIS_BATCH_SETUP active=%d batched=%d pages=%d slots=%d model=%s shader=%s count=%d width=%d pending=%d"),
        Active, Batched, Groups(), FirstBody->GetNumMaterials(), *GetNameSafe(FirstBody->GetStaticMesh().Get()),
        *GetNameSafe(Layer ? Layer->Track.FrostBatch.Get() : nullptr), Page ? Page->GetInstanceCount() : 0,
        Page ? Page->NumCustomDataFloats : 0, Stage.Bus->Pending());
    if (!TestTrue(TEXT("All 144 bodies share one frost component"), Groups() == 1 && Page &&
        Page->GetInstanceCount() == Count && Page->NumCustomDataFloats == FGroveFrostSlot::Width))
        return false;
    for (auto *C : Stage.Items)
        if (!TestTrue(TEXT("An ordinary shared surface needs no private MID or MID updates"),
                      C->Visuals && !C->Visuals->Surface && C->Visuals->SurfaceWrites == 0))
            return false;
    auto Writes = [&]() {
        int32 N = 0;
        for (auto *C : Stage.Items)
            if (C->Visuals)
                N += C->Visuals->InstanceWrites;
        return N;
    };
    const int32 InitialWrites = Writes();
    const float At = ReadCoverage(Page, First->Visuals->SharedFrostIndex());
    Stage.Bus->Tick(0.f);
    TestEqual(TEXT("Paused simulation does not warm the ice"),
              ReadCoverage(Page, First->Visuals->SharedFrostIndex()), At);
    for (int32 I = 0; I < 8; ++I)
        Tick();
    TestEqual(TEXT("Growing coverage needs no new instance packets"), Writes(), InitialWrites);
    TestTrue(TEXT("Clock drives the material forward"), ReadCoverage(Page, First->Visuals->SharedFrostIndex()) > At);
    auto Verify = [&]() {
        TSet<int32> Seen;
        for (auto *C : Stage.Items)
        {
            if (!Shared(C))
                continue;
            auto *Player = C->Visuals.Get();
            const int32 I = Player->SharedFrostIndex();
            auto *Node = Player->SharedFrostMesh();
            FTransform Transform;
            if (Node != Page || I < 0 || Seen.Contains(I) || !Node->GetInstanceTransform(I, Transform, true) ||
                !Transform.Equals(Body(C)->GetComponentTransform(), .001) || !Player->IsCoatedSlot(0) ||
                !Player->IsCoatedSlot(Node->GetNumMaterials() - 1) || Player->IsCoatedSlot(Node->GetNumMaterials()) ||
                Node->GetMaterial(Node->GetNumMaterials() - 1) != Node->GetMaterial(0))
                return false;
            Seen.Add(I);
            const auto &Data = Node->PerInstanceSMCustomData;
            const int32 Offset = I * Node->NumCustomDataFloats;
            if (Offset < 0 || !Data.IsValidIndex(Offset + 15))
                return false;
            FLinearColor Contact, Scale, Height, Tint;
            float Frost = 0, Reach = 0, Coat = 0;
            auto *MID = Player->SurfaceForTransfer();
            if (!MID || !MID->GetVectorParameterValue(FMaterialParameterInfo(TEXT("Origin")), Contact) ||
                !MID->GetVectorParameterValue(FMaterialParameterInfo(TEXT("Dimensions")), Scale) ||
                !MID->GetVectorParameterValue(FMaterialParameterInfo(TEXT("HeightPlane")), Height) ||
                !MID->GetVectorParameterValue(FMaterialParameterInfo(TEXT("Hue")), Tint) ||
                !MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Frost")), Frost) ||
                !MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Reach")), Reach) ||
                !MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Coat")), Coat))
                return false;
            const float Expected[] = {Scale.R,Scale.G,Scale.B, Contact.R,Contact.G,Contact.B,
                Height.R,Height.G,Height.B,Height.A, Reach,Coat, Tint.R,Tint.G,Tint.B, Frost};
            if (!FMath::IsNearlyEqual(ReadCoverage(Node, I), Frost, .0001f))
                return false;
            for (int32 J = 0; J < FGroveFrostSlot::Coverage; ++J)
                if (!FMath::IsNearlyEqual(Expected[J], Data[Offset+J], .0001f))
                    return false;
        }
        return Seen.Num() == Page->GetInstanceCount();
    };
    TestTrue(TEXT("Instance data match the private MIDs during staggered growth"), Verify());
    Timed->Set(0, ECVF_SetByCode);
    Tick();
    const int32 Explicit = Writes();
    Tick();
    TestTrue(TEXT("Live direct mode writes each coverage value"), Writes() == Explicit + Count && Verify());
    Timed->Set(1, ECVF_SetByCode);
    Tick();
    TestTrue(TEXT("New clock anchors match the source"), Verify());
    auto *A = Stage.Items[5];
    auto *B = Stage.Items[37];
    auto *D = Stage.Items[74];
    auto *Moving = Stage.Items[112];
    A->ResetInteraction();
    B->UnregisterComponent();
    D->InteractAt(Impact, 12, FVector::ForwardVector, Body(D)->Bounds.Origin, FVector::UpVector);
    Tick();
    TestTrue(TEXT("Reset, detach and a local chip only remove their own instances"),
        !Shared(A) && !Shared(B) && !Shared(D) && D->Visuals && D->Visuals->HasPreviewSurface() &&
        Page->GetInstanceCount() == Count-3 && Verify());
    Moving->GetOwner()->AddActorWorldOffset(FVector(3000,0,0));
    Tick();
    TestTrue(TEXT("Crossing the cell boundary creates a second component"),
        Groups() == 2 && Shared(Moving) && Shared(Moving) != Page && Shared(Moving)->GetInstanceCount() == 1);
    Moving->GetOwner()->AddActorWorldOffset(FVector(-3000,0,0));
    Tick();
    TestTrue(TEXT("Empty page retired on reentry"), Groups() == 1 && Verify());
    auto *External = Body(Moving)->GetMaterial(0);
    Body(Moving)->SetOverlayMaterial(External);
    Tick();
    TestTrue(TEXT("A user overlay always wins"), !Shared(Moving) && !Moving->Visuals->HasPreviewSurface() &&
        Body(Moving)->GetOverlayMaterial() == External && Verify());
    Body(Moving)->SetOverlayMaterial(nullptr);
    Tick();
    TestTrue(TEXT("Returns to the batch after overlay release"), Shared(Moving) == Page && Verify());
    Body(Moving)->SetWorldScale3D(FVector(-.6,.7,1));
    Tick();
    TestTrue(TEXT("Mirrored subjects take the private path"), !Shared(Moving) &&
        Moving->Visuals->HasPreviewSurface() && Verify());
    Body(Moving)->SetWorldScale3D(FVector(.6,.7,1));
    Tick();
    TestTrue(TEXT("No stale transforms after re-entry"), Shared(Moving) == Page && Verify());
    Switch->Set(0, ECVF_SetByCode);
    Tick();
    TestTrue(TEXT("Live switch restores private renderer"),
        !Shared(Moving) && Moving->Visuals->HasPreviewSurface() && Groups() == 0);
    Switch->Set(1, ECVF_SetByCode);
    Tick();
    Page = Shared(Moving);
    TestTrue(TEXT("Current parameters survive a second migration"), Groups() == 1 && Page && Verify());
    for (auto *C : Stage.Items)
        if (C->IsRegistered())
            C->ResetInteraction();
    TestTrue(TEXT("No shared ice or pending owner remains"), !Groups() && Stage.Bus->SurfaceOwners.IsEmpty());
    // Do not inspect the private MID until after breaking. This exercises the actual
    // lazy handoff, including a partially grown shell on a multi-section source.
    auto *Stone = Stage.Add("ThermalStone", FVector(0,0,1400), "Moraine");
    Stone->Fracture = LoadObject<UGroveFracturePattern>(nullptr, *(Base + TEXT("Fractures/DA_Moraine")));
    if (!TestTrue(TEXT("Installed model-specific fracture"), Stone->Fracture &&
                  Stone->Fracture->Fits(Body(Stone)->GetStaticMesh())))
        return false;
    Stone->RegisterComponent();
    Stone->Interact(Ice, 30);
    for (int32 I = 0; I < 13; ++I)
        Tick();
    auto *Only = Shared(Stone);
    if (!TestTrue(TEXT("Partially frozen shell is still shared"), Only && !Stone->Visuals->Surface &&
                  Only->PerInstanceSMCustomData.Num() == FGroveFrostSlot::Width))
        return false;
    const float Growth = Stone->Visuals->ResolvedFrost();
    const float Displayed = ReadCoverage(Only, 0);
    // A page clock carries a 128-second phase as a float. Reconstruct the GPU
    // value with that precision, but keep exact CPU-to-MID continuity below.
    TestTrue(TEXT("Visible shell follows the logical film before fracture"),
             FMath::IsNearlyEqual(Growth, Displayed, .0001f));
    Stone->Interact(Impact, 30);
    Tick();
    int32 Transferred = 0;
    if (Stone->Visuals)
        for (const auto &Clip : Stone->Visuals->Clips)
            if (Clip.Piece)
            {
                const auto *Part = Cast<UStaticMeshComponent>(Clip.Node.Get());
                auto *Film = Clip.Piece->Coating.Get();
                float Frost = 0;
                if (Film && Part && Part->GetOverlayMaterial() == Film &&
                    Film->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Frost")), Frost) &&
                    FMath::IsNearlyEqual(Frost, Growth))
                    ++Transferred;
            }
    TestTrue(TEXT("Every split received the visible film exactly at impact"),
             Growth > 0 && Growth < 1 && !Groups() && Transferred == Stone->Fracture->Fragments.Num());
    Stone->ResetInteraction();
    UE_LOG(LogTemp, Display, TEXT("GIS_TRANSFER frost=%.8f sampled=%.8f error=%.9f transferred=%d"),
           Growth, Displayed, FMath::Abs(Growth-Displayed), Transferred);
    auto *Temporary = Stage.Add("FrostStone", FVector(0,0,1900), "Moraine");
    Temporary->RegisterComponent();
    Temporary->Interact(Ice,30);
    Tick();
    TestTrue(TEXT("A new actor can use the emptied renderer"), Shared(Temporary) && Groups() == 1);
    Temporary->GetOwner()->Destroy();
    Tick();
    TestTrue(TEXT("EndPlay returns the last slot without Reset"), !Groups() && Stage.Bus->SurfaceOwners.IsEmpty());
    UE_LOG(LogTemp, Display, TEXT("GIS_BATCH instances=%d pages=1 floats=%d initial=%d steady_updates=0 check_frames=8"), Count, FGroveFrostSlot::Width, InitialWrites);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveShadeProof, "GroveInteraction.Shading",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveShadeProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    auto *Limit = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.ContactShade"));
    auto *LevelSetting = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    const auto Original = Limit->GetInt(), Previous = LevelSetting->GetInt();
    ON_SCOPE_EXIT
    {
        Stage.Shutdown();
        LevelSetting->Set(Previous, ECVF_SetByCode);
        Limit->Set(Original, ECVF_SetByCode);
    };
    if (GUsingNullRHI)
        return true;
    auto *Stone = Stage.Add("ThermalStone");
    Stone->Fracture = LoadObject<UGroveFracturePattern>(nullptr, *(Base + TEXT("Fractures/DA_Moraine")));
    Stone->RegisterComponent();
    if (!TestNotNull(TEXT("Pattern"), Stone->Fracture.Get()))
        return false;
    auto Break = [](FC *C) {
        C->Interact(Ice,30);
        C->Interact(Impact,30);
    };
    auto Decal = [](FC *Subject) -> UDecalComponent* {
        if (!Subject->Visuals)
            return nullptr;
        auto *Track = Subject->Visuals->Clips.FindByPredicate([](const FGroveClip &C) {
            return C.Track.Motion == EGroveMotion::ContactShade && C.Started && C.Node.IsValid();
        });
        return Track ? Cast<UDecalComponent>(Track->Node.Get()) : nullptr;
    };
    LevelSetting->Set(2, ECVF_SetByCode);
    Limit->Set(1, ECVF_SetByCode);
    const int32 Ground = Stage.Bus->VisualCounts.FindRef(EGroveModule::Ground);
    FTransform Reference;
    for (const int32 Rate : {30,60,120})
    {
        Stone->ResetInteraction();
        Break(Stone);
        auto Step = [&](int32 Ticks) {
            for (int32 I = 0; I < Ticks; ++I)
                Stage.Bus->Tick(1.f/Rate);
        };
        Step(Rate/5);
        auto *Mark = Decal(Stone);
        if (!TestTrue(TEXT("A breakup has one decal"), Mark && Stage.Bus->ContactShades == 1 &&
            Stage.Bus->VisualCounts.FindRef(EGroveModule::Ground) == Ground + 1))
            return false;
        auto *Mat = Cast<UMaterialInstanceDynamic>(Mark->GetDecalMaterial());
        UTexture *Texture = nullptr;
        if (!TestTrue(TEXT("Texture is bound"), Mat && Mat->GetTextureParameterValue(
            FMaterialParameterInfo(TEXT("LandingMask")), Texture) && Texture && Texture->HasAnyFlags(RF_Transient)))
            return false;
        auto *Map = Cast<UTexture2D>(Texture);
        if (!TestTrue(TEXT("A single, linear, finite-size mask"), Map && Map->GetSizeX() == 192 &&
            Map->GetSizeY() == 192 && !Map->SRGB && Map->NeverStream))
            return false;
        if (Rate == 30)
            Reference = Mark->GetComponentTransform();
        else
            TestTrue(TEXT("Footprint is independent of step size"),
                     Reference.Equals(Mark->GetComponentTransform(),.03));
        auto Progress = [&]() {
            float V = -1;
            Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ContactTime")), V);
            return V;
        };
        const float Early = Progress();
        Step(Rate);
        const float Rest = Progress();
        Step(Rate);
        const float Rising = Progress();
        TestTrue(TEXT("The mask tracks the same flight and return"), Early > 0.f && Early < Rest &&
                 Rest < Rising && FMath::IsNearlyEqual(Rising, 2.2f/3.f, .002f));
        Step(Rate);
        TestTrue(TEXT("Recovery retired the mark and returned its budget"),
                 !Decal(Stone) && !Stage.Bus->ContactShades && !Stone->Tags.HasTag(Broken));
        UE_LOG(LogTemp, Display, TEXT("GIS_CONTACT_SHADE hz=%d mask=192x192 early=%.4f rest=%.4f rising=%.4f"),
               Rate, Early, Rest, Rising);
    }
    Stone->ResetInteraction();
    auto *Other = Stage.Add("ThermalStone", FVector(1350,0,0));
    Other->Fracture = Stone->Fracture;
    Other->RegisterComponent();
    Break(Stone);
    Break(Other);
    Stage.Bus->Tick(.02f);
    TestTrue(TEXT("One world budget, two independent breakups"), Stage.Bus->ContactShades == 1 &&
             (bool(Decal(Stone)) != bool(Decal(Other))) && Stone->Tags.HasTag(Broken) && Other->Tags.HasTag(Broken));
    Stone->ResetInteraction();
    Other->UnregisterComponent();
    TestTrue(TEXT("Unregister and reset release projections"), !Stage.Bus->ContactShades);
    Limit->Set(0, ECVF_SetByCode);
    Break(Stone);
    Stage.Bus->Tick(.02f);
    TestTrue(TEXT("A disabled decal changes no gameplay"), !Decal(Stone) &&
             Stone->Tags.HasTag(Broken) && !Stage.Bus->ContactShades);
    Stone->ResetInteraction();
    Limit->Set(1, ECVF_SetByCode);
    Stage.FloorBody->SetReceivesDecals(false);
    Break(Stone);
    Stage.Bus->Tick(.02f);
    TestTrue(TEXT("Receiver can decline decals"), !Decal(Stone) && !Stage.Bus->ContactShades);
    Stone->ResetInteraction();
    Stage.FloorBody->SetReceivesDecals(true);
    Break(Stone);
    Stage.Bus->Tick(.02f);
    TestTrue(TEXT("New activation may reuse the budget"), Decal(Stone) && Stage.Bus->ContactShades == 1);
    auto *Body = CastChecked<UStaticMeshComponent>(Stone->GetOwner()->GetRootComponent());
    UStaticMesh *HomeModel = Body->GetStaticMesh();
    Body->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube")));
    Stage.Bus->Tick(.02f);
    TestTrue(TEXT("Replacing the source mesh also retires the projection"), !Decal(Stone) && !Stage.Bus->ContactShades);
    Body->SetStaticMesh(HomeModel);
    Stone->ResetInteraction();
    auto *Resting = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.RestingContact"));
    const int32 OldRest = Resting->GetInt();
    ON_SCOPE_EXIT { Resting->Set(OldRest, ECVF_SetByCode); };
    Resting->Set(1, ECVF_SetByCode);
    TestTrue(TEXT("Intact projection is opt in"), !Stone->GroundContactDecal && !Stone->RefreshGroundContact());
    Stone->GroundContactMaterial = LoadObject<UMaterialInterface>(nullptr, *(Base + TEXT("Materials/M_GI_Seat")));
    Stone->ResetInteraction();
    auto HasFoot = [Stone, &Stage]() {
        return IsValid(Stone->GroundContactDecal) && Stone->GroundContactDecal->IsRegistered() &&
               Stage.Bus->RestingContacts.Num() == 1;
    };
    auto Empty = [Stone, &Stage]() { return !Stone->GroundContactDecal && Stage.Bus->RestingContacts.IsEmpty(); };
    if (!TestTrue(TEXT("One footprint on registration"), HasFoot()))
        return false;
    Other->GroundContactMaterial = Stone->GroundContactMaterial;
    Other->RegisterComponent();
    TestTrue(TEXT("The intact budget is shared"), !Other->GroundContactDecal && HasFoot());
    Other->UnregisterComponent();
    TWeakObjectPtr<UDecalComponent> InitialFoot(Stone->GroundContactDecal);
    Break(Stone);
    TestTrue(TEXT("The intact footprint is gone at breakup"), Empty() && !InitialFoot.IsValid());
    for (int32 I = 0; I < 195; ++I)
        Stage.Bus->Tick(1.f/60);
    TestTrue(TEXT("Regeneration reseats the model"), HasFoot() && !Stage.Bus->ContactShades);
    const FTransform Home = Body->GetComponentTransform();
    Body->AddWorldOffset(FVector(0, 0, 85));
    Stage.Bus->Tick(.016f);
    TestTrue(TEXT("Moving the subject clears the mark, an airborne body cannot recreate it"),
             Empty() && !Stone->RefreshGroundContact());
    Body->SetWorldTransform(Home);
    TestTrue(TEXT("One explicit reprojection after placement"), Stone->RefreshGroundContact() && HasFoot());
    Stage.FloorBody->SetReceivesDecals(false);
    Stage.Bus->Tick(.016f);
    TestTrue(TEXT("Receiver can stop receiving"), Empty() && !Stone->RefreshGroundContact());
    Stage.FloorBody->SetReceivesDecals(true);
    TestTrue(TEXT("A restored floor accepts the projection"), Stone->RefreshGroundContact() && HasFoot());
    Resting->Set(0, ECVF_SetByCode);
    Stage.Bus->Tick(.016f);
    TestTrue(TEXT("Budget changes release allocated footprints"), Empty() && !Stone->RefreshGroundContact());
    Resting->Set(1, ECVF_SetByCode);
    TestTrue(TEXT("Budget is reusable"), Stone->RefreshGroundContact() && HasFoot());
    Stone->UnregisterComponent();
    TestTrue(TEXT("Unregister removes the intact footprint"), Empty());
    UE_LOG(LogTemp, Display, TEXT("GIS_RESTING_SHADE occupied=1 recovered=1 remaining=%d"),
           Stage.Bus->RestingContacts.Num());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveRunoffProof, "GroveInteraction.Runoff",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveRunoffProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    auto *Detail = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    auto *Enabled = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.WaterSpray"));
    auto *Rinse = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.ContactThaw"));
    const int32 PreviousThaw = Rinse->GetInt();
    const int32 Old = Detail->GetInt(), Original = Enabled->GetInt();
    const int32 Baseline = Stage.Bus->VisualCounts.FindRef(EGroveModule::Debris);
    ON_SCOPE_EXIT
    {
        Stage.Shutdown();
        Stage.Bus->VisualCounts.FindOrAdd(EGroveModule::Debris) = Baseline;
        Detail->Set(Old, ECVF_SetByCode);
        Enabled->Set(Original, ECVF_SetByCode);
        Rinse->Set(PreviousThaw, ECVF_SetByCode);
    };
    Detail->Set(2, ECVF_SetByCode);
    Enabled->Set(1, ECVF_SetByCode);
    Rinse->Set(1, ECVF_SetByCode);
    auto *Stone = Stage.Add("ThermalStone");
    Stone->RegisterComponent();
    const FVector Site = FVector(0,-63,76);
    auto Splash = [&]() {
        Stone->Interact(Ice);
        Stone->InteractAt(Water, 30, FVector::RightVector, Site, -FVector::RightVector);
        TestFalse(TEXT("Presentation cannot block thaw"), Stone->Tags.HasTag(Frozen));
    };
    auto Find = [&](EGroveModule Module) -> const FGroveClip * {
        return Stone->Visuals ? Stone->Visuals->Clips.FindByPredicate([Module](const FGroveClip &C) {
            return C.Runoff && C.Node.IsValid() && C.Track.Module == Module && C.Started && !C.Finished;
        }) : nullptr;
    };
    auto Count = [&]() { return Stage.Bus->VisualCounts.FindRef(EGroveModule::Debris); };
    TArray<FVector> Reference;
    for (int32 Rate : {30,60,120})
    {
        Stone->ResetInteraction();
        Splash();
        if (GUsingNullRHI)
            return true;
        for (int32 I = 0; I < Rate / 5; ++I)
            Stage.Bus->Tick(1.f / Rate);
        auto *Spray = Find(EGroveModule::Debris);
        auto *Soil = Find(EGroveModule::Ground);
        UE_LOG(LogTemp, Display, TEXT("GIS_RUNOFF_STATE hz=%d spray=%d floor=%d soil=%d clips=%d budget=%d"),
            Rate, Spray != nullptr, Spray && Spray->Runoff->HasFloor, Soil != nullptr,
            Stone->Visuals ? Stone->Visuals->Clips.Num() : -1, Count());
        if (!TestTrue(TEXT("One shared flight and damp soil solution"), Spray && Soil &&
            Spray->Runoff == Soil->Runoff && Spray->Runoff->HasFloor))
            return false;
        auto *Group = Cast<UInstancedStaticMeshComponent>(Spray->Node.Get());
        auto *Patch = Cast<UDecalComponent>(Soil->Node.Get());
        const auto &Path = *Spray->Runoff;
        if (!TestTrue(TEXT("One instanced component, one wet patch"),
            Group && Patch && Group->GetInstanceCount() == 36 && Path.Drops.Num() == 36))
            return false;
        TestEqual(TEXT("Instance budget is per drop"), Count(), Baseline + 36);
        TestTrue(TEXT("Visual-only water cannot collide"), !Group->IsCollisionEnabled());
        auto *MID = Cast<UMaterialInstanceDynamic>(Patch->GetDecalMaterial());
        if (!TestNotNull(TEXT("Per-contact material"), MID))
            return false;
        bool Stable = true, Aligned = true;
        int32 Checked = 0;
        for (int32 I = 0; I < Path.Drops.Num(); ++I)
        {
            const auto &D = Path.Drops[I];
            FTransform Pose;
            Stable &= Group->GetInstanceTransform(I, Pose, true) && !Pose.ContainsNaN();
            const double Age = FMath::Clamp(.2 - D.Delay, 0., D.Flight);
            const FVector Expected = D.Start + D.Velocity * Age + .5 * Stage.W->GetGravityZ() *
                Age * Age * FVector::UpVector;
            Stable &= Pose.GetLocation().Equals(Expected, .01);
            if (Rate == 30)
                Reference.Add(Pose.GetLocation());
            else
                Stable &= Reference[I].Equals(Pose.GetLocation(), .01);
            if (I < FGroveRunoff::Marks && D.Reached)
            {
                FLinearColor Bead;
                const FName Key(*FString::Printf(TEXT("Bead%d"), I));
                Aligned &= MID->GetVectorParameterValue(FMaterialParameterInfo(Key), Bead);
                const FVector Contact = D.Position(D.Flight, Path.Gravity);
                const FVector World = Patch->GetComponentTransform().TransformPosition(FVector(0, Bead.G, Bead.R));
                Aligned &= World.Equals(Contact, .025) && FMath::Abs(Contact.Z + 1.) < .02 &&
                    FMath::Abs(Bead.B - D.Delay - D.Flight) < .0001;
                ++Checked;
            }
        }
        TestTrue(TEXT("World-space trajectories at 200ms match across rates"), Stable);
        TestTrue(TEXT("All six wet spots match real impact positions and times"), Aligned && Checked == 6);
        for (int32 I = 0; I < Rate * 2; ++I)
            Stage.Bus->Tick(1.f / Rate);
        TestTrue(TEXT("Soil remains after all airborne instances retire"), !Find(EGroveModule::Debris) &&
                 Find(EGroveModule::Ground) && Count() == Baseline);
        for (int32 I = 0; I < Rate * 4; ++I)
            Stage.Bus->Tick(1.f / Rate);
        TestFalse(TEXT("Dried patch retired"), !!Find(EGroveModule::Ground));
    }
    for (const int32 Frames : {21, 130})
    {
        Stone->ResetInteraction();
        Stone->Interact(Ice);
        for (int32 I = 0; I < Frames; ++I)
            Stage.Bus->Tick(.01f);
        if (!TestTrue(TEXT("Ice material available before rinse"), Stone->Visuals && Stone->Visuals->HasPreviewSurface()))
            return false;
        auto Read = [Stone](const TCHAR *Key) {
            float V = -1.f;
            if (Stone->Visuals && Stone->Visuals->Surface)
                Stone->Visuals->Surface->GetScalarParameterValue(FMaterialParameterInfo(Key), V);
            return V;
        };
        auto *Batch = Stone->Visuals->SharedFrostMesh();
        const int32 Idx = Stone->Visuals->SharedFrostIndex();
        const float Peak = Stone->Visuals->ResolvedFrost();
        const float Shown = Batch ? ReadCoverage(Batch, Idx) : Read(TEXT("Frost"));
        TestTrue(TEXT("Visible shell follows the logical film at water contact"),
                 FMath::IsNearlyEqual(Peak, Shown, .0001f));
        Stone->InteractAt(Water, 30, FVector::RightVector, Site, -FVector::RightVector);
        for (int32 I = 0; I < 24; ++I)
            Stage.Bus->Tick(.01f);
        UE_LOG(LogTemp, Display, TEXT("GIS_THAW frames=%d frost=%.8f residual=%.8f error=%.9f"),
               Frames, Peak, Read(TEXT("Frost")), FMath::Abs(Peak-Shown));
        TestTrue(TEXT("Immediate interaction thaw with a directional visual tail"),
            !Stone->Tags.HasTag(Frozen) && Peak > .01f && FMath::IsNearlyEqual(Read(TEXT("Frost")), Peak) &&
            Read(TEXT("Rinse")) > .15f && Read(TEXT("Rinse")) < .45f);
        if (Frames == 21)
        {
            Stone->Interact(Ice);
            Stage.Bus->Tick(.02f);
            TestTrue(TEXT("New ice interrupts the old rinse"), Stone->Tags.HasTag(Frozen) &&
                Read(TEXT("Rinse")) == 0.f && !Stone->Visuals->Clips.ContainsByPredicate(
                    [](const FGroveClip &C) { return C.Rinsing; }));
        }
        else
        {
            for (int32 I = 0; I < 73; ++I)
                Stage.Bus->Tick(.01f);
            TestTrue(TEXT("Rinse finishes before the wet film evaporates"), Read(TEXT("Rinse")) == 0.f &&
                Read(TEXT("Frost")) == 0.f && Read(TEXT("Wet")) > 0.f);
        }
    }
    for (int32 Reserved : {337, 340})
    {
        Stone->ResetInteraction();
        Stage.Bus->VisualCounts.FindOrAdd(EGroveModule::Debris) = Reserved;
        Splash();
        const auto *Clip = Find(EGroveModule::Debris);
        TestEqual(TEXT("Budget cap respected"), Clip ? Clip->Copies : 0, 340 - Reserved);
        TestEqual(TEXT("Never allocate beyond the world cap"), Count(), 340);
        Stone->ResetInteraction();
        TestEqual(TEXT("Reset only returns the spray's own reservation"), Count(), Reserved);
    }
    Stage.Bus->VisualCounts.FindOrAdd(EGroveModule::Debris) = Baseline;
    Detail->Set(1, ECVF_SetByCode);
    Splash();
    TestTrue(TEXT("Low quality uses only the ordinary thaw"), !Find(EGroveModule::Debris) && !Find(EGroveModule::Ground));
    UE_LOG(LogTemp, Display, TEXT("GIS_RUNOFF rates=30,60,120 instances=36 components=1 spots=6 budget=337,340 reset=1"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveInstanceProof, "GroveInteraction.Instances",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveInstanceProof::RunTest(const FString &)
{
    using namespace GroveReview;
    if (GUsingNullRHI)
    {
        AddWarning(TEXT("Instance equivalence requires a renderable game world"));
        return true;
    }
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    auto *Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceCopies"));
    auto *Detail = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.ScreenDetail"));
    auto *QualityCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    const int32 OldSwitch = Switch->GetInt(), OldDetail = Detail->GetInt(), OldQuality = QualityCVar->GetInt();
    ON_SCOPE_EXIT
    {
        Switch->Set(OldSwitch, ECVF_SetByCode);
        Detail->Set(OldDetail, ECVF_SetByCode);
        QualityCVar->Set(OldQuality, ECVF_SetByCode);
        Stage.Shutdown();
    };
    Detail->Set(0, ECVF_SetByCode);
    QualityCVar->Set(2, ECVF_SetByCode);
    auto *C = Stage.Add("ThermalStone");
    C->RegisterComponent();
    TArray<FTransform> Expected;
    int32 Compared = 0;
    for (int32 Mode = 0; Mode < 2; ++Mode)
    {
        Switch->Set(Mode, ECVF_SetByCode);
        C->ResetInteraction();
        auto Inspect = [&](EGroveModule Module, const TCHAR *Phase) {
            TSet<USceneComponent *> Components;
            int32 Count = 0;
            TSet<int32> Visited;
            if (C->Visuals)
                for (const auto &Clip : C->Visuals->Clips)
                    if (Clip.Track.Module == Module && Clip.Started && Clip.Node.IsValid())
                    {
                        auto *Node = Clip.Node.Get();
                        Components.Add(Node);
                        auto *Group = Cast<UInstancedStaticMeshComponent>(Node);
                        TestEqual(TEXT("Correct render path"), Group != nullptr, Mode == 1);
                        FTransform Pose = Node->GetComponentTransform();
                        if (Group)
                        {
                            TestTrue(TEXT("One slot per live copy"), !Visited.Contains(Clip.Instance));
                            Visited.Add(Clip.Instance);
                            TestTrue(TEXT("Valid world transform"), Group->GetInstanceTransform(Clip.Instance, Pose, true));
                            TestEqual(TEXT("Grouping preserves logical budget"), Group->GetInstanceCount(),
                                      Stage.Bus->VisualCounts.FindRef(Module));
                        }
                        if (!Mode)
                            Expected.Add(Pose);
                        else
                        {
                            TestTrue(TEXT("Reference pose reproduced"), Expected.IsValidIndex(Compared) &&
                                     Expected[Compared].Equals(Pose, .025));
                            ++Compared;
                        }
                        ++Count;
                    }
            TestTrue(TEXT("More than two visible copies"), Count >= 3);
            TestEqual(TEXT("One component per track in grouped mode"), Components.Num(), Mode ? 1 : Count);
            UE_LOG(LogTemp, Display, TEXT("GIS_INSTANCES phase=%s grouped=%d copies=%d components=%d"),
                   Phase, Mode, Count, Components.Num());
        };
        auto Step = [&](int32 N) { for (int32 I = 0; I < N; ++I) Stage.Bus->Tick(.025f); };
        C->Interact(Ice);
        Step(26);
        Inspect(EGroveModule::Cluster, TEXT("grow"));
        C->GetOwner()->AddActorWorldOffset(FVector(-61, 12, 8));
        Step(16);
        Inspect(EGroveModule::Cluster, TEXT("move"));
        C->Interact(Impact, 30);
        Step(8);
        Inspect(EGroveModule::Debris, TEXT("burst"));
        Step(34);
        Inspect(EGroveModule::Debris, TEXT("gather"));
        C->ResetInteraction();
        for (const auto &Pair : Stage.Bus->VisualCounts)
            TestEqual(TEXT("Reset releases every logical copy"), Pair.Value, 0);
    }
    TestEqual(TEXT("Entire sample sequence compared"), Compared, Expected.Num());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveMotionProof, "GroveInteraction.Motion",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveMotionProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    auto *DetailCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"));
    const int32 Old = DetailCVar->GetInt();
    ON_SCOPE_EXIT
    {
        DetailCVar->Set(Old, ECVF_SetByCode);
        Stage.Shutdown();
    };
    DetailCVar->Set(2, ECVF_SetByCode);
    auto *C = Stage.Add("ThermalStone");
    auto *M = CastChecked<UStaticMeshComponent>(C->GetOwner()->GetRootComponent());
    UStaticMesh *Original = M->GetStaticMesh();
    auto *Block = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube"));
    auto *Set = NewObject<UGroveFracturePattern>(C);
    Set->Source = Original;
    Set->Fragments.SetNum(3);
    for (auto &Part : Set->Fragments)
        Part.Mesh = Block;
    TestTrue(TEXT("Matching pattern"), Set->Fits(Original) && !Set->Fits(Block));
    Set->Fragments[0].Mesh = Original;
    TestFalse(TEXT("Never emit a copy of the entire mesh"), Set->Fits(Original));
    Set->Fragments[0].Mesh = Block;
    Set->Fragments[0].Support.SetNumZeroed(129);
    TestFalse(TEXT("Support samples are bounded"), Set->Fits(Original));
    Set->Fragments[0].Support.Reset();
    Set->Fragments[0].VolumeCm3 = -1;
    TestFalse(TEXT("Reject a negative cell volume"), Set->Fits(Original));
    Set->Fragments[0].VolumeCm3 = 0;
    Set->Fragments[0].RestFaces.Add(FPlane(0, 0, 0, 42));
    TestFalse(TEXT("Reject invalid resting normals"), Set->Fits(Original));
    Set->Fragments[0].RestFaces.Reset();
    Set->Fragments[0].RelativeDensity = -.5f;
    TestFalse(TEXT("Reject invalid fragment density"), Set->Fits(Original));
    Set->Fragments[0].RelativeDensity = 1.f;
    C->Fracture = Set;
    C->RegisterComponent();
    auto *Neighbor = Stage.Add("Rock", FVector(24,0,0));
    Neighbor->RegisterComponent();
    int Hits = 0;
    Neighbor->Observed.AddLambda([&Hits](const FInteractionEvent &E) { Hits += E.Type == Impact ? 1 : 0; });
    if (!TestTrue(TEXT("Registered"), C->GetHandle() && Neighbor->GetHandle()))
        return false;
    C->Interact(Ice);
    C->Interact(Impact, 12);
    TestEqual(TEXT("A glancing hit never propagates"), Hits, 0);
    TestTrue(TEXT("A glancing hit does not clear ice"), C->Tags.HasTag(Frozen) && !C->Tags.HasTag(Broken));
    if (!GUsingNullRHI)
    {
        auto Pieces = [&]() {
            int32 Count = 0;
            if (C->Visuals)
                for (const auto &Clip : C->Visuals->Clips)
                    if (Clip.Piece && Clip.Started && Clip.Node.IsValid())
                        ++Count;
            return Count;
        };
        TestTrue(TEXT("Short feedback is scheduled"), C->Visuals &&
            C->Visuals->Clips.ContainsByPredicate([](const FGroveClip &Clip) {
                return Clip.Track.TrackId == TEXT("IceTap") && Clip.Started;
            }));
        const FBox Bounds = Original->GetBoundingBox();
        const FVector Local = Bounds.GetCenter();
        auto Strike = [&](const FVector &Point) {
            C->InteractAt(Impact, 12, FVector::ForwardVector, M->GetComponentTransform().TransformPosition(Point),
                          M->GetUpVector());
            Stage.Bus->Tick(.14f);
        };
        auto Mark = [&](const TCHAR *Name) {
            FLinearColor Site = FLinearColor::Transparent;
            if (C->Visuals && C->Visuals->Surface)
                C->Visuals->Surface->GetVectorParameterValue(FMaterialParameterInfo(Name), Site);
            return Site;
        };
        Strike(Local);
        const auto First = Mark(TEXT("ImpactSite0"));
        TestTrue(TEXT("Glancing contact marks the existing shell in local space"),
                 First.A > 0 && FVector(First.R, First.G, First.B).Equals(Local, .001) &&
                 Mark(TEXT("ImpactAxis0")).A == 1);
        Strike(Local);
        TestTrue(TEXT("Nearby contact extends this crack"), Mark(TEXT("ImpactSite0")).A > First.A &&
                 Mark(TEXT("ImpactSite1")).A == 0);
        const auto OriginalPose = C->GetOwner()->GetActorTransform();
        C->GetOwner()->AddActorWorldOffset(FVector(187, -40, 57));
        C->GetOwner()->AddActorWorldRotation(FRotator(20, 43, -4));
        Strike(Local + Bounds.GetExtent() * .71);
        const auto Next = Mark(TEXT("ImpactSite1"));
        TestTrue(TEXT("A distant mark occupies the second slot"), Next.A > 0 &&
                 FVector(Next.R, Next.G, Next.B).Equals(Local + Bounds.GetExtent() * .71, .001));
        Strike(Local - Bounds.GetExtent() * .84);
        TestTrue(TEXT("Only the oldest mark is replaced"), Mark(TEXT("ImpactSite1")) == Next &&
                 Mark(TEXT("ImpactSite0")) != First && C->Tags.HasTag(Frozen) && Hits == 0);
        C->GetOwner()->SetActorTransform(OriginalPose);
        const FVector SplashLocal = Local + Bounds.GetExtent() * FVector(.32, -.54, .43);
        C->InteractAt(Water, 1, FVector::ForwardVector, M->GetComponentTransform().TransformPosition(SplashLocal),
                      M->GetUpVector());
        for (int32 Step = 0; Step < 16; ++Step)
            Stage.Bus->Tick(.04f);
        TestTrue(TEXT("Thaw clears old sites even under a wet layer"),
                 Mark(TEXT("ImpactSite0")).A == 0 && Mark(TEXT("ImpactSite1")).A == 0);
        bool WetTracked = true;
        for (const FVector Scale : {FVector(1.), FVector(-1.31,.83,1.66)})
        {
            C->GetOwner()->SetActorTransform(FTransform(FRotator(41,-27,13), FVector(223,19,76), Scale));
            Stage.Bus->Tick(.04f);
            const auto Site = Mark(TEXT("WetSite")), Height = Mark(TEXT("HeightPlane"));
            const FVector H(Height.R, Height.G, Height.B);
            const FVector WS = M->GetComponentTransform().TransformPosition(SplashLocal);
            const double Expected = .5 + (WS.Z - M->Bounds.Origin.Z) / FMath::Max(1., 2. * M->Bounds.BoxExtent.Z);
            WetTracked &= FVector(Site.R, Site.G, Site.B).Equals(SplashLocal, .001) && Site.A > 0 &&
                FMath::Abs(H.Dot(SplashLocal * Scale) + Height.A - Expected) < .0001;
        }
        TestTrue(TEXT("Water tracks the hit in local space and flows downhill under mirrored scale"), WetTracked);
        UE_LOG(LogTemp, Display, TEXT("GIS_WET location_and_height=%d"), int32(WetTracked));
        C->GetOwner()->SetActorTransform(OriginalPose);
        UE_LOG(LogTemp, Display, TEXT("GIS_CHIP radius_cm=%.2f local marks, repeat, movement, bound and thaw"), First.A);
        auto BreakRock = [&]() {
            C->ResetInteraction();
            C->Interact(Ice);
            C->Interact(Impact, 30);
            TestTrue(TEXT("Break state is independent of detail"), C->Tags.HasTag(Broken) && C->Tags.HasTag(Restoring));
            TestTrue(TEXT("Hard hits do not also play the weak hit"), C->Visuals &&
                !C->Visuals->Clips.ContainsByPredicate([](const FGroveClip &Clip) {
                    return Clip.Track.TrackId == TEXT("IceTap");
                }));
        };
        BreakRock();
        TestEqual(TEXT("Both actions share one set"), Pieces(), Set->Fragments.Num());
        auto Coated = [&]() {
            int32 Count = 0;
            if (C->Visuals)
                for (const auto &Clip : C->Visuals->Clips)
                    if (Clip.Piece)
                        if (auto *Part = Cast<UStaticMeshComponent>(Clip.Node.Get()))
                            Count += Part->GetOverlayMaterial() ? 1 : 0;
            return Count;
        };
        TestEqual(TEXT("Shards carry over the original coating"), Coated(), Set->Fragments.Num());
        Stage.Bus->Tick(.2f);
        auto HasLanding = [&] {
            return C->Visuals && C->Visuals->Clips.ContainsByPredicate([](const FGroveClip &Clip) {
                return Clip.Track.Motion == EGroveMotion::FragmentContact;
            });
        };
        TestTrue(TEXT("Deferred contacts are scheduled"), HasLanding());
        M->SetStaticMesh(Block);
        Stage.Bus->Tick(.02f);
        TestEqual(TEXT("Replacement retires old fragments"), Pieces(), 0);
        TestFalse(TEXT("Replacement retires pending landing feedback"), HasLanding());
        M->SetStaticMesh(Original);
        for (int32 I = 0; I < 32; ++I)
            Stage.Bus->Tick(.1f);
        TestTrue(TEXT("Mid-restore replacement leaves the owner usable"), !C->GetOwner()->IsHidden() &&
                 C->GetOwner()->GetActorEnableCollision() && C->Tags.IsEmpty());
        DetailCVar->Set(1, ECVF_SetByCode);
        BreakRock();
        TestEqual(TEXT("Low detail falls back to ordinary debris"), Pieces(), 0);
        TestTrue(TEXT("Fallback debris is visible"), C->Visuals &&
            C->Visuals->Clips.ContainsByPredicate([](const FGroveClip &Clip) {
                return Clip.Track.Module == EGroveModule::Debris && Clip.Started && Clip.Node.IsValid();
            }));
        C->ResetInteraction();
        DetailCVar->Set(2, ECVF_SetByCode);
        const int32 Prior = Stage.Bus->VisualCounts.FindRef(EGroveModule::Debris);
        Stage.Bus->VisualCounts.Add(EGroveModule::Debris, 339);
        BreakRock();
        TestEqual(TEXT("Never allocate a partial authored set"), Pieces(), 0);
        TestFalse(TEXT("Generic fallback has no contact dependencies"), HasLanding());
        C->ResetInteraction();
        TestEqual(TEXT("Fallback releases just its own slots"), Stage.Bus->VisualCounts.FindRef(EGroveModule::Debris), 339);
        auto *RockBreak = C->Instances.FindRef(TEXT("Break")).Get();
        if (!TestTrue(TEXT("Break style available"), RockBreak && RockBreak->LoadedStyle))
            return false;
        // A custom track placed before the rock must not consume the last three slots.
        auto *Crowded = DuplicateObject<UInteractionPresentationDefinition>(RockBreak->LoadedStyle, RockBreak);
        FGroveTrack Ornament;
        Ornament.TrackId = TEXT("LooseGravel");
        Ornament.Module = EGroveModule::Debris;
        Ornament.Mesh = Block;
        Ornament.Count = 12;
        Crowded->Tracks.Insert(Ornament, 0);
        RockBreak->LoadedStyle = Crowded;
        Stage.Bus->VisualCounts.Add(EGroveModule::Debris, 337);
        C->Interact(Ice);
        C->Interact(Impact, 30);
        TestEqual(TEXT("Closed solid has priority over loose gravel"), Pieces(), Set->Fragments.Num());
        TestEqual(TEXT("Complete set stays in budget"), Stage.Bus->VisualCounts.FindRef(EGroveModule::Debris), 340);
        C->ResetInteraction();
        TestEqual(TEXT("Only the reserved cells retire"), Stage.Bus->VisualCounts.FindRef(EGroveModule::Debris), 337);
        Stage.Bus->VisualCounts.Add(EGroveModule::Debris, Prior);
        BreakRock();
        TestEqual(TEXT("Full detail can be reacquired"), Pieces(), Set->Fragments.Num());
        auto Seal = [&]() -> const FGroveClip * {
            return C->Visuals ? C->Visuals->Clips.FindByPredicate([](const FGroveClip &Clip) {
                return Clip.Track.TrackId == TEXT("Audio_Regenerate");
            }) : nullptr;
        };
        TestTrue(TEXT("Reassembly cue waits for the return flight"), Seal() && !Seal()->Started && Seal()->Age < 0);
        int32 Dust = 0, Sounds = 0;
        bool Timed = true;
        TSet<int32> Sources;
        for (int32 I = 1; I <= 100; ++I)
        {
            Stage.Bus->Tick(.01f);
            for (const auto &Cue : C->Visuals->Clips)
            {
                if (Cue.Track.Motion != EGroveMotion::FragmentContact || !Cue.Started || Cue.Age >= .01f)
                    continue;
                const auto *Part = C->Visuals->Clips.FindByPredicate([&](const FGroveClip &Clip) {
                    return Clip.Piece && Clip.Index == Cue.SourcePiece && Clip.Serial == Cue.Serial;
                });
                Timed &= Part && Part->Piece->ContactPoint().Equals(Cue.Origin, .01) && Cue.Node.IsValid() &&
                    FMath::Abs(Part->Piece->ContactTime(*Part) - (I * .01 - Cue.Age)) < .001 &&
                    Cue.Node->GetComponentLocation().Equals(Cue.Origin, .01);
                if (Cue.Track.Module == EGroveModule::Niagara)
                {
                    Sources.Add(Cue.SourcePiece);
                    ++Dust;
                }
                else if (Cue.Track.Module == EGroveModule::Audio)
                    ++Sounds;
            }
        }
        TestTrue(TEXT("Only distinct rock contacts cause local dust bursts"), Dust > 0 && Dust <= 3 && Sources.Num() == Dust);
        TestEqual(TEXT("One shared settling sound"), Sounds, 1);
        TestTrue(TEXT("Landing cues are driven by the actual location and time of contact"), Timed);
        UE_LOG(LogTemp, Display, TEXT("GIS_LANDING puffs=%d sounds=%d timing=%d"), Dust, Sounds, int32(Timed));
        TestEqual(TEXT("Coating fades independently of the fragments"), Coated(), 0);
        TestEqual(TEXT("Only the overlay is released"), Pieces(), Set->Fragments.Num());
        TestTrue(TEXT("No restore impact during the first bounce"), Seal() && !Seal()->Started);
        for (int32 I = 0; I < 11; ++I)
            Stage.Bus->Tick(.1f);
        TestTrue(TEXT("Return sound ends with reassembly"), Seal() && Seal()->Started &&
                 FMath::IsNearlyEqual(Seal()->Duration - Seal()->Age, .9f, .02f));
        BreakRock();
        TestTrue(TEXT("Reset retires the playing cue and rearms a single delay"), Seal() && !Seal()->Started);
        C->UnregisterComponent();
        TestTrue(TEXT("Detach releases all carriers"), !C->Visuals && !C->GetHandle());
        Stage.Bus->Tick(2.5f);
        TestEqual(TEXT("No late audio after detach"), Stage.Bus->VisualCounts.FindRef(EGroveModule::Audio), 0);
        C->RegisterComponent();
    }
    C->ResetInteraction();
    Neighbor->Observed.Clear();
    auto *Tree = Stage.Add("FireTree", FVector(0, 1500, 0), "WestPine");
    Tree->RegisterComponent();
    auto *Fall = Cast<UCollapseBehavior>(Tree->Instances.FindRef(TEXT("Collapse")).Get());
    if (!TestNotNull(TEXT("Collapse"), Fall))
        return false;
    int LandedCount = 0;
    Tree->Observed.AddLambda([&LandedCount](const FInteractionEvent &E) { LandedCount += E.Type == Landed ? 1 : 0; });
    auto Heard = [&]() {
        return Tree->Visuals && Tree->Visuals->Clips.ContainsByPredicate([](const FGroveClip &Clip) {
            return Clip.Track.Phase == EGroveVisualPhase::Touchdown &&
                   Clip.Track.Module == EGroveModule::Audio && Clip.Started;
        });
    };
    auto Tick = [&](int32 Steps) { for (int32 N = 0; N < Steps; ++N) Stage.Bus->Tick(.01f); };
    Tree->Interact(FireImpact, 30, FVector::ForwardVector);
    Tick(33);
    TestTrue(TEXT("No contact while upright"), !Heard() && !LandedCount);
    Tree->ResetInteraction();
    Tick(160);
    TestTrue(TEXT("No delayed impact after cancellation"), !Heard() && !LandedCount);
    Tree->Interact(FireImpact, 30, FVector::ForwardVector);
    Tick(104);
    if (!GUsingNullRHI)
        TestTrue(TEXT("First contact precedes settling"), Heard() && !LandedCount);
    Tick(40);
    TestEqual(TEXT("Exactly one gameplay landing"), LandedCount, 1);
    auto *Field = Cast<UAreaEffectBehavior>(Tree->Instances.FindRef(TEXT("CrownFire")).Get());
    if (!TestNotNull(TEXT("Landing area"), Field))
        return false;
    const FVector Site = Field->Cause.Hit;
    const FVector Edge = Site + Field->Radius * FVector::ForwardVector;
    TestTrue(TEXT("Footprint is horizontal and includes its boundary"),
             Field->CoversPoint(Edge + FVector(0,0,800)) && !Field->CoversPoint(Edge + FVector(1,0,0)));
    Tree->Interact(Water, 30);
    TestTrue(TEXT("Water on a trunk preserves a live ground fire"), Tree->Tags.HasTag(Zone) && !Tree->Tags.HasTag(Burning));
    Tree->Interact(Fire, 30);
    Tree->Interact(WaterGround, 30);
    TestTrue(TEXT("Ground water requires explicit contact"), Tree->Tags.HasTag(Zone));
    auto Spray = [&](FVector Where) {
        Tree->InteractAt(WaterGround, 30, FVector::ForwardVector, Where, FVector::UpVector);
    };
    Spray(Edge + FVector(5,0,0));
    TestTrue(TEXT("Water outside the footprint cannot cancel it"), Field->CoversPoint(Site));
    Tick(27);
    const int32 Pulses = Field->Beats;
    Spray(Site);
    Tick(55);
    TestTrue(TEXT("Only the targeted fire is quenched"), !Field->CoversPoint(Site) &&
        !Tree->Tags.HasTag(Zone) && Tree->Tags.HasTag(Burning) && Tree->Tags.HasTag(Fallen) && Field->Beats == Pulses);
    auto CountResidual = [&](bool Root) {
        int32 Count = 0;
        if (Tree->Visuals)
            for (const auto &Clip : Tree->Visuals->Clips)
                if ((Root ? Clip.Track.Motion == EGroveMotion::StemHeat : Clip.Behavior.Get() == Field) &&
                    Clip.Residual && Clip.Node.IsValid() && Clip.GroundParameters.Y == 0.f &&
                    Clip.GroundParameters.Z > 0.f)
                    ++Count;
        return Count;
    };
    if (!GUsingNullRHI)
        TestEqual(TEXT("Cold ground mark is independent of damage"), CountResidual(false), 1);
    Spray(Site);
    Tick(645);
    TestTrue(TEXT("No residual zone activity or duplicate events"), !CountResidual(false) &&
             Field->Beats == Pulses && LandedCount == 1);
    if (!GUsingNullRHI)
        TestEqual(TEXT("Only the separate timber mark outlives the fire area"), CountResidual(true), 1);
    Tick(960);
    TestTrue(TEXT("Timber and zone both retire without further pulses"), !CountResidual(false) &&
             !CountResidual(true) && Field->Beats == Pulses && LandedCount == 1);
    UE_LOG(LogTemp, Display, TEXT("GIS_ZONE targeted contact, trunk independence, pulses=%d and cleanup checked"), Pulses);
    Tree->Observed.Clear();
    Tree->ResetInteraction();
    if (!GUsingNullRHI)
    {
        auto *Sapling = Stage.Add("FireTree", FVector(0, -1500, 0), "GroveFir");
        auto *Pine = CastChecked<UStaticMeshComponent>(Sapling->GetOwner()->GetRootComponent());
        const int32 Slot = Pine->GetCustomPrimitiveDataIndexForVectorParameter(TEXT("GroveBranchResponse"));
        if (!TestEqual(TEXT("An opt-in leaf material"), Slot, 12))
            return false;
        Sapling->RegisterComponent();
        const int32 FloorSlot = Pine->GetCustomPrimitiveDataIndexForVectorParameter(TEXT("GroveBranchFloor"));
        if (!TestEqual(TEXT("Dedicated floor channel"), FloorSlot, 24))
            return false;
        auto WithBed = [&] {
            auto *Fall = Cast<UCollapseBehavior>(Sapling->Instances.FindRef(TEXT("Collapse")).Get());
            if (Fall)
            {
                Fall->AutoLength = true;
                Fall->TerrainRadius = 48.f;
            }
            return Fall != nullptr;
        };
        if (!TestTrue(TEXT("Collapse is installed"), WithBed()))
            return false;
        Pine->SetCustomPrimitiveDataFloat(1, .78f);
        auto Channel = [&](int32 I) {
            const auto &D = Pine->GetCustomPrimitiveData().Data;
            return D.IsValidIndex(I) ? D[I] : 0.f;
        };
        auto Bend = [&]() { return FVector(Channel(Slot), Channel(Slot+1), Channel(Slot+2)).Size(); };
        Sapling->Interact(FireImpact, 30, FVector::ForwardVector);
        Tick(80);
        const double Peak = Bend();
        TestTrue(TEXT("Branch tips trail a falling trunk"), Peak > 1. && Peak <= 36.01);
        TestTrue(TEXT("Burn response reaches the masked canopy"), Channel(Slot+3) > .2f);
        Tick(150);
        TestTrue(TEXT("Branches settle after contact"), Bend() < .4);
        TestTrue(TEXT("Settled limbs retain the measured support"), Channel(FloorSlot+3)>0.f);
        UE_LOG(LogTemp, Display, TEXT("GIS_BRANCH_FLOOR %.4f %.4f %.4f limit=%.3f"),
               Channel(FloorSlot), Channel(FloorSlot+1), Channel(FloorSlot+2), Channel(FloorSlot+3));
        Sapling->ResetInteraction();
        TestTrue(TEXT("Release restores neutral leaves and preserves unrelated data"),
                 Bend() == 0 && Channel(Slot+3) == 0 && Channel(FloorSlot+3) == 0 && Channel(1) == .78f);
        WithBed();
        Sapling->Interact(FireImpact, 30, FVector::ForwardVector);
        Tick(6);
        Pine->SetCustomPrimitiveDataFloat(FloorSlot, 19.f);
        Tick(2);
        Sapling->ResetInteraction();
        TestEqual(TEXT("Ground response preserves a later writer"), Channel(FloorSlot), 19.f);
        Pine->SetCustomPrimitiveDataVector4f(FloorSlot, FVector4f(0, 0, 0, 0));
        Sapling->Interact(Fire, 30);
        Tick(15);
        Pine->SetCustomPrimitiveDataFloat(Slot, 14.f);
        Tick(10);
        Sapling->ResetInteraction();
        TestEqual(TEXT("Never overwrite a new owner"), Channel(Slot), 14.f);
        Pine->SetCustomPrimitiveDataVector4f(Slot, FVector4f(0, 0, 0, 0));
        UE_LOG(LogTemp, Display, TEXT("GIS_BRANCH moving_cm=%.3f slot=%d settled, reset and takeover checked"), Peak, Slot);
        auto *Barrel = Stage.Add("PowderBarrel", FVector(0, -2400, 0), "GroveCask");
        auto *Cask = CastChecked<UStaticMeshComponent>(Barrel->GetOwner()->GetRootComponent());
        auto *Staves = NewObject<UGroveFracturePattern>(Barrel);
        Staves->Source = Cask->GetStaticMesh();
        Staves->Fragments.SetNum(3);
        for (auto &Part : Staves->Fragments)
            Part.Mesh = Block;
        Barrel->Fracture = Staves;
        Barrel->RegisterComponent();
        auto Detonate = [&](bool OptIn, int32 DetailLevel, bool Matching, int32 Expected) {
            auto *Blast = Cast<UExplodeBehavior>(Barrel->Instances.FindRef(TEXT("Explode")).Get());
            if (!TestNotNull(TEXT("Explode behavior"), Blast))
                return;
            DetailCVar->Set(DetailLevel, ECVF_SetByCode);
            Staves->Source = Matching ? Cask->GetStaticMesh().Get() : Original;
            Blast->UseFracture = OptIn;
            Blast->FragmentLifetime = 3.6f;
            Barrel->Interact(Fire, 30);
            Tick(120);
            int32 Count = 0;
            bool Generic = false;
            if (Barrel->Visuals)
                for (const auto &Clip : Barrel->Visuals->Clips)
                    if (Clip.Started && Clip.Node.IsValid() && Clip.Track.TrackId == TEXT("Staves"))
                    {
                        if (Clip.Piece && Clip.Duration == 3.6f)
                            ++Count;
                        else
                            Generic = true;
                    }
            TestTrue(TEXT("Art cannot change gameplay"), Barrel->Explosions == 1 && Barrel->Tags.HasTag(Broken));
            TestTrue(TEXT("All original pieces or just fallback"), Count == Expected && Generic == (Count == 0));
            Barrel->ResetInteraction();
            TestTrue(TEXT("Reset clears debris"), !Barrel->Visuals || Barrel->Visuals->Clips.IsEmpty());
        };
        Detonate(false, 2, true, 0);
        Detonate(true, 1, true, 0);
        Detonate(true, 2, false, 0);
        Detonate(true, 2, true, 3);
        UE_LOG(LogTemp, Display, TEXT("GIS_DISASSEMBLE opt_in, low, mismatch, full and reset checked"));
    }
    for (const auto &Pair : Stage.Bus->VisualCounts)
        TestEqual(TEXT("No residual presentation budget"), Pair.Value, 0);
    UE_LOG(LogTemp, Display, TEXT("GIS_MOTION matching, saturation, replacement, cancellation and landing checked"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveContactProof, "GroveInteraction.Contacts",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveContactProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    auto *Fit = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.FragmentContact"));
    const int32 Old = Fit->GetInt();
    ON_SCOPE_EXIT
    {
        Fit->Set(Old, ECVF_SetByCode);
        Stage.Shutdown();
    };
    Fit->Set(1, ECVF_SetByCode);
    {
        auto *Trunk = Stage.Mesh(TEXT("/Engine/BasicShapes/Cube"), FVector(0,3200,199), FVector(.3,.3,4.));
        auto *Fall = NewObject<UCollapseBehavior>(Trunk);
        Fall->AutoLength = true;
        Fall->RestAngle = 90.f;
        constexpr double Pitch = 11.;
        const FVector D = FVector::ForwardVector;
        auto Resolve = [&] { return FInteractionGeometry::Resolve(Trunk, NAME_None, Fall); };
        const auto Stock = Resolve().SolveFall(*Fall, D);
        TestTrue(TEXT("Manual tilt without terrain lookups"), Stock.Samples == 0 &&
                 Stock.Tip.Equals(FVector(400,3200,-1), .01));
        Fall->TerrainRadius = 36.f;
        const auto Flat = Resolve().SolveFall(*Fall, D);
        const auto Bed = Flat.BranchFloor;
        TestTrue(TEXT("Terrain contact is relative to the mesh"), Bed.W > 0.f &&
                 FMath::IsNearlyEqual(Bed.X, Bed.Y, .001f) && FMath::IsNearlyEqual(Bed.X, Bed.Z, .001f));
        for (const double Y : {-48.,0.,48.})
        {
            const FVector Under(140,Y,Bed.X-31.);
            const FVector Delta = FInteractionGeometry::BranchDeflection(Bed, Under, D, .37f);
            TestTrue(TEXT("Compressed twigs deflect toward their own side"), Delta.Y*Y >= 0 && Delta.X>0 &&
                     Delta.Z > 31 && Delta.Z < 38 && Delta.Size() < 49);
            TestTrue(TEXT("A standing stem and the actual pivot stay fixed"),
                     FInteractionGeometry::BranchDeflection(Bed, FVector::ZeroVector, D, 0.f).IsZero() &&
                     FInteractionGeometry::BranchDeflection(Bed, D, D, 0.f).IsZero() &&
                     FInteractionGeometry::BranchDeflection(Bed, Under, FVector::UpVector, .37f).IsZero());
            TestTrue(TEXT("A drooping twig at root height is still supported away from the axis"),
                     FInteractionGeometry::BranchDeflection(Bed, Under, D, 0.f).Z > 31.);
            TestTrue(TEXT("Above ground and opt-out are neutral"),
                     FInteractionGeometry::BranchDeflection(Bed, Under + FVector(0,0,45), D, .37f).IsZero() &&
                     FInteractionGeometry::BranchDeflection(Stock.BranchFloor, Under, D, .37f).IsZero());
        }
        TestTrue(TEXT("Tapered support on flat terrain"), Flat.Samples == 7 && Flat.Angle > 81.f && Flat.Angle < 82.f);
        auto Lean = Resolve();
        Lean.Top += FVector(27., -3., 0.);
        const auto Bent = Lean.SolveFall(*Fall, D);
        const auto BentPose = FInteractionGeometry::Pose(Lean.Initial, Lean.Pivot, Bent.Rotation);
        TestTrue(TEXT("A leaning stem obeys the same clearance and preserves lateral offset"),
            Bent.Samples == 7 && Bent.Angle < Flat.Angle - 3.f && Bent.Angle > Flat.Angle - 5.f &&
            FMath::IsNearlyEqual(Bent.Tip.Z, Flat.Tip.Z, .01) && FMath::IsNearlyEqual(Bent.Tip.Y, 3197., .01) &&
            BentPose.TransformPosition(Lean.Initial.InverseTransformPosition(Lean.Top)).Equals(Bent.Tip, .001));
        auto *Obstacle = Stage.Mesh(TEXT("/Engine/BasicShapes/Cube"), FVector(213,3200,48), FVector(.75,1.,1.));
        Obstacle->AddInstanceComponent(NewObject<UInteractionComponent>(Obstacle));
        const auto Behind = Resolve().SolveFall(*Fall, D);
        TestTrue(TEXT("An interactive prop cannot hold up the crown"), Behind.Tip.Equals(Flat.Tip, .01));
        const double Offset = 50. / FMath::Cos(FMath::DegreesToRadians(Pitch));
        auto *Slope = Stage.Mesh(TEXT("/Engine/BasicShapes/Cube"), FVector(0,3200,-1.-Offset), FVector(13,4,1));
        Slope->SetActorRotation(FRotator(Pitch,0,0));
        const auto G = Resolve();
        const auto Uphill = G.SolveFall(*Fall, D);
        const auto Pose = FInteractionGeometry::Pose(G.Initial, G.Pivot, Uphill.Rotation);
        TestTrue(TEXT("Uphill endpoint, preview and gameplay agree"),
            Uphill.Samples == 7 && Uphill.Angle > 68.f && Uphill.Angle < 73.f &&
            G.Hit(*Fall, D).Equals(Uphill.Tip, .001) &&
            Pose.TransformPosition(G.Initial.InverseTransformPosition(G.Top)).Equals(Uphill.Tip, .001));
        Fall->RestAngle = 55;
        TestEqual(TEXT("Designer angle is a hard maximum"), Resolve().SolveFall(*Fall, D).Angle, 55.f);
        Fall->AutoLength = false;
        Fall->Length = 212;
        const auto Manual = Resolve().SolveFall(*Fall, D);
        TestTrue(TEXT("Preserve legacy manual reach"), Manual.Samples == 0 &&
                 Manual.Tip.Equals(Trunk->GetActorLocation() + 212. * D, .001));
        UE_LOG(LogTemp, Display, TEXT("GIS_TERRAIN flat_deg=%.4f uphill_deg=%.4f slope_deg=%.1f points=%d"),
               Flat.Angle, Uphill.Angle, Pitch, Uphill.Samples);
    }
    auto *Source = Stage.Mesh("Ridge", FVector(0, 0, 175))->GetStaticMeshComponent();
    auto *Block = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube"));
    if (!TestNotNull(TEXT("Contact source"), Source->GetStaticMesh().Get()) || !TestNotNull(TEXT("Cube"), Block))
        return false;
    auto *Set = NewObject<UGroveFracturePattern>(Source);
    Set->Source = Source->GetStaticMesh();
    Set->Fragments.SetNum(2);
    for (auto &Part : Set->Fragments)
    {
        Part.Mesh = Block;
        Part.VolumeCm3 = 1'000'000;
        for (double X : {-50., 50.})
            for (double Y : {-50., 50.})
                for (double Z : {-50., 50.})
                    Part.Support.Emplace(X,Y,Z);
        for (const auto &Axis : {FVector::ForwardVector,FVector::RightVector,FVector::UpVector})
        {
            Part.RestFaces.Add(FPlane(Axis, 50.));
            Part.RestFaces.Add(FPlane(-Axis, 50.));
        }
    }
    if (!TestTrue(TEXT("Valid support planes"), Set->Fits(Source->GetStaticMesh())))
        return false;
    const auto &Vertices = Set->Fragments[0].Support;
    int32 Samples = 0;
    double Worst = 0;
    double WorstRetreat = 0;
    for (const FVector Scale : {FVector(1), FVector(-1.28,.58,1.4), FVector(.42,1.05,.66)})
    {
        Source->SetWorldTransform(FTransform(FRotator(12,63,-8), FVector(110,-123,175), Scale));
        FGroveClip Clips[2];
        for (int32 I = 0; I < 2; ++I)
        {
            auto &C = Clips[I];
            C.Piece = MakeShared<FGrovePiecePath>(Set, I);
            C.Input.Strength = 12;
            C.Input.HasContact = true;
            C.Input.Hit = Source->GetComponentLocation() + FVector(22,42,11);
            C.Track.Motion = EGroveMotion::Gather;
            C.Duration = 3.5f;
            // Intentionally identical initial centres and launch impulses.
            C.Scatter = FVector(.3,-.1,.84).GetSafeNormal();
        }
        FGrovePiecePath::Plan(Clips, Source);
        FGroveFootprint Bounds[2];
        for (int32 I = 0; I < 2; ++I)
        {
            auto &C = Clips[I];
            if (!TestTrue(TEXT("Prepared shape"), C.Piece->Prepare(C, Source) == Block))
                return false;
            const FTransform Home = Source->GetComponentTransform();
            TestTrue(TEXT("No discontinuity at release"), C.Piece->Pose(C, Home).Equals(Home, .001));
            C.Age = 1.59f;
            const auto Rest = C.Piece->Pose(C, Home);
            double Lowest = 1.e6;
            int32 Corners = 0;
            for (const FVector &Vertex : Vertices)
                Lowest = FMath::Min(Lowest, Rest.TransformPosition(Vertex).Z);
            for (const FVector &Vertex : Vertices)
                Corners += FMath::Abs(Rest.TransformPosition(Vertex).Z - Lowest) < .015 ? 1 : 0;
            Worst = FMath::Max(Worst, FMath::Abs(Lowest + 1.));
            TestTrue(TEXT("Contact is on the world floor"), FMath::Abs(Lowest + 1.) < .9);
            TestEqual(TEXT("One whole face rests on the plane"), Corners, 4);
            Bounds[I].Project(Vertices, FVector::ZeroVector, Scale, Rest.GetRotation(), 50.);
            C.Track.Motion = EGroveMotion::Burst;
            double Previous = 1.;
            for (int32 Step = 70; Step <= 100; ++Step)
            {
                C.Age = C.Duration * Step / 100.f;
                const FTransform Pose = C.Piece->Pose(C, Home);
                double Bottom = 1.e6;
                for (const FVector &Vertex : Vertices)
                    Bottom = FMath::Min(Bottom, Pose.TransformPosition(Vertex).Z);
                WorstRetreat = FMath::Max(WorstRetreat, FMath::Abs(Bottom - Lowest));
                const double Ratio = Pose.GetScale3D().X / Scale.X;
                TestTrue(TEXT("Fallback debris retires monotonically"), Ratio >= 0. && Ratio < Previous + .00001);
                Previous = Ratio;
            }
            TestTrue(TEXT("Fallback debris is gone at release"), Previous < .00001);
            C.Track.Motion = EGroveMotion::Gather;
            const FTransform Moved(FRotator(-13,4,38), FVector(-71,220,146), Scale * .89);
            C.Age = C.Duration;
            TestTrue(TEXT("Gather follows the current transform"), C.Piece->Pose(C, Moved).Equals(Moved, .001));
            for (int32 Step = 0; Step <= 120; ++Step)
            {
                C.Age = C.Duration * Step / 120.f;
                const FTransform Pose = C.Piece->Pose(C, Home);
                TestTrue(TEXT("Finite pose throughout flight, bounces and gather"),
                         !Pose.ContainsNaN() && Pose.GetRotation().IsNormalized());
                ++Samples;
            }
        }
        TestTrue(TEXT("Coincident launches separate"), Bounds[0].Separate(Bounds[1],
            Clips[0].Landing - Clips[1].Landing, .0).IsNearlyZero());
    }
    TestTrue(TEXT("Fallback debris stays seated throughout retirement"), WorstRetreat < .02);
    UE_LOG(LogTemp, Display, TEXT("GIS_RETIRE poses=%d support_drift_cm=%.6f"), 3 * 2 * 31, WorstRetreat);
    UE_LOG(LogTemp, Display, TEXT("GIS_CONTACT poses=%d worst_floor_cm=%.4f mirrored and nonuniform checked"),
           Samples, Worst);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveLimbProof, "GroveInteraction.Branches",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveLimbProof::RunTest(const FString &)
{
    const FBox Box(FVector(-200,-200,0), FVector(200,200,800));
    const FVector Start(4,2,354), Tip(142,-19,379), Knot(76,3,346);
    const FTransform Planted(FRotator(-3,37,7), FVector(136800,370500,420), FVector(-1.,.52,.78));
    FGroveFuelPath Route;
    Route.Resolve(Box, Tip, &Start, &Knot);
    TestTrue(TEXT("Route crosses all three wood landmarks"),
        Route.HasLimb && Route.Point(0).Equals(Start) && Route.Point(.5f).Equals(Knot) && Route.Point(1).Equals(Tip));
    TArray<FVector> Reference;
    int32 Samples = 0;
    for (const int32 Hz : {30,60,120})
        for (bool Direct : {false,true})
        {
            FGroveClip C;
            C.Input.HasContact = true;
            C.Input.Hit = Planted.TransformPosition(Direct ? Tip : FVector(0,0,168));
            C.Duration = 6;
            C.Scatter = FVector(.42, -.171, .61);
            auto Moving = Route;
            Moving.Ignite(C, Box, Planted);
            TestTrue(TEXT("Trunk spreads outward and a direct tip ignition spreads inward"),
                     Direct ? Moving.From == 1 && Moving.To == 0 && C.Age > -.05f :
                     Moving.From == 0 && Moving.To == 1 && C.Age < -.15f);
            TestTrue(TEXT("The travel delay does not extend the burn lifetime"),
                     FMath::IsNearlyEqual(C.Duration - C.Age, 6.f, .00001f));
            for (int32 I = 0; I <= Hz*2; ++I)
            {
                const float T = float(I)/Hz;
                float Factor = 1;
                const float Sway = Moving.Sample(C, T, Factor);
                const FTransform Space(FRotator(-3 + 44*T,37,7), Planted.GetLocation(), Planted.GetScale3D());
                const FVector Point = Space.TransformPosition(C.LocalContact);
                if (!Box.IsInsideOrOn(C.LocalContact) || !FMath::IsFinite(Factor) || Factor <= 0 ||
                    !(Sway >= 0 && Sway <= 1) || Point.ContainsNaN())
                    return TestTrue(TEXT("Finite route while falling"), false);
                ++Samples;
                if (I % (Hz/30) == 0)
                {
                    const int32 Index = I / (Hz/30) + (Direct ? 61 : 0);
                    if (Hz == 30)
                        Reference.Add(Point);
                    else if (!Point.Equals(Reference[Index], .0002))
                        return TestTrue(TEXT("Clock matches the 30 Hz reference in world centimetres"), false);
                }
            }
            TestTrue(TEXT("The travelling edge reaches the opposite end"),
                     FVector::Distance(C.LocalContact, Direct ? Start : Tip) < 34.);
        }
    FGroveFuelPath Pin;
    Pin.Resolve(Box, Tip, nullptr, nullptr);
    TestTrue(TEXT("One tip is a stationary flame"), !Pin.HasLimb && Pin.Point(.45f).Equals(Tip));
    const FVector Wrong(-180,0,780);
    Pin.Resolve(Box, Tip, &Start, &Wrong);
    TestTrue(TEXT("A looping fork falls back to the segment"), Pin.HasLimb && Pin.Bend.IsNearlyZero());
    const FVector Missing(-400,0,700);
    Pin.Resolve(Box, Tip, &Missing, nullptr);
    TestFalse(TEXT("Outside root discarded"), Pin.HasLimb);
    UE_LOG(LogTemp, Display, TEXT("GIS_LIMB rates=30,60,120 directions=2 samples=%d repeated=%d"), Samples, Reference.Num());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveFuelProof, "GroveInteraction.Fuel",
    EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveFuelProof::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
        return false;
    ON_SCOPE_EXIT { Stage.Shutdown(); };
    auto *Keg = Stage.Add("PowderBarrel", FVector(0,500,0), "GroveCask");
    auto *Tree = Stage.Add("FireTree", FVector(0,-500,0), "GroveFir");
    // Compare one preset on a tree with authored limbs and the unmodified socketless fixture.
    auto *Plain = Stage.Add("FireTree", FVector(0,1250,0), "WestPine");
    Keg->RegisterComponent();
    Tree->RegisterComponent();
    Plain->RegisterComponent();
    auto *Wood = Cast<UBurnBehavior>(Keg->Instances.FindRef("Burn").Get());
    auto *Bark = Cast<UBurnBehavior>(Tree->Instances.FindRef("Burn").Get());
    auto *Mask = LoadObject<UTexture2D>(nullptr, *(Base + TEXT("Textures/T_IceVeil")));
    if (!TestTrue(TEXT("Authored wood profiles"), Wood && Bark && Mask && Wood->BurnSurface == EGroveBurnSurface::Staves &&
                  Bark->BurnSurface == EGroveBurnSurface::Timber))
        return false;
    auto Read = [](UInteractionComponent *Item, float Expected) {
        float Actual = -1;
        return Item->Visuals && Item->Visuals->Surface &&
               Item->Visuals->Surface->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Fuel")), Actual) &&
               Actual == Expected;
    };
    Keg->Interact(Fire, 30);
    Tree->Interact(Fire, 30);
    Plain->Interact(Fire, 30);
    Stage.Bus->Tick(.14f);
    if (!GUsingNullRHI)
    {
        TestTrue(TEXT("Cask uses procedural stave mask by default"), Read(Keg, 2));
        TestTrue(TEXT("Trunk follows the grain"), Read(Tree, 1));
        auto Routes = [](UInteractionComponent *Item) {
            int32 Count = 0;
            if (Item->Visuals)
                for (const auto &Clip : Item->Visuals->Clips)
                    Count += int32(Clip.Fuel.IsValid());
            return Count;
        };
        auto Sites = [](UInteractionComponent *Item) {
            const auto *Mesh = CastChecked<UStaticMeshComponent>(Item->GetOwner()->GetRootComponent());
            FGroveFuelSites Found;
            if (!Mesh->GetStaticMesh())
                return -1;
            Found.Gather(*Mesh->GetStaticMesh());
            return int32(Found.Tips.Num());
        };
        const int32 AuthoredSites = Sites(Tree);
        const int32 ActiveRoutes = Routes(Tree);
        TestTrue(TEXT("Detailed fir activates authored fuel paths only"),
                 AuthoredSites > 0 && ActiveRoutes > 0 && ActiveRoutes <= AuthoredSites);
        TestTrue(TEXT("Same fire preset on a tree without sockets keeps the stem effect"),
                 Sites(Plain) == 0 && Plain->Tags.HasTag(Burning) && Plain->Visuals &&
                 Plain->Visuals->Active() && Routes(Plain) == 0);
        TestTrue(TEXT("The barrel burns without a crown"), Keg->Visuals && Keg->Visuals->Active() && Routes(Keg) == 0);
        UE_LOG(LogTemp, Display, TEXT("GIS_FUEL_ROUTES sites=%d fir=%d plain=%d barrel=%d"),
               AuthoredSites, ActiveRoutes, Routes(Plain), Routes(Keg));
        // Use a bundled linear mask as a binding probe, without importing a host-only texture.
        Wood->FuelMask = Mask;
        Stage.Bus->Tick(.02f);
        UTexture *Bound = nullptr;
        TestTrue(TEXT("UV mask reaches the private MID"), Read(Keg, 3) &&
                 Keg->Visuals->Surface->GetTextureParameterValue(FMaterialParameterInfo(TEXT("FuelMap")), Bound) &&
                 Bound == Mask);
        Wood->FuelMask = nullptr;
        Stage.Bus->Tick(.02f);
        TestTrue(TEXT("Removing the mask restores the fallback"), Read(Keg, 2) && Read(Tree, 1));
    }
    TestTrue(TEXT("Changing the surface leaves both timers active"), Wood->Stacks == 1 && Bark->Stacks == 1 &&
             Keg->Tags.HasTag(Burning) && Tree->Tags.HasTag(Burning));
    Keg->ResetInteraction();
    Tree->ResetInteraction();
    Plain->ResetInteraction();
    TestFalse(TEXT("Reset clears burning"), Keg->Tags.HasTag(Burning) || Tree->Tags.HasTag(Burning) ||
              Plain->Tags.HasTag(Burning));
    if (!GUsingNullRHI)
    {
        auto *Pine = CastChecked<UStaticMeshComponent>(Tree->GetOwner()->GetRootComponent());
        const int32 Slot = Pine->GetCustomPrimitiveDataIndexForVectorParameter(TEXT("GroveScorchResponse"));
        if (!TestEqual(TEXT("Scorch history is opt-in"), Slot, 16))
            return false;
        auto Marks = [&](int32 Band) {
            const auto &Values = Pine->GetCustomPrimitiveData().Data;
            return Values.IsValidIndex(Slot+Band) ? Values[Slot+Band] : 0.f;
        };
        auto Step = [&](int32 N) { while (N-- > 0) Stage.Bus->Tick(.025f); };
        auto Light = [&](float Z) {
            const auto Box = Pine->GetStaticMesh()->GetBoundingBox();
            const auto P = Pine->GetComponentTransform().TransformPosition(FMath::Lerp(Box.Min, Box.Max, double(Z)));
            Tree->InteractAt(Fire, 30, FVector::ForwardVector, P, FVector::UpVector);
        };
        Light(.03f);
        Step(18);
        const float BaseMark = Marks(0);
        TestTrue(TEXT("The crown is cool after a short low ignition"), BaseMark > .1f && Marks(3) == 0);
        Tree->Interact(Water, 30);
        Step(92);
        int32 GroundMarks = 0;
        if (Tree->Visuals)
            for (const auto &Clip : Tree->Visuals->Clips)
                if (Clip.Node.IsValid())
                {
                    UE_LOG(LogTemp, Display, TEXT("GIS_RESIDUE track=%s age=%.3f lifetime=%.3f"),
                           *Clip.Track.TrackId.ToString(), Clip.Age, Clip.Duration);
                    if (Clip.Track.Module == EGroveModule::Ground && Clip.Started &&
                        ((Clip.Track.Motion == EGroveMotion::StemHeat && Clip.Residual) ||
                         (Clip.Track.Motion == EGroveMotion::Runoff && Clip.Runoff && Clip.Runoff->HasFloor)))
                        ++GroundMarks;
                }
        TestTrue(TEXT("Fire gone, scorch is primitive data and only valid ground projections may remain"),
                 !Tree->Tags.HasTag(Burning) && Tree->Visuals && Tree->Visuals->Active() &&
                 GroundMarks <= 2 && Tree->Visuals->Count() == GroundMarks && Marks(0) == BaseMark);
        // Isolate the persistent tree data from any independent wet soil and root decals.
        auto *StemSwitch = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.StemHeat"));
        auto *Spray = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.WaterSpray"));
        if (!TestTrue(TEXT("Ground track switches present"), StemSwitch && Spray))
            return false;
        const int32 OldHeat = StemSwitch->GetInt(), OldSpray = Spray->GetInt();
        ON_SCOPE_EXIT
        {
            StemSwitch->Set(OldHeat, ECVF_SetByCode);
            Spray->Set(OldSpray, ECVF_SetByCode);
        };
        StemSwitch->Set(0, ECVF_SetByCode);
        Spray->Set(0, ECVF_SetByCode);
        Light(.98f);
        Step(20);
        TestTrue(TEXT("A high re-ignition preserves low damage"), Marks(3) > .1f && Marks(0) == BaseMark);
        Tree->Interact(Water, 30);
        Step(92);
        TestTrue(TEXT("Without projected marks the residue needs no carriers"),
                 Tree->Visuals && Tree->Visuals->Count() == 0 && Marks(0) == BaseMark);
        Step(308);
        TestTrue(TEXT("Residue fades gradually"), Marks(0) > 0 && Marks(0) < BaseMark);
        Step(100);
        TestTrue(TEXT("No idle update after residue expires"), Marks(0) == 0 && Marks(3) == 0 &&
                 (!Tree->Visuals || !Tree->Visuals->Active()));
        Light(.03f);
        Step(16);
        Tree->ResetInteraction();
        TestTrue(TEXT("Reset cleans the scorched trunk"), Marks(0) == 0);
        Light(.03f);
        Step(12);
        Pine->SetCustomPrimitiveDataFloat(Slot, .731f);
        Step(7);
        Tree->ResetInteraction();
        TestEqual(TEXT("Protect external control of scorch data"), Marks(0), .731f);
        Pine->SetCustomPrimitiveDataVector4f(Slot, FVector4f(0, 0, 0, 0));
        Light(.03f);
        Step(12);
        Tree->Interact(Water, 30);
        Pine->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube")));
        Step(2);
        TestTrue(TEXT("Replacing a quenched mesh removes previous damage"), Marks(0) == 0);
        Tree->ResetInteraction();
        UE_LOG(LogTemp, Display, TEXT("GIS_SCORCH base=%.3f growth, quench, return, fade, takeover and rebind"), BaseMark);
    }
    for (const auto &Pair : Stage.Bus->VisualCounts)
        TestEqual(TEXT("No residual fuel carriers"), Pair.Value, 0);
    UE_LOG(LogTemp, Display, TEXT("GIS_FUEL wood, staves, UV override and reset checked render=%d"), int(!GUsingNullRHI));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveCompare, "GroveInteraction.Compare",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FGroveCompare::RunTest(const FString &)
{
    using namespace GroveReview;
    FStage Stage;
    if (!Stage.InitSynchronous(*this))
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
    int32 PeakShared = 0, PeakPages = 0, PeakCoats = 0;
    int64 StartInstances = 0, StartClocks = 0;
    int32 Trial = -1, RestoreBatch = 0, RestoreQuality = 0, RestoreClock = 0;
    int32 ExpectedSharing = -1;
    bool ExpectedClock = false;
    bool CompareClock = false;
    double Start = 0, Trigger = 0, Memory = 0;
    int32 LastGroup = 35;
    TArray<double> Game, Render, Gpu;
    uint64 Last = 0;
    FString Csv;
    FString DetailLog = TEXT("quality,objects,scenario,screen_reduced,budget_drops,resting_updates_skipped,surface_writes,shared_peak,pages_peak,coats_peak,instance_writes,clock_writes,timed_instance_writes,timed_clock_writes\n");
    bool Tick(FAutomationTestBase &Test)
    {
        if (Last == GFrameCounter)
            return false;
        Last = GFrameCounter;
        if (Group < 0)
        {
            if (!Test.TestTrue(TEXT("Perf world"), Init(true)))
                return true;
            Group = 0;
            FParse::Value(FCommandLine::Get(), TEXT("GroveMeasureStart="), Group);
            Group = FMath::Clamp(Group, 0, 35);
            FParse::Value(FCommandLine::Get(), TEXT("GroveMeasureEnd="), LastGroup);
            LastGroup = FMath::Clamp(LastGroup, Group, 35);
            RestoreQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"))->GetInt();
            CompareClock = FParse::Param(FCommandLine::Get(), TEXT("GrovePairClock"));
            if (CompareClock || FParse::Param(FCommandLine::Get(), TEXT("GrovePairFrost")))
            {
                RestoreBatch = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceFrost"))->GetInt();
                RestoreClock = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.FrostClock"))->GetInt();
                Trial = 0;
                Group = 32;
                LastGroup = 35;
            }
            Csv = TEXT("quality,objects,scenario,active,seconds,frames,game_ms,p95_game_ms,render_ms,p95_render_ms,gpu_"
                       "ms,p95_gpu_ms,particle_peak,node_peak,texture_MiB,discarded,after\n");
            if (Trial >= 0)
                Csv = (CompareClock ? TEXT("round,clock,") : TEXT("round,batch,")) + Csv;
        }
        const int Scenario = (Group / 3) % 4;
        if (!Frame)
        {
            if (Trial >= 0)
            {
                constexpr int32 Order[] = {0,1,1,0,1,0,0,1};
                const int32 Mode = Order[Trial];
                if (FParse::Param(FCommandLine::Get(), TEXT("GroveCollectBetween")) &&
                    W->WorldType == EWorldType::Game && Items.IsEmpty())
                    CollectGarbage(RF_NoFlags, true);
                IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceFrost"))->Set(CompareClock ? 1 : Mode, ECVF_SetByConsole);
                IConsoleManager::Get().FindConsoleVariable(TEXT("gis.FrostClock"))->Set(CompareClock ? Mode : 1, ECVF_SetByConsole);
                ExpectedSharing = CompareClock || Mode ? 1000 : 0;
                ExpectedClock = ExpectedSharing && (!CompareClock || Mode);
                Csv += FString::Printf(TEXT("%d,%d,"), Trial + 1, Mode);
            }
            for (const auto &Material : PreparedFrost)
            {
                if (!Test.TestTrue(TEXT("Prewarmed material remains resident and ready"),
                                   Material.IsValid() && Material->IsComplete() && !Material->IsCompiling()))
                    UE_LOG(LogTemp, Warning, TEXT("GIS_COLD group=%d trial=%d asset=%s"), Group, Trial + 1,
                           *GetNameSafe(Material.Get()));
            }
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
            PeakShared = PeakPages = PeakCoats = 0;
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
        // Keep the original lifetime totals and also isolate the 30 s sampling
        // window. A long-lived ice layer can finish growing entirely in warmup.
        if (Game.IsEmpty())
        {
            StartInstances = StartClocks = 0;
            for (const auto *O : Items)
                if (const auto *Player = O->Visuals.Get())
                {
                    StartInstances += Player->InstanceWrites;
                    StartClocks += Player->ClockWrites;
                }
        }
        Game.Add(FPlatformTime::ToMilliseconds(GGameThreadTime));
        Render.Add(FPlatformTime::ToMilliseconds(GRenderThreadTime));
        Gpu.Add(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
        if (Frame % 12 == 0 || Frame == 2)
        {
            int Total = 0, Parts = 0, Lost = 0, Sharing = 0, Coats = 0;
            for (auto *O : Items)
                if (auto *Player = O->Visuals.Get())
                {
                    Total += Player->Count();
                    Sharing += Player->SharedFrostMesh() ? 1 : 0;
                    Coats += (Player->Surface || Player->SharedFrostMesh()) ? 1 : 0;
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
            const int32 Pages = Bus->FrostRenderer ? Bus->FrostRenderer->Count() : 0;
            Nodes = FMath::Max(Nodes, Total - Sharing + Pages);
            PeakShared = FMath::Max(PeakShared, Sharing);
            PeakPages = FMath::Max(PeakPages, Pages);
            PeakCoats = FMath::Max(PeakCoats, Coats - Sharing + Pages);
            Drops = FMath::Max(Drops, Lost);
            FTextureMemoryStats Mem;
            RHIGetTextureMemoryStats(Mem);
            Memory = FMath::Max(Memory, double(Mem.StreamingMemorySize + Mem.NonStreamingMemorySize) / (1024. * 1024.));
        }
        if (Age < 30)
            return false;
        // Keep per-reason counters outside the timing window. Performance.csv retains the previous schema.
        int64 Reduced = 0, BudgetDrops = 0, Resting = 0, Writes = 0, Instances = 0, Clocks = 0;
        for (auto *O : Items)
            if (const auto *Player = O->Visuals.Get())
            {
                Reduced += Player->DetailReduced;
                BudgetDrops += Player->Dropped;
                Resting += Player->RestingUpdatesSkipped;
                Writes += Player->SurfaceWrites;
                Instances += Player->InstanceWrites;
                Clocks += Player->ClockWrites;
            }
        Test.TestTrue(TEXT("Write counters are monotonic"), Instances >= StartInstances && Clocks >= StartClocks);
        DetailLog += FString::Printf(TEXT("%d,%d,%d,%lld,%lld,%lld,%lld,%d,%d,%d,%lld,%lld,%lld,%lld\n"),
                                     Quality, Count, Scenario, Reduced, BudgetDrops, Resting, Writes, PeakShared,
                                     PeakPages, PeakCoats, Instances, Clocks, Instances - StartInstances, Clocks - StartClocks);
        FFileHelper::SaveStringToFile(DetailLog, *(Out / TEXT("Detail.csv")),
                                      FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        for (auto *O : Items)
            O->GetOwner()->Destroy();
        Items.Reset();
        All.SetNum(5);
        int After = 0;
        for (auto &P : Bus->VisualCounts)
            After += FMath::Abs(P.Value);
        Test.TestEqual(TEXT("Budget released"), After, 0);
        Test.TestTrue(TEXT("No ice draw survives the last subject"),
                      !Bus->FrostRenderer || Bus->FrostRenderer->Count() == 0);
        if (Trial >= 0)
        {
            const bool Enabled = IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceFrost"))->GetInt() != 0;
            Test.TestEqual(TEXT("Requested sharing switch applied"), Enabled, ExpectedSharing != 0);
            Test.TestEqual(TEXT("Every active subject used the requested rendering path"), PeakShared, ExpectedSharing);
            Test.TestEqual(TEXT("Whole round used the selected surface path"), Writes == 0, ExpectedSharing != 0);
            Test.TestEqual(TEXT("Instance updates reflect the requested path"), Instances > 0, ExpectedSharing != 0);
            Test.TestEqual(TEXT("Clock updates reflect the requested path"), Clocks > 0, ExpectedClock);
            UE_LOG(LogTemp, Display, TEXT("GIS_ROUTE scenario=%d round=%d requested=%d shared=%d pages=%d surface=%lld instance=%lld clock=%lld"),
                   Scenario, Trial + 1, ExpectedSharing, PeakShared, PeakPages, Writes, Instances, Clocks);
        }
        Csv += FString::Printf(TEXT("%d,%d,%d,%d,%.3f,%d"), Quality, Count, Scenario, Running, Age, Game.Num());
        for (auto *Stats : {&Game, &Render, &Gpu})
        {
            Stats->Sort();
            Csv += FString::Printf(TEXT(",%.4f,%.4f"), (*Stats)[Stats->Num() / 2],
                                   (*Stats)[FMath::FloorToInt(.95 * Stats->Num())]);
        }
        Csv += FString::Printf(TEXT(",%d,%d,%.1f,%d,%d\n"), Particles, Nodes, Memory, Drops, After);
        FFileHelper::SaveStringToFile(Csv, *(Out / (Trial >= 0 ? TEXT("Pair.csv") : TEXT("Performance.csv"))),
                                      FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        Frame = 0;
        if (Trial >= 0 && ++Trial < 8)
            return false;
        if (Trial >= 0)
        {
            Trial = 0;
            Group += 3;
        }
        else
            ++Group;
        if (Group > LastGroup)
        {
            if (Trial >= 0)
            {
                IConsoleManager::Get().FindConsoleVariable(TEXT("gis.InstanceFrost"))->Set(RestoreBatch, ECVF_SetByConsole);
                IConsoleManager::Get().FindConsoleVariable(TEXT("gis.FrostClock"))->Set(RestoreClock, ECVF_SetByConsole);
            }
            IConsoleManager::Get().FindConsoleVariable(TEXT("gis.VisualQuality"))->Set(RestoreQuality, ECVF_SetByConsole);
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
