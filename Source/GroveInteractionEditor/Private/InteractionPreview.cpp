#include "InteractionPreview.h"
#include "Interaction/InteractionGeometry.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/World.h"
#include "Editor.h"
#include "BlueprintEditor.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "PrimitiveDrawingUtils.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/ObjectSaveContext.h"

namespace GrovePluginEditor
{
TArray<TWeakPtr<FPreview>> FPreview::Sessions;
static FDelegateHandle MeshHook, CompileHook, MapHook, PlayHook, SaveHook, UndoHook, CleanupHook;
static void StopAll()
{
    for (auto &Entry : FPreview::Sessions)
        if (auto Preview = Entry.Pin())
            Preview->Stop();
}
void FPreview::Install()
{
    MeshHook =
        FCoreUObjectDelegates::OnPreObjectPropertyChanged.AddLambda([](UObject *Object, const FEditPropertyChain &) {
            if (Object && Object->IsA<UStaticMeshComponent>())
                StopAll();
        });
    CompileHook = GEditor->OnBlueprintPreCompile().AddLambda([](UBlueprint *) { StopAll(); });
    MapHook = FEditorDelegates::MapChange.AddLambda([](uint32) { StopAll(); });
    PlayHook = FEditorDelegates::PreBeginPIE.AddLambda([](bool) { StopAll(); });
    SaveHook =
        FEditorDelegates::PreSaveWorldWithContext.AddLambda([](UWorld *, FObjectPreSaveContext) { StopAll(); });
    UndoHook = FEditorDelegates::PostUndoRedo.AddStatic(&StopAll);
    CleanupHook = FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld *W, bool, bool) {
        for (auto &Entry : Sessions)
            if (auto P = Entry.Pin(); P && P->Actor.IsValid() && P->Actor->GetWorld() == W)
                P->Stop();
    });
}
void FPreview::Shutdown()
{
    StopAll();
    Sessions.Empty();
    if (GEditor)
        GEditor->OnBlueprintPreCompile().Remove(CompileHook);
    FCoreUObjectDelegates::OnPreObjectPropertyChanged.Remove(MeshHook);
    FEditorDelegates::MapChange.Remove(MapHook);
    FEditorDelegates::PreBeginPIE.Remove(PlayHook);
    FEditorDelegates::PreSaveWorldWithContext.Remove(SaveHook);
    FEditorDelegates::PostUndoRedo.Remove(UndoHook);
    FWorldDelegates::OnWorldCleanup.Remove(CleanupHook);
}
FPreview::FPreview(UInteractionComponent *C)
    : Source(C),
      View(NewObject<UInteractionDefinition>(GetTransientPackage(), NAME_None, RF_Transient | RF_Transactional))
{
    Refresh();
}
void FPreview::Refresh()
{
    if (auto *C = Source.Get())
    {
        C->CopyTo(View.Get());
        for (auto &Item : View->Behaviors)
            if (Item)
                Item->SetFlags(RF_Transactional | RF_Transient);
    }
}
FPreview::~FPreview()
{
    Stop();
}

AActor *FPreview::Resolve() const
{
    auto *C = Source.Get();
    if (!C || !GEditor || GEditor->PlayWorld)
        return nullptr;
    if (!C->IsTemplate())
    {
        auto *Owner = C->GetOwner();
        return IsValid(Owner) && Owner->GetWorld() && Owner->GetWorld()->WorldType == EWorldType::Editor ? Owner
                                                                                                         : nullptr;
    }
    auto *Class = C->GetTypedOuter<UBlueprintGeneratedClass>();
    UBlueprint *BP = Class ? Cast<UBlueprint>(Class->ClassGeneratedBy) : nullptr;
    if (!BP)
        return nullptr;
    auto *Tools = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
    auto *Editor = Tools ? Tools->FindEditorForAsset(BP, false) : nullptr;
    if (Editor && Editor->GetEditorName() == FName("BlueprintEditor"))
        return static_cast<FBlueprintEditor *>(Editor)->GetPreviewActor();
    return BP->SimpleConstructionScript ? BP->SimpleConstructionScript->GetComponentEditorActorInstance() : nullptr;
}
TSharedPtr<FPreview> FPreview::For(const UInteractionComponent *Component)
{
    for (int32 I = Sessions.Num() - 1; I >= 0; --I)
        if (auto P = Sessions[I].Pin())
        {
            if (P->Source.Get() == Component)
                return P;
            if (Component && P->Source.IsValid() && P->Source->IsTemplate() && Component->GetOwner() &&
                Component->GetOwner() == P->Resolve() &&
                (Component->GetArchetype() == P->Source.Get() ||
                 Component->GetArchetype()->GetFName() == P->Source->GetFName()))
                return P;
        }
    return {};
}
UInteractionBehavior *FPreview::Find(FName Id) const
{
    for (auto &B : View->Behaviors)
        if (B && B->BehaviorId == Id)
            return B;
    return nullptr;
}
FVector FPreview::Input(AActor *Owner) const
{
    switch (Direction)
    {
    case 1:
        return FVector::ForwardVector;
    case 2:
        return -FVector::ForwardVector;
    case 3:
        return FVector::RightVector;
    case 4:
        return -FVector::RightVector;
    default:
        return Owner->GetActorForwardVector();
    }
}
void FPreview::EnsureTicker()
{
    if (!Clock.IsValid())
        Clock = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(this, &FPreview::Tick));
}
void FPreview::Stop()
{
    if(PreviewPlayer.IsValid())PreviewPlayer->Clear();
    PreviewPlayer.Reset();VisualIds.Reset();Elapsed=0;
    FTSTicker::GetCoreTicker().RemoveTicker(Clock);
    Clock.Reset();
    if (Flame.IsValid())
        Flame->DestroyComponent();
    Flame.Reset();
    for (auto &Copy : Copies)
        if (Copy.IsValid())
            Copy->DestroyComponent();
    Copies.Reset();
    Relative.Reset();
    if (Hidden && Actor.IsValid())
        Actor->SetIsTemporarilyHiddenInEditor(false);
    Actor.Reset();
    Hidden = Playing = false;
    Fraction = 0;
    FallId = BurnId = NAME_None;
    Message.Reset();
    if (GEditor && !IsEngineExitRequested())
        GEditor->RedrawAllViewports(false);
}
void FPreview::PreviewOne(FName Id)
{
 PreviewPlan({Id});
}
void FPreview::PreviewPlan(TArray<FName> Plan)
{
 Stop();
 auto* Owner=Resolve();
 if(!Owner||!Source.IsValid()||Plan.IsEmpty())return;
 auto Geometry=FInteractionGeometry::Resolve(Owner,Source->MeshComponent);
 auto* Target=Geometry.Mesh.Get();
 if(!Target||!Geometry.Error.IsEmpty()){Message=Geometry.Error;return;}
 VisualIds=MoveTemp(Plan);
 Span=.1f;
 for(auto Id:VisualIds)if(auto* B=Find(Id)){
 if(auto* Fall=Cast<UCollapseBehavior>(B)){
 auto G=FInteractionGeometry::Resolve(Owner,Source->MeshComponent,Fall);
 if(!G.Problem().IsEmpty()){Message=G.Problem();VisualIds.Reset();return;}
 FallId=Id;
 }
 B->LoadedStyle=GroveLook::Profile(B);
 if(!B->LoadedStyle){
 Message=Id.ToString()+TEXT(" 未指定表现或已静音。旧版请使用原有入口或先升级。");
 VisualIds.Reset();return;
 }
 Span=FMath::Max(Span,B->Seconds()>0?B->Seconds()+.91f:1.75f);
 if(auto* Blast=Cast<UExplodeBehavior>(B);Blast&&Blast->UseFracture&&Source->Fracture)
 Span=FMath::Max(Span,FMath::Clamp(Blast->FragmentLifetime,.25f,12.f));
 }
 TInlineComponentArray<UStaticMeshComponent*> Models(Owner);
 Models.Remove(Target);Models.Insert(Target,0);
 for(auto* M:Models){
 if(!M||!M->GetStaticMesh())continue;
 auto* Copy=NewObject<UStaticMeshComponent>(GetTransientPackage(),NAME_None,RF_Transient);
 Copies.Emplace(Copy);Relative.Add(M->GetComponentTransform().GetRelativeTransform(Owner->GetActorTransform()));
 Copy->SetMobility(EComponentMobility::Movable);
 Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
 Copy->SetGenerateOverlapEvents(false);
 Copy->SetCanEverAffectNavigation(false);
 Copy->SetStaticMesh(M->GetStaticMesh());
 for(int i=0;i<M->GetNumMaterials();++i)Copy->SetMaterial(i,M->GetMaterial(i));
 Copy->SetOverlayMaterial(M->GetOverlayMaterial());
 TArray<TObjectPtr<UMaterialInterface>> Overlays;
 M->GetMaterialSlotsOverlayMaterial(Overlays);
 Copy->ApplyMaterialSlotsOverlayMaterial(Overlays);
 Copy->SetWorldTransform(M->GetComponentTransform());
 Copy->RegisterComponentWithWorld(Owner->GetWorld());
 }
 Actor=Owner;Hidden=!Owner->IsTemporarilyHiddenInEditor();
 if(Hidden)Owner->SetIsTemporarilyHiddenInEditor(true);
 PreviewPlayer.Reset(NewObject<UInteractionPresentationPlayer>(GetTransientPackage(),NAME_None,RF_Transient));
 Playing=true;Sample(0,true);EnsureTicker();
}
void FPreview::Sample(float Time,bool Reset)
{
 if(!PreviewPlayer.IsValid()||Copies.IsEmpty()||!Actor.IsValid()||!Source.IsValid())return;
 auto* Target=Copies[0].Get();
 auto* Player=PreviewPlayer.Get();
 if(Time<Elapsed||Reset){
 Elapsed=0;Player->Bind(Actor.Get(),Source->MeshComponent,true,Target);
 Player->PreviewFracture=Source->Fracture;
 Player->Audible=Sound&&Playing;
 for(auto& Copy:Copies)Copy->SetVisibility(true);
 for(int i=0;i<Copies.Num();++i)Copies[i]->SetWorldTransform(Relative[i]*Actor->GetActorTransform());
 FInteractionEvent E;E.Direction=Input(Actor.Get());E.Strength=Power;
 E.Start=Actor->GetActorLocation();E.Hit=Target->Bounds.Origin+ContactOffset;
 E.HasContact=!ContactOffset.IsZero();E.Normal=FVector::UpVector;
 for(auto Id:VisualIds)if(auto* B=Find(Id)){
 if(auto* F=Cast<UCollapseBehavior>(B)){
 auto G=FInteractionGeometry::Resolve(Actor.Get(),Source->MeshComponent,F);
 E.Start=G.Start(*F);E.Hit=G.Hit(*F,F->ResolveDirection(G.Initial,E.Direction));
 }
 if(auto* Hit=Cast<UImpactBehavior>(B);Hit&&Hit->Segment)E.Hit=E.Start+E.Direction*420;
 FGameplayTagContainer Tags=Simulated;
 if(auto* X=Cast<UExtinguishBehavior>(B))Tags.AppendTags(X->Clear);
 B->Cause=E;
 Player->Play(B,E,Tags,{});
 if(B->IsA<UBreakBehavior>()||B->IsA<UExplodeBehavior>()||B->IsA<URegenerateBehavior>())
 for(auto& Copy:Copies)Copy->SetVisibility(false);
 }
 }
 const float Dt=Time-Elapsed;
 Player->Advance(Dt);
 if(Reset&&Time>0)for(auto& Clip:Player->Clips)
 if(auto* FX=Cast<UNiagaraComponent>(Clip.Node.Get())){
 FX->SetAgeUpdateMode(ENiagaraAgeUpdateMode::TickDeltaTime);
 FX->ResetSystem();
 FX->AdvanceSimulation(FMath::Clamp(FMath::RoundToInt(Clip.Age*30),1,90),1.f/30);
 FX->SetPaused(true);
 }
 for(auto Id:VisualIds)if(auto* B=Find(Id)){
 if(auto* Zone=Cast<UAreaEffectBehavior>(B);Zone&&Zone->Period>0&&Time<Zone->Seconds()&&
 FMath::FloorToInt(Time/Zone->Period)>FMath::FloorToInt(Elapsed/Zone->Period))Player->Pulse(B);
 if(B->Seconds()>0&&Elapsed<B->Seconds()&&Time>=B->Seconds()){
 Player->End(B,false);
 if(B->IsA<URegenerateBehavior>())for(auto& Copy:Copies)Copy->SetVisibility(true);
 }
 if(B->IsA<UPushBehavior>())Target->SetWorldLocation((Relative[0]*Actor->GetActorTransform()).GetLocation()+Input(Actor.Get())*120*FMath::Min(1.f,Time*3));
 }
 Elapsed=Time;Fraction=Time/Span;Changed();
}

void FPreview::Play(FName Id)
{
    if(auto* B=Find(Id); B&&B->Presentation!=EGrovePresentation::Legacy){
      if(!BurnId.IsNone())PreviewPlan({BurnId,Id});else PreviewOne(Id);
      return;
    }
    AActor *Owner = Resolve();
    if (!IsValid(Owner) || !Owner->GetRootComponent())
    {
        Message = TEXT("请先打开对应视口并设置根组件");
        return;
    }
    auto *Fall = Cast<UCollapseBehavior>(Find(Id));
    if (!Fall || !Source.IsValid())
        return;
    auto G = FInteractionGeometry::Resolve(Owner, Source->MeshComponent, Fall);
    if (auto Reason = G.Problem(); !Reason.IsEmpty())
    {
        Message = Reason;
        return;
    }
    if (Copies.IsEmpty())
    {
        TInlineComponentArray<UStaticMeshComponent *> Meshes(Owner);
        for (auto *Mesh : Meshes)
        {
            if (!Mesh->GetStaticMesh() || !Mesh->IsVisible())
                continue;
            // No duplicate Actor, construction script, collision, gameplay callbacks or persistent attachment.
            auto *Copy = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
            Copies.Emplace(Copy);
            Relative.Add(Mesh->GetComponentTransform().GetRelativeTransform(Owner->GetActorTransform()));
            Copy->SetMobility(EComponentMobility::Movable);
            Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Copy->SetCanEverAffectNavigation(false);
            Copy->SetStaticMesh(Mesh->GetStaticMesh());
            for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
                Copy->SetMaterial(Slot, Mesh->GetMaterial(Slot));
            Copy->SetWorldTransform(Mesh->GetComponentTransform());
            Copy->RegisterComponentWithWorld(Owner->GetWorld());
        }
        if (!Copies.Num())
        {
            Message = TEXT("姿态预览需要可见的静态网格");
            return;
        }
        Actor = Owner;
        Hidden = !Owner->IsTemporarilyHiddenInEditor();
        if (Hidden)
            Owner->SetIsTemporarilyHiddenInEditor(true);
    }
    if (FallId != Id || Fraction >= 1)
        Fraction = 0;
    FallId = Id;
    Playing = true;
    Message.Reset();
    EnsureTicker();
    Changed();
}
void FPreview::Scrub(float Value)
{
    if(PreviewPlayer.IsValid()){Playing=false;Sample(FMath::Clamp(Value,0.f,1.f)*Span,true);return;}
    if (Copies.IsEmpty())
        for (auto &B : View->Behaviors)
            if (Cast<UCollapseBehavior>(B))
            {
                Play(B->BehaviorId);
                break;
            }
    if (!Copies.Num())
        return;
    Playing = false;
    Fraction = FMath::Clamp(Value, 0.f, 1.f);
    Changed();
}
void FPreview::Burn(FName Id)
{
    if(auto* Fire=Cast<UBurnBehavior>(Find(Id));Fire && Fire->Presentation!=EGrovePresentation::Legacy && !Fire->BurnFX){PreviewOne(Id);BurnId=Id;return;}
    auto *B = Cast<UBurnBehavior>(Find(Id));
    auto *Owner = Resolve();
    if (!B || !Owner)
    {
        Message = TEXT("请先打开对应视口");
        return;
    }
    if (Flame.IsValid())
        Flame->DestroyComponent();
    Flame.Reset();
    if (!B->BurnFX)
    {
        Message = TEXT("未配置燃烧特效，黄色圆环标出传播范围");
        Ranges = true;
        Changed();
        return;
    }
    if (!Source.IsValid())
        return;
    auto G = FInteractionGeometry::Resolve(Owner, Source->MeshComponent, nullptr, B);
    if (!G.Error.IsEmpty() && (!Source->MeshComponent.IsNone() || G.Choices.Num()))
    {
        Message = G.Error;
        return;
    }
    Actor = Owner;
    BurnId = Id;
    Message.Reset();
    Flame.Reset(NewObject<UNiagaraComponent>(GetTransientPackage(), NAME_None, RF_Transient));
    Flame->SetAutoActivate(false);
    Flame->SetForceSolo(true);
    Flame->SetTickableWhenPaused(true);
    Flame->SetAsset(B->BurnFX);
    Flame->SetAutoDestroy(false);
    Flame->RegisterComponentWithWorld(Owner->GetWorld());
    Changed();
    Flame->Activate(true);
    Flame->AdvanceSimulation(12, 1.f / 30.f);
    EnsureTicker();
}
void FPreview::Changed()
{
    auto *Owner = Actor.Get();
    if (Source.IsValid() && Owner && Owner->GetRootComponent())
    {
        FTransform Base = Owner->GetActorTransform();
        if (auto *F = Cast<UCollapseBehavior>(Find(FallId)); F && !Copies.IsEmpty())
        {
            auto G = FInteractionGeometry::Resolve(Owner, Source->MeshComponent, F);
            if (!G.Problem().IsEmpty())
            {
                Stop();
                Message = G.Problem();
                return;
            }
            const FQuat To = G.SolveFall(*F, F->ResolveDirection(Base, Input(Owner))).Rotation;
            Base = FInteractionGeometry::Pose(Base, G.Pivot,
                                              FQuat::Slerp(Base.GetRotation(), To, F->Progress(PreviewPlayer.IsValid()?Elapsed/FMath::Max(.01f,F->Seconds()):Fraction)));
            for (int32 I = 0; I < Copies.Num(); ++I)
                if (Copies[I].IsValid())
                    Copies[I]->SetWorldTransform(Relative[I] * Base);
        }
        if (Flame.IsValid())
        {
            auto G = FInteractionGeometry::Resolve(Owner, Source->MeshComponent, nullptr,
                                                   Cast<UBurnBehavior>(Find(BurnId)));
            Flame->SetWorldLocation(Base.TransformPosition(G.Initial.InverseTransformPosition(G.Flame)));
            Flame->SetWorldScale3D(FVector(G.Scale));
        }
    }
    if (GEditor)
        GEditor->RedrawAllViewports(false);
}
bool FPreview::Tick(float Delta)
{
    if (!Source.IsValid() || !Actor.IsValid() || Resolve() != Actor.Get() || !Active())
    {
        Clock.Reset();
        Stop();
        return false;
    }
    if(PreviewPlayer.IsValid()){
        if(Playing){
        for(auto& Clip:PreviewPlayer->Clips)
            if(auto* FX=Cast<UNiagaraComponent>(Clip.Node.Get());FX&&FX->IsPaused())FX->SetPaused(false);
        Sample(FMath::Min(Span,Elapsed+Delta));
        if(Elapsed>=Span){if(Loop)Sample(0,true);else Playing=false;}
        }
        return true;
    }
    if (Playing)
        if (auto *F = Cast<UCollapseBehavior>(Find(FallId)))
        {
            Fraction = FMath::Min(1.f, Fraction + Delta / FMath::Max(.01f, F->Lifetime));
            Playing = Fraction < 1;
        }
    if (Flame.IsValid())
    {
        if (auto *B = Cast<UBurnBehavior>(Find(BurnId)); B && B->BurnFX != Flame->GetAsset())
            Burn(BurnId);
        else if (Flame->IsComplete())
            Flame->Activate(true);
    }
    if (Playing || Fraction >= 1 || Flame.IsValid())
        Changed();
    return true;
}
void FPreview::Draw(const UInteractionComponent *C, FPrimitiveDrawInterface *PDI)
{
    if (!C || !C->GetOwner() || C->HasBegunPlay())
        return;
    auto Preview = For(C);
    if (!Preview)
        return;
    auto *Owner = C->GetOwner();
    const auto Base = Owner->GetActorTransform();
    const FVector P = Base.GetLocation();
    auto Ring = [PDI](FVector At, float Radius, FLinearColor Color) {
        if (Radius > 0 && FMath::IsFinite(Radius))
            DrawCircle(PDI, At, FVector::ForwardVector, FVector::RightVector, Color, Radius, 64, SDPG_Foreground,
                       2.f);
    };
    if (!Preview->Source.IsValid())
        return;
    const auto Model = FInteractionGeometry::Resolve(Owner, Preview->Source->MeshComponent);
    const FVector Start = Model.Bottom;
    if (Preview->Arrows && Model.Mesh.IsValid())
    {
        PDI->DrawPoint(Start, FLinearColor::Yellow, 13, SDPG_Foreground);
        for (auto &B : Preview->View->Behaviors)
            if (auto *Fire = Cast<UBurnBehavior>(B))
            {
                auto G = FInteractionGeometry::Resolve(Owner, Preview->Source->MeshComponent, nullptr, Fire);
                PDI->DrawPoint(Preview->Flame.IsValid() ? Preview->Flame->GetComponentLocation() : G.Flame,
                               FLinearColor(1, .32f, .02f), 12, SDPG_Foreground);
            }
    }
    TArray<FVector> Tips;
    TMap<FVector, FVector> Origins;
    for (const auto &Item : Preview->View->Behaviors)
        if (auto *Fall = Cast<UCollapseBehavior>(Item))
        {
            const auto G = FInteractionGeometry::Resolve(Owner, Preview->Source->MeshComponent, Fall);
            if (!G.Error.IsEmpty())
                continue;
            const FVector Tip = G.Hit(*Fall, Fall->ResolveDirection(Base, Preview->Input(Owner)));
            if (Preview->Arrows)
                PDI->DrawPoint(G.Pivot, FLinearColor::White, 8, SDPG_Foreground);
            Tips.Add(Tip);
            Origins.Add(Tip, G.Start(*Fall));
            if (Preview->Arrows)
            {
                PDI->DrawLine(G.Start(*Fall), Tip, FLinearColor::Green, SDPG_Foreground, 3);
                const FVector Dir = (Tip - G.Start(*Fall)).GetSafeNormal();
                for (float Sign : {-1.f, 1.f})
                    PDI->DrawLine(Tip, Tip - Dir * 28 + FVector::CrossProduct(Dir, FVector::UpVector) * Sign * 14,
                                  FLinearColor::Green, SDPG_Foreground, 3);
            }
        }
    for (const auto &B : Preview->View->Behaviors)
    {
        if (!B)
            continue;
        if (Preview->Ranges)
        {
            if (auto *Blast = Cast<UExplodeBehavior>(B))
                Ring(P, Blast->Radius, FLinearColor::Red);
            if (auto *Fire = Cast<UBurnBehavior>(B))
                Ring(P, Fire->Radius > 0 ? Fire->Radius : (!Fire->BurnFX ? 35 : 0), FLinearColor::Yellow);
            if (B->IsA<UFreezeBehavior>())
                Ring(P, 65, FLinearColor(0, .7f, 1));
        }
        TArray<FVector> Centers;
        for (const auto &Rule : Preview->View->Rules)
            if (Rule.Actions.Contains(B->BehaviorId))
            {
                if (Rule.Trigger == GroveTags::Landed)
                    for (const auto &Tip : Tips)
                        Centers.AddUnique(Tip);
                else
                    Centers.AddUnique(P);
            }
        if (Centers.IsEmpty())
            Centers.Add(P);
        for (const FVector &Point : Centers)
        {
            if (auto *Area = Cast<UAreaEffectBehavior>(B); Area && Preview->Ranges)
                Ring(Point, Area->Radius, FLinearColor(1, .36f, .04f));
            if (auto *Hit = Cast<UImpactBehavior>(B); Hit && Preview->Impact)
            {
                const FLinearColor Color(.2f, .8f, 1);
                Ring(Point, Hit->Radius, Color);
                if (Hit->Segment && Tips.Contains(Point))
                {
                    const FVector LineStart = Origins.FindChecked(Point);
                    Ring(LineStart, Hit->Radius, Color);
                    const FVector Side =
                        FVector::CrossProduct((Point - LineStart).GetSafeNormal2D(), FVector::UpVector) * Hit->Radius;
                    for (float Sign : {-1.f, 1.f})
                        PDI->DrawLine(LineStart + Side * Sign, Point + Side * Sign, Color, SDPG_Foreground, 2);
                }
            }
        }
    }
}
} // namespace GrovePluginEditor
