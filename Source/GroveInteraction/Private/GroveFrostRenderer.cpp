#include "GroveFrostRenderer.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "MaterialDomain.h"
#include "UObject/Package.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "RHIGlobals.h"

namespace
{
TAutoConsoleVariable<int32> UseFrostTime(TEXT("gis.FrostClock"), 1,
    TEXT("Drive linear frost growth and melt with a shared simulation clock. Zero writes each instance directly."));
const FName ShaderClock(TEXT("GroveFrostTime"));
}

int32 FGroveFrostSlot::Index() const
{
    auto *Node = Mesh.Get();
    return Node && Id.IsValid() && Node->IsRegistered() && Node->IsValidId(Id) ?
        Node->GetInstanceIndexForId(Id) : INDEX_NONE;
}

void FGroveFrostSlot::Release()
{
    auto *Node = Mesh.Get();
    if (Node && Id.IsValid() && Node->IsValidId(Id))
    {
        Node->RemoveInstanceById(Id);
        if (!Node->GetInstanceCount() && Registry.IsValid())
            Registry->Retire(Key, Node);
    }
    Mesh.Reset();
    Registry.Reset();
    Page.Reset();
    Id = FPrimitiveInstanceId{};
    HasData = false;
}

bool FGroveFrostSlot::Write(float (&Data)[Width], double Now, int32 &ClockWrites)
{
    auto *Node = Mesh.Get();
    if (!Node || !Id.IsValid() || !Page)
        return false;
    // One scalar per active page. Epochs are short so sub-frame precision
    // survives hours of play. The material never reads a separate wall clock.
    float &Rate = Data[Coverage+1];
    if (Rate != 0)
    {
        if (!Page->Timed || UseFrostTime.GetValueOnGameThread() <= 0 || FMath::Abs(Rate) > 8.f)
            Rate = 0;
        else if (Page->Advanced != Now)
        {
            if (auto *Material = Page->Material.Get())
            {
                // All instances in this page share the same epoch, including
                // late joiners. A page with only stationary coats does no work.
                Page->Phase = float(FMath::Fmod(Now, Interval));
                Material->SetScalarParameterValue(ShaderClock, Page->Phase);
                ++ClockWrites;
                Page->Advanced = Now;
            }
            else
                Rate = 0;
        }
        if (Rate != 0)
            Data[Coverage+2] = Page->Phase;
    }
    if (HasData && Rate == Last[Coverage+1] && !FMemory::Memcmp(Last, Data, sizeof(float)*Coverage))
    {
        if (Rate == 0)
        {
            if (Data[Coverage] == Last[Coverage])
                return false;
            Node->SetCustomDataValueById(Id, Coverage, Data[Coverage]);
            Last[Coverage] = Data[Coverage];
            return true;
        }
        const double Elapsed = Now - At;
        const double Predicted = Last[Coverage] + Rate*Elapsed;
        // A custom clock, a repeated hit, a changed age or an off-cycle update
        // can violate the linear prediction. Re-anchor on that very frame.
        if (Elapsed >= 0. && Elapsed < Interval*.5 && FMath::Abs(Predicted - Data[Coverage]) <= .000045)
            return false;
    }
    Node->SetCustomDataById(Id, MakeArrayView(Data));
    FMemory::Memcpy(Last, Data, sizeof(Last));
    At = Now;
    HasData = true;
    return true;
}

bool UGroveFrostRenderer::Bind(TSharedPtr<FGroveFrostSlot> &Slot, UStaticMeshComponent &Target,
                               UMaterialInterface *Material, UTexture2D *Pattern)
{
    constexpr double Span = 2048.;
    const FTransform &Pose = Target.GetComponentTransform();
    const FVector P = Pose.GetLocation();
    // Small, centred pages keep the per-instance float translations precise. A
    // rebased or moving subject will naturally cross into a new page if necessary.
    auto Tile = [=](double X) { return FMath::RoundToInt32(FMath::Clamp(X / Span, -1.e9, 1.e9)); };
    const FIntVector Cell(Tile(P.X), Tile(P.Y), Tile(P.Z));
    FGroveFrostKey Key{FObjectKey(Target.GetStaticMesh().Get()), FObjectKey(Material), FObjectKey(Pattern), Cell};
    if (Slot)
    {
        if (Slot->Key == Key && Slot->Registry == this && Slot->Index() != INDEX_NONE)
        {
            if (!Slot->Transform.Equals(Pose))
            {
                Slot->Mesh->UpdateInstanceTransformById(Slot->Id, Pose, true, true);
                Slot->Transform = Pose;
            }
            return true;
        }
        Slot->Release();
        Slot.Reset();
    }
    auto Page = Groups.FindRef(Key);
    auto *Node = Page ? Page->Mesh.Get() : nullptr;
    FPrimitiveInstanceId Id;
    if (!Node)
    {
        auto *BaseMaterial = IsValid(Material) ? Material->GetMaterial() : nullptr;
        if (!BaseMaterial || BaseMaterial->MaterialDomain != MD_Surface ||
            Material->GetBlendMode() != BLEND_Translucent ||
            !BaseMaterial->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes))
            return false;
        // A cold editor may still be compiling the instancing permutation. Do
        // not replace a working surface with a pending proxy or stall the game.
        auto *World = Target.GetWorld();
        if (!World || !Material->IsComplete() || Material->IsCompiling() || BaseMaterial->IsCompilingOrHadCompileError(
                GetFeatureLevelShaderPlatform_Checked(World->GetFeatureLevel())))
            return false;
        Node = NewObject<UInstancedStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
        Node->bDisallowNanite = true;
        Node->SetCanEverAffectNavigation(false);
        Node->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Node->SetGenerateOverlapEvents(false);
        Node->SetCastShadow(false);
        Node->SetMobility(EComponentMobility::Movable);
        Node->SetWorldLocation(FVector(Cell) * Span);
        Node->SetRemoveSwap();
        Node->SetNumCustomDataFloats(FGroveFrostSlot::Width);
        if (!Node->SetStaticMesh(Target.GetStaticMesh()))
            return false;
        auto *MID = UMaterialInstanceDynamic::Create(Material, Node);
        if (!MID)
            return false;
        if (Pattern)
            MID->SetTextureParameterValue(TEXT("FrostMap"), Pattern);
        // Bind only for fully eligible meshes. All sections may share the same
        // material, although they can still result in separate draw commands.
        for (int32 I = 0; I < Node->GetNumMaterials(); ++I)
            Node->SetMaterial(I, MID);
        // Never register an empty render proxy. Add the first instance before
        // registration and keep only IDs valid after the scene has seen it.
        Id = Node->AddInstanceById(Pose, true);
        if (!Id.IsValid())
            return false;
        Node->RegisterComponentWithWorld(World);
        if (!Node->IsRegistered() || !Node->IsValidId(Id))
        {
            Node->DestroyComponent();
            return false;
        }
        Owned.Add(Node);
        Page = MakeShared<FGroveFrostPage>();
        Page->Mesh = Node;
        Page->Material = MID;
        float Time = 0;
        Page->Timed = MID->GetScalarParameterValue(FMaterialParameterInfo(ShaderClock), Time);
        Groups.Add(Key, Page);
    }
    else if (Node->IsRegistered())
        Id = Node->AddInstanceById(Pose, true);
    else
        return false;
    if (!Id.IsValid())
    {
        if (!Node->GetInstanceCount())
            Retire(Key, Node);
        return false;
    }
    Slot = MakeShared<FGroveFrostSlot>();
    Slot->Id = Id;
    Slot->Page = Page;
    Slot->Mesh = Node;
    Slot->Registry = this;
    Slot->Key = Key;
    Slot->Transform = Pose;
    return true;
}

void UGroveFrostRenderer::Retire(const FGroveFrostKey &Key, UInstancedStaticMeshComponent *Component)
{
    if (const auto *Page = Groups.Find(Key); Page && (*Page)->Mesh.Get() == Component)
        Groups.Remove(Key);
    Owned.RemoveSingleSwap(Component, EAllowShrinking::No);
    if (IsValid(Component))
        Component->DestroyComponent();
}

void UGroveFrostRenderer::Clear()
{
    Groups.Empty();
    for (auto &Node : Owned)
        if (IsValid(Node))
            Node->DestroyComponent();
    Owned.Empty();
}
