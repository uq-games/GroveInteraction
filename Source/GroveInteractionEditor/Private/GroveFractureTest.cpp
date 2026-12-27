#if WITH_DEV_AUTOMATION_TESTS
#include "GroveFractureTools.h"
#include "GroveFractureRelief.h"
#include "Engine/StaticMesh.h"
#include "Engine/VolumeTexture.h"
#include "Interaction/Presentation.h"
#include "MeshDescriptionBuilder.h"
#include "StaticMeshAttributes.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveFractureTest, "GroveInteraction.Editor.Fracture",
                                EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FGroveFractureTest::RunTest(const FString &)
{
    {
        using GroveFractureBuild::FFractureRelief;
        UE::Geometry::FDynamicMesh3 Probe;
        for (const FVector P : {FVector(-46.825,44.341,-25.668), FVector(-42.083,35.704,-25.668),
             FVector(-41.971,35.763,-25.668), FVector(-46.600,44.460,-25.668),
             FVector(-41.746,35.883,-25.668 + 1.e-14), FVector(-37.788,55.680,-25.668)})
            Probe.AppendVertex(P);
        Probe.AppendTriangle(0, 1, 2);
        Probe.AppendTriangle(3, 4, 5);
        TestFalse(TEXT("Separated nearly coplanar slivers"), FFractureRelief::Folded(Probe));
        Probe.SetVertex(0, FVector(-1,-1,0));
        Probe.SetVertex(1, FVector(1,-1,0));
        Probe.SetVertex(2, FVector(0,1,0));
        Probe.SetVertex(3, FVector(-1,0,-1));
        Probe.SetVertex(4, FVector(1,0,-1));
        Probe.SetVertex(5, FVector(0,0,1));
        TestTrue(TEXT("Proper triangle crossings are rejected"), FFractureRelief::Folded(Probe));
        Probe.SetVertex(3, FVector(-1,0,0));
        Probe.SetVertex(4, FVector(1,0,0));
        Probe.SetVertex(5, FVector(0,-2,0));
        TestTrue(TEXT("Coplanar overlaps are rejected"), FFractureRelief::Folded(Probe));
    }
    UStaticMesh *Source = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube"));
    UStaticMesh *Open = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane"));
    if (!TestTrue(TEXT("Engine fixtures loaded"), Source && Open))
        return false;
    const bool Dirty = Source->GetOutermost()->IsDirty();
    const auto Bounds = Source->GetBoundingBox();
    const int32 Slots = Source->GetStaticMaterials().Num();
    FText Report;
    auto Bake = [&](int32 Count, int32 Seed = 137, int32 Relief = 0) {
        return UGroveFractureTools::Bake(Source, FString(), Count, Report, nullptr, Seed, Relief);
    };
    TestNull(TEXT("Below supported range"), Bake(1));
    TestNull(TEXT("Above supported range"), Bake(49));
    TestNull(TEXT("Negative relief rejected"), Bake(12, 137, -1));
    TestNull(TEXT("Excessive relief rejected"), Bake(12, 137, 101));
    TestNull(TEXT("Unbounded seam texture rejected"), UGroveFractureTools::Bake(Source, FString(), 2, Report, nullptr, 137, 0, 2048));
    {
        TStrongObjectPtr<UGroveFracturePattern> Legacy(
            UGroveFractureTools::Bake(Source, FString(), 4, Report, nullptr, 137, 0, 0));
        if (!TestTrue(TEXT("An optional distance volume"), Legacy.IsValid() && !Legacy->SeamField))
            return false;
        TestTrue(TEXT("Existing cuts can be upgraded without cutting again"),
                 UGroveFractureTools::AddSeams(Legacy.Get(), Report, 48) && Legacy->SeamGrid.X == 48);
        TestFalse(TEXT("Do not replace existing seams"), UGroveFractureTools::AddSeams(Legacy.Get(), Report, 48));
    }
    TestNull(TEXT("No output on open geometry"), UGroveFractureTools::Bake(Open, FString(), 8, Report));
    TestNull(TEXT("Never writes over an existing asset"),
             UGroveFractureTools::Bake(Source, Source->GetOutermost()->GetName(), 8, Report));
    TestNull(TEXT("No invalid package"), UGroveFractureTools::Bake(Source, TEXT("Not/A/Package"), 12, Report));
    {
        // Two disconnected closed shells and a surface-only fitting. Build them in memory.
        FMeshDescription Shape;
        FStaticMeshAttributes(Shape).Register();
        FMeshDescriptionBuilder Builder;
        Builder.SetMeshDescription(&Shape);
        Builder.SetNumUVLayers(1);
        const auto Material = Builder.AppendPolygonGroup(Source->GetStaticMaterials()[0].ImportedMaterialSlotName);
        auto Shell = [&](FVector Base, double Radius, bool Solid) {
            const auto A = Builder.AppendVertex(Base);
            const auto B = Builder.AppendVertex(Base + Radius * FVector::ForwardVector);
            const auto C = Builder.AppendVertex(Base + Radius * FVector::RightVector);
            Builder.AppendTriangle(A, C, B, Material);
            if (!Solid)
                return;
            const auto D = Builder.AppendVertex(Base + Radius * FVector::UpVector);
            Builder.AppendTriangle(A, B, D, Material);
            Builder.AppendTriangle(B, C, D, Material);
            Builder.AppendTriangle(C, A, D, Material);
        };
        Shell(FVector(1000, 20, 40), 24, true);
        Shell(FVector(1052, 19, 40), 12, true);
        Shell(FVector(1000, 20, 65), 4, false);
        TStrongObjectPtr<UStaticMesh> Prop(NewObject<UStaticMesh>(GetTransientPackage(), NAME_None, RF_Transient));
        Prop->GetStaticMaterials() = Source->GetStaticMaterials();
        Prop->SetNumSourceModels(1);
        auto &Settings = Prop->GetSourceModel(0).BuildSettings;
        Settings.bGenerateLightmapUVs = false;
        Settings.bRecomputeNormals = true;
        UStaticMesh::FBuildMeshDescriptionsParams Params;
        Params.bMarkPackageDirty = false;
        if (!TestTrue(TEXT("Build disassembly fixture"), Prop->BuildFromMeshDescriptions({&Shape}, Params)))
            return false;
        const auto Boxes = UGroveFractureTools::AssemblyBounds(Prop.Get(), Report);
        if (!TestEqual(TEXT("Shell count after seam welding"), Boxes.Num(), 3))
            return false;
        TestTrue(TEXT("Fitting is attached to nearest body"),
            UGroveFractureTools::GroupAssembly(Prop.Get(), 2, Report) == TArray<int32>({0, 1, 0}));
        TestTrue(TEXT("A solid cube has no seams to separate"),
            UGroveFractureTools::GroupAssembly(Source, 18, Report).IsEmpty());
        auto Split = [&](TArray<int32> Groups, TArray<float> Densities = {}) {
            return UGroveFractureTools::BakeAssembly(Prop.Get(), FString(), Groups, Report, Densities);
        };
        TestNull(TEXT("No group for a single open shell"), Split({0, 0, 1}));
        TestNull(TEXT("Missing shell assignment"), Split({0, 1}));
        TestNull(TEXT("Sparse group numbers"), Split({0, 2, 0}));
        TestNull(TEXT("Density count mismatch"), Split({0, 1, 0}, {1.f}));
        TestNull(TEXT("Invalid density"), Split({0, 1, 0}, {0.f, 2.f}));
        TStrongObjectPtr<UGroveFracturePattern> Pattern(Split({1, 0, 1}, {4.f, 1.f}));
        if (!TestNotNull(*Report.ToString(), Pattern.Get()) || !TestTrue(TEXT("Valid assembly"), Pattern->Fits(Prop.Get())))
            return false;
        const auto &Small = Pattern->Fragments[0], &Large = Pattern->Fragments[1];
        TestTrue(TEXT("Preserves all faces, materials and artist order"), Pattern->AssemblyShells == 3 &&
                 Pattern->OpenAccessories == 1 && Pattern->InputTriangles == 9 && Pattern->ExteriorSlots == Slots &&
                 Small.Mesh->GetNumTriangles(0) == 4 && Large.Mesh->GetNumTriangles(0) == 5 &&
                 Small.Mesh->GetMaterial(0) == Source->GetMaterial(0));
        TestTrue(TEXT("Fitting contributes no fake mass"), Small.RelativeDensity == 4.f && Large.RelativeDensity == 1.f &&
                 Small.Centroid.Equals(FVector(1055, 22, 43), .001) && Large.Centroid.Equals(FVector(1006, 26, 46), .001) &&
                 FMath::IsNearlyEqual(Large.VolumeCm3, 2304., .001) && FMath::IsNearlyEqual(Small.VolumeCm3, 288., .001));
        UE_LOG(LogTemp, Display, TEXT("GIS_ASSEMBLY shells=%d open=%d groups=%d triangles=%d"),
            Pattern->AssemblyShells, Pattern->OpenAccessories, Pattern->Fragments.Num(), Pattern->InputTriangles);
    }
    for (const int32 Count : {2, 12, 48})
    {
        TStrongObjectPtr<UGroveFracturePattern> Pattern(Bake(Count));
        if (!TestNotNull(FString::Printf(TEXT("Bake %d: %s"), Count, *Report.ToString()), Pattern.Get()))
            continue;
        TestTrue(TEXT("Transient preview stays private"),
                 Pattern->HasAnyFlags(RF_Transient) && Pattern->GetOutermost() == GetTransientPackage());
        TestTrue(TEXT("Only matches the requested source"), Pattern->Fits(Source) && !Pattern->Fits(Open));
        TestEqual(TEXT("One mesh per cell"), Pattern->Fragments.Num(), Count);
        TestEqual(TEXT("Preserves source slots"), Pattern->ExteriorSlots, Slots);
        TestTrue(TEXT("Conserves volume"), Pattern->VolumeError <= .001);
        double Total = 0;
        bool Valid = true;
        for (const auto &Part : Pattern->Fragments)
        {
            Total += Part.VolumeCm3;
            Valid &= Part.Mesh && Part.Mesh->GetOuter() == Pattern.Get() && Part.VolumeCm3 > 0 &&
                     Bounds.ExpandBy(.01).IsInsideOrOn(Part.Centroid) && Part.Support.Num() >= 4 &&
                     Part.Support.Num() <= 72 && !Part.RestFaces.IsEmpty();
            for (const auto &Plane : Part.RestFaces)
            {
                Valid &= Plane.W > 0 && Plane.GetNormal().IsNormalized();
                for (const auto &Point : Part.Support)
                    Valid &= Plane.PlaneDot(Point - Part.Centroid) < .001;
            }
        }
        TestTrue(TEXT("Stable support planes and owned meshes"), Valid);
        TestTrue(TEXT("Volume in cubic centimetres"), FMath::Abs(Total / Bounds.GetVolume() - 1.) < .001);
        TestEqual(TEXT("Default cut remains planar"), Pattern->BakeRelief, 0);
        TStrongObjectPtr<UGroveFracturePattern> Riven(Bake(Count, 137, 100));
        if (!TestNotNull(FString::Printf(TEXT("Rough cut %d: %s"), Count, *Report.ToString()), Riven.Get()))
            continue;
        TestTrue(TEXT("Paired interior faces with reversed winding"), Riven->BakeRelief == 100 &&
                 Riven->MatchedFaces >= Count - 1 && Riven->MaxSeamErrorCm <= .0001);
        TestTrue(TEXT("Exposed cuts have continuous trilinear sampling"), Riven->SeamField &&
                 Riven->SeamField->GetOuter() == Riven.Get() && Riven->SeamGrid == FIntVector(128,128,128) &&
                 Riven->SeamEdges > 0 && Riven->MinSeamCoverage >= .70f && Riven->SeamBounds.IsInside(Bounds));
        UE_LOG(LogTemp, Display, TEXT("GIS_SEAMS pieces=%d edges=%d min_coverage=%.6f"),
               Count, Riven->SeamEdges, Riven->MinSeamCoverage);
        TestTrue(TEXT("Displaced material changes centroids but preserves volume"),
                 Riven->VolumeError <= .001 && Riven->Fragments.Num() == Count && Pattern->Fragments.Num() == Count &&
                 !Riven->Fragments[0].Centroid.Equals(Pattern->Fragments[0].Centroid, .001));
        UE_LOG(LogTemp, Display, TEXT("GIS_RELIEF pieces=%d relief=%d pairs=%d seam_cm=%.9g volume_error=%.9g"),
               Count, Riven->BakeRelief, Riven->MatchedFaces, Riven->MaxSeamErrorCm, Riven->VolumeError);
        if (Count == 12)
        {
            TStrongObjectPtr<UGroveFracturePattern> RoughAgain(Bake(Count, 137, 100));
            bool Repeatable = RoughAgain.IsValid() && RoughAgain->Fragments.Num() == Count && Riven->Fragments.Num() == Count;
            for (int32 I = 0; Repeatable && I < Count; ++I)
                Repeatable &= RoughAgain->Fragments[I].Centroid.Equals(Riven->Fragments[I].Centroid, .0001) &&
                              FMath::Abs(RoughAgain->Fragments[I].VolumeCm3 - Riven->Fragments[I].VolumeCm3) < .001;
            TestTrue(TEXT("Repeatable displaced cuts"), Repeatable);
            TStrongObjectPtr<UGroveFracturePattern> Again(Bake(Count));
            bool Same = Again.IsValid() && Again->Fragments.Num() == Count && Pattern->Fragments.Num() == Count;
            for (int32 I = 0; Same && I < Count; ++I)
            {
                const auto &A = Pattern->Fragments[I], &B = Again->Fragments[I];
                Same &= A.Centroid.Equals(B.Centroid, .0001) && FMath::Abs(A.VolumeCm3 - B.VolumeCm3) < .001 &&
                        A.RestFaces.Num() == B.RestFaces.Num();
            }
            TestTrue(TEXT("Fixed seed reproduces all centroids and volumes"), Same);
        }
    }
    TestTrue(TEXT("Source mesh and package are untouched"), Bounds.Equals(Source->GetBoundingBox()) &&
             Source->GetStaticMaterials().Num() == Slots && Dirty == Source->GetOutermost()->IsDirty());
    return true;
}
#endif
