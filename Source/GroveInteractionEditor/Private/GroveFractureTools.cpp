#include "GroveFractureTools.h"
#include "GroveFractureRelief.h"
#include "GroveSeamBaker.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/AssetData.h"
#include "UObject/UObjectIterator.h"
#include "CompGeom/ConvexHull3.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAABBTree3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/Operations/MergeCoincidentMeshEdges.h"
#include "DynamicMeshToMeshDescription.h"
#include "DynamicMeshEditor.h"
#include "Selections/MeshConnectedComponents.h"
#include "Engine/StaticMesh.h"
#include "Interaction/Presentation.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "MeshDescriptionToDynamicMesh.h"
#include "MeshQueries.h"
#include "Misc/PackageName.h"
#include "Misc/ScopedSlowTask.h"
#include "Operations/MeshBoolean.h"
#include "Spatial/FastWinding.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshCompiler.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "Voronoi/Voronoi.h"

namespace GroveFractureBuild
{
using namespace UE::Geometry;

static bool ValidSolid(const FDynamicMesh3 &Mesh)
{
    return Mesh.TriangleCount() >= 4 && Mesh.IsClosed() &&
           Mesh.CheckValidity(FDynamicMesh3::FValidityOptions(), EValidityCheckFailMode::ReturnOnly);
}

static double Volume(const FDynamicMesh3 &Mesh)
{
    return TMeshQueries<FDynamicMesh3>::GetVolumeArea(Mesh).X;
}

static bool Intersection(const FDynamicMesh3 &Surface, const FDynamicMesh3 &Cell, int32 Index,
                         double MinimumVolume, FDynamicMesh3 &Out)
{
    // The boolean operator normalizes both inputs. Fine scans can have features much smaller
    // than its default snap distance. Try stricter snapping first, always from the same inputs.
    for (const double Snap : {1.e-8, 1.e-7, 1.e-6})
    {
        FDynamicMesh3 Candidate;
        FMeshBoolean Cut(&Surface, &Cell, &Candidate, FMeshBoolean::EBooleanOp::Intersect);
        Cut.SnapTolerance = Snap;
        const bool Computed = Cut.Compute();
        if (Computed && ValidSolid(Candidate) && Volume(Candidate) > MinimumVolume)
        {
            Out = MoveTemp(Candidate);
            return true;
        }
        UE_LOG(LogTemp, Display,
            TEXT("Grove fracture cell %d snap %.1g computed=%d edges=%d closed=%d triangles=%d valid=%d volume=%.9g"),
            Index, Snap, int(Computed), Cut.CreatedBoundaryEdges.Num(), int(Candidate.IsClosed()),
            Candidate.TriangleCount(), int(ValidSolid(Candidate)), Volume(Candidate));
    }
    return false;
}

// Sample the interior, including concavities, then greedily spread seeds to avoid slivers.
static TArray<FVector> Sites(const FDynamicMesh3 &Surface, const FBox &Box, int32 Count, int32 Seed)
{
    FDynamicMeshAABBTree3 Tree(&Surface);
    TFastWindingTree<FDynamicMesh3> Winding(&Tree);
    FRandomStream Random(Seed);
    TArray<FVector> Candidates, Result;
    for (int32 N = 0; N < 8192 && Candidates.Num() < Count * 12; ++N)
    {
        const FVector P = Random.RandPointInBox(Box);
        if (Winding.IsInside(P))
            Candidates.Add(P);
    }
    if (Candidates.Num() < Count)
        return Result;
    TArray<double> Nearest;
    Nearest.Init(TNumericLimits<double>::Max(), Candidates.Num());
    int32 Next = 0;
    for (int32 N = 0; N < Count; ++N)
    {
        const FVector P = Candidates[Next];
        Result.Add(P);
        Nearest[Next] = 0.;
        for (int32 I = 0; I < Candidates.Num(); ++I)
        {
            Nearest[I] = FMath::Min(Nearest[I], FVector::DistSquared(Candidates[I], P));
            if (Nearest[I] > Nearest[Next])
                Next = I;
        }
        if (Nearest[Next] <= UE_KINDA_SMALL_NUMBER)
            break;
    }
    return Result;
}

// A cell is convex. Fan triangulation preserves every original shared boundary edge.
static bool BuildCell(const FVoronoiCellInfo &Cell, FVector Seed, int32 Slot, int32 UVChannels, FDynamicMesh3 &Out)
{
    Out.EnableTriangleGroups();
    Out.EnableAttributes();
    auto *Layers = Out.Attributes();
    Layers->SetNumUVLayers(FMath::Max(UVChannels, 1));
    Layers->EnableMaterialID();
    for (const FVector &V : Cell.Vertices)
    {
        if (V.ContainsNaN())
            return false;
        Out.AppendVertex(V);
    }
    int32 K = 0;
    while (K < Cell.Faces.Num())
    {
        const int32 Length = Cell.Faces[K++];
        if (Length < 3 || K + Length > Cell.Faces.Num())
            return false;
        const int32 Group = Out.AllocateTriangleGroup();
        for (int32 J = 1; J + 1 < Length; ++J)
        {
            FIndex3i Tri(Cell.Faces[K], Cell.Faces[K + J], Cell.Faces[K + J + 1]);
            if (!Out.IsVertex(Tri.A) || !Out.IsVertex(Tri.B) || !Out.IsVertex(Tri.C))
                return false;
            const FVector A = Out.GetVertex(Tri.A);
            const FVector Normal = (Out.GetVertex(Tri.C) - A).Cross(Out.GetVertex(Tri.B) - A);
            if (Normal.Dot(A - Seed) < 0)
                Swap(Tri.B, Tri.C);
            const int32 T = Out.AppendTriangle(Tri, Group);
            if (T < 0)
                return false;
            Layers->GetMaterialID()->SetValue(T, Slot);
            const FVector N = Out.GetTriNormal(T);
            FVector U, V;
            N.FindBestAxisVectors(U, V);
            FIndex3i Indices;
            for (int32 J0 = 0; J0 < 3; ++J0)
                Indices[J0] = Layers->PrimaryNormals()->AppendElement(FVector3f(N));
            Layers->PrimaryNormals()->SetTriangle(T, Indices);
            for (int32 L = 0; L < Layers->NumUVLayers(); ++L)
            {
                auto *UV = Layers->GetUVLayer(L);
                for (int32 J0 = 0; J0 < 3; ++J0)
                {
                    const FVector P = Out.GetVertex(Tri[J0]) * .01;
                    Indices[J0] = UV->AppendElement(FVector2f(P.Dot(U), P.Dot(V)));
                }
                UV->SetTriangle(T, Indices);
            }
        }
        K += Length;
    }
    return ValidSolid(Out);
}

static void SupportPoints(const FDynamicMesh3 &Mesh, TArray<FVector> &Out)
{
    // Fibonacci sphere directions give a bounded sample of the convex support function.
    for (int32 I = 0; I < 72; ++I)
    {
        const double Z = (I + .5) / 36. - 1.;
        const double R = FMath::Sqrt(1. - Z * Z);
        const double Angle = I * 2.39996322972865;
        const FVector D(R * FMath::Cos(Angle), R * FMath::Sin(Angle), Z);
        double Furthest = -TNumericLimits<double>::Max();
        FVector Candidate = FVector::ZeroVector;
        for (int32 ID : Mesh.VertexIndicesItr())
        {
            const FVector P = Mesh.GetVertex(ID);
            const double Value = D.Dot(P);
            if (Value > Furthest)
            {
                Candidate = P;
                Furthest = Value;
            }
        }
        Out.AddUnique(Candidate);
    }
}

struct FPiece
{
    FMeshDescription Description;
    TArray<FVector> Support;
    FVector Centroid = FVector::ZeroVector;
    double VolumeCm3 = 0;
    float Density = 1.f;
    TArray<FPlane> RestFaces;
};

static bool Contacts(const FDynamicMesh3 &Mesh, FPiece &Out)
{
    if (Out.Centroid.ContainsNaN() || !FMath::IsFinite(Out.VolumeCm3) || Out.VolumeCm3 <= 0)
        return false;
    // A piece can rest against a flush face when the mass centre projects inside that face.
    // Use the full hull here, never the render buffer at runtime. Keep a bounded set of unique normals.
    TArray<FVector> Points;
    Points.Reserve(Mesh.VertexCount());
    for (const int32 I : Mesh.VertexIndicesItr())
        Points.Add(Mesh.GetVertex(I) - Out.Centroid);
    FConvexHull3d Hull;
    if (!Hull.Solve(Points.Num(), [&](int32 ID) { return Points[ID]; }))
        return true; // Very thin cuts can still rest on the sparse supports.
    struct FCandidate
    {
        FPlane Face;
        double Area;
    };
    TArray<FCandidate> Faces;
    for (const auto &Triangle : Hull.GetTriangles())
    {
        const FVector &A = Points[Triangle.A], &B = Points[Triangle.B], &C = Points[Triangle.C];
        const FVector Cross = (B - A).Cross(C - A);
        const double Area = Cross.Length();
        if (Area < UE_SMALL_NUMBER)
            continue;
        FVector N = Cross / Area;
        // Projected barycentrics. Zero is allowed on the common diagonal of a planar quad.
        const double Tolerance = -Area * 1.e-6;
        if (A.Cross(B).Dot(N) < Tolerance || B.Cross(C).Dot(N) < Tolerance || C.Cross(A).Dot(N) < Tolerance)
            continue;
        if (N.Dot(A) < 0)
            N = -N;
        if (N.Dot(A) > UE_SMALL_NUMBER)
            Faces.Add({FPlane(A, N), Area});
    }
    Faces.StableSort([](const FCandidate &A, const FCandidate &B) { return A.Area > B.Area; });
    for (const auto &Candidate : Faces)
    {
        const FVector N = Candidate.Face.GetNormal();
        if (!Out.RestFaces.ContainsByPredicate([&](const FPlane &Plane) { return Plane.GetNormal().Dot(N) > .996; }))
            Out.RestFaces.Add(Candidate.Face);
        if (Out.RestFaces.Num() == 24)
            break;
    }
    return true;
}

static bool Available(const FString &PackageName)
{
    return PackageName.IsEmpty() || (FPackageName::IsValidLongPackageName(PackageName, false) &&
        !FPackageName::DoesPackageExist(PackageName) && !FindPackage(nullptr, *PackageName));
}

struct FMetadata
{
    int32 Exterior = 0, Seed = 0, Relief = 0, Pairs = 0, Damped = 0;
    double Seam = 0., Error = 0.;
    int32 Shells = 0, Open = 0;
};

struct FSource
{
    FDynamicMesh3 Surface;
    FBox Box{ForceInit};
    TArray<FStaticMaterial> Materials;

    bool Read(UStaticMesh *Model, FText &Report)
    {
        auto Fail = [&](const TCHAR *Why) { Report = FText::FromString(Why); return false; };
        if (!IsInGameThread() || !IsValid(Model))
            return Fail(TEXT("请在编辑器主线程选择静态网格。"));
        if (Model->IsCompiling())
            FStaticMeshCompilingManager::Get().FinishCompilation({Model});
        if (Model->GetNumSourceModels() == 0 || Model->IsCompiling())
            return Fail(TEXT("请选中已编译完成、带 LOD0 源数据的静态网格。"));
        FMeshDescription Input;
        if (!Model->CloneMeshDescription(0, Input) || Input.Triangles().Num() < 4)
            return Fail(TEXT("需要可读取且有体积的 LOD0。"));
        const FVector BuildScale(Model->GetSourceModel(0).BuildSettings.BuildScale3D);
        if (BuildScale.ContainsNaN() || BuildScale.GetMin() <= 0.)
            return Fail(TEXT("请先对源模型应用非正缩放。"));
        Materials = Model->GetStaticMaterials();
        const int32 CapSlot = Materials.Num();
        if (!CapSlot)
            return Fail(TEXT("源网格没有材质槽。"));
        TArray<int32> Map;
        const auto Names = FStaticMeshConstAttributes(Input).GetPolygonGroupMaterialSlotNames();
        for (const auto ID : Input.PolygonGroups().GetElementIDs())
        {
            const int32 Slot = Model->GetMaterialIndexFromImportedMaterialSlotName(Names[ID]);
            if (Map.Num() <= ID.GetValue())
                Map.SetNumZeroed(ID.GetValue() + 1);
            Map[ID.GetValue()] = Materials.IsValidIndex(Slot) ? Slot : FMath::Min(ID.GetValue(), CapSlot - 1);
        }
        for (int32 I = 0; I < CapSlot; ++I)
        {
            auto &Entry = Materials[I];
            Entry.ImportedMaterialSlotName = FName(*FString::Printf(TEXT("Exterior_%02d"), I));
            if (Entry.MaterialSlotName.IsNone())
                Entry.MaterialSlotName = Entry.ImportedMaterialSlotName;
        }
        FMeshDescriptionToDynamicMesh Converter;
        Converter.SetPolygonGroupToMaterialIndexMap(Map);
        Converter.Convert(&Input, Surface);

        for (int32 ID : Surface.VertexIndicesItr())
        {
            const FVector P = Surface.GetVertex(ID) * BuildScale;
            if (P.ContainsNaN())
                return Fail(TEXT("网格含无效顶点。"));
            Surface.SetVertex(ID, P);
            Box += P;
        }
        if (!BuildScale.Equals(FVector::OneVector) && Surface.Attributes()->PrimaryNormals())
        {
            auto *Normals = Surface.Attributes()->PrimaryNormals();
            for (int32 ID : Normals->ElementIndicesItr())
                Normals->SetElement(ID, (Normals->GetElement(ID) / FVector3f(BuildScale)).GetSafeNormal());
        }
        if (!Surface.IsClosed())
        {
            FMergeCoincidentMeshEdges Join(&Surface);
            Join.MergeVertexTolerance = FMath::Clamp(Box.GetSize().GetMax() * 1.e-7, 1.e-7, .001);
            Join.Apply();
        }
        return true;
    }

    bool Describe(FDynamicMesh3 &Piece, FPiece &Part, FText &Report) const
    {
        auto Fail = [&](const TCHAR *Why) { Report = FText::FromString(Why); return false; };
        SupportPoints(Piece, Part.Support);
        FStaticMeshAttributes Attributes(Part.Description);
        Attributes.Register();
        FDynamicMeshToMeshDescription().Convert(&Piece, Part.Description);
        auto Slots = Attributes.GetPolygonGroupMaterialSlotNames();
        for (const auto ID : Part.Description.PolygonGroups().GetElementIDs())
        {
            if (!Materials.IsValidIndex(ID.GetValue()))
                return Fail(TEXT("分区材质映射超出了原网格的槽位。"));
            Slots[ID] = Materials[ID.GetValue()].ImportedMaterialSlotName;
        }
        return true;
    }

    UGroveFracturePattern *Publish(UStaticMesh *Model, const FString &PackageName, TArray<FPiece> &Result,
                                   const FMetadata &Meta, FText &Report, FSeamBaker *Seams = nullptr) const
    {
        auto Fail = [&](const TCHAR *Why) -> UGroveFracturePattern * { Report = FText::FromString(Why); return nullptr; };
        const bool Transient = PackageName.IsEmpty();
        // Publish a single asset after geometric validation. Meshes are inner objects, not loose content files.
        UObject *Outer = Transient ? GetTransientPackage() : CreatePackage(*PackageName);
        if (!Outer)
            return Fail(TEXT("无法创建目标包。"));
        const FName Name = Transient ? NAME_None : FName(*FPackageName::GetLongPackageAssetName(PackageName));
        TStrongObjectPtr<UGroveFracturePattern> Pattern(NewObject<UGroveFracturePattern>(
            Outer, Name, Transient ? RF_Transient : RF_Transactional));
        Pattern->Source = Model;
        Pattern->BakeSeed = Meta.Seed;
        Pattern->BakeRelief = Meta.Relief;
        Pattern->MatchedFaces = Meta.Pairs;
        Pattern->DampedRegions = Meta.Damped;
        Pattern->MaxSeamErrorCm = Meta.Seam;
        Pattern->VolumeError = Meta.Error;
        Pattern->AssemblyShells = Meta.Shells;
        Pattern->OpenAccessories = Meta.Open;
        Pattern->InputTriangles = Surface.TriangleCount();
        Pattern->ExteriorSlots = Meta.Exterior;
        UStaticMesh::FBuildMeshDescriptionsParams Params;
        Params.bMarkPackageDirty = false;
        Params.bUseHashAsGuid = true;
        for (FPiece &Part : Result)
        {
            FGroveFragment &Fragment = Pattern->Fragments.AddDefaulted_GetRef();
            Fragment.Support = MoveTemp(Part.Support);
            Fragment.VolumeCm3 = Part.VolumeCm3;
            Fragment.Centroid = Part.Centroid;
            Fragment.RelativeDensity = Part.Density;
            Fragment.RestFaces = MoveTemp(Part.RestFaces);
            const FName MeshName(*FString::Printf(TEXT("Fragment_%02d"), Pattern->Fragments.Num()));
            auto *Shape = NewObject<UStaticMesh>(Pattern.Get(), MeshName, Transient ? RF_Transient : RF_Transactional);
            Fragment.Mesh = Shape;
            Shape->GetStaticMaterials() = Materials;
            Shape->SetNumSourceModels(1);
            auto &Settings = Shape->GetSourceModel(0).BuildSettings;
            Settings.bRecomputeNormals = false;
            Settings.bRecomputeTangents = true;
            Settings.bGenerateLightmapUVs = false;
            Settings.bUseFullPrecisionUVs = true;
            if (!Shape->BuildFromMeshDescriptions({&Part.Description}, Params))
                return Fail(TEXT("生成渲染缓冲失败。"));
        }
        if (Seams && !Seams->Attach(Pattern.Get(), Report))
            return nullptr;
        if (!Transient)
        {
            Pattern->SetFlags(RF_Public | RF_Standalone);
            FAssetRegistryModule::AssetCreated(Pattern.Get());
            Pattern->MarkPackageDirty();
        }
        return Pattern.Get();
    }
};
} // namespace GroveFractureBuild

UGroveFracturePattern *UGroveFractureTools::Bake(UStaticMesh *Model, const FString &PackageName, int32 Pieces,
                                                 FText &Report, UMaterialInterface *Interior, int32 Seed, int32 Relief,
                                                 int32 SeamResolution)
{
    using namespace GroveFractureBuild;
    using namespace UE::Geometry;
    auto Fail = [&](const FString &Why) -> UGroveFracturePattern * {
        Report = FText::FromString(Why);
        return nullptr;
    };
    if (!IsInGameThread() || !IsValid(Model))
        return Fail(TEXT("请在编辑器主线程选择静态网格。"));
    TStrongObjectPtr<UStaticMesh> HoldModel(Model);
    if (Pieces < 2 || Pieces > 48)
        return Fail(TEXT("碎块数应在 2 到 48 之间。"));
    if (Relief < 0 || Relief > 100)
        return Fail(TEXT("断面起伏应在 0 到 100 之间。0 为平面切割。"));
    if (SeamResolution && (SeamResolution < 32 || SeamResolution > 192))
        return Fail(TEXT("断纹分辨率应为 32 到 192，或设为 0 关闭。"));
    const bool Transient = PackageName.IsEmpty();
    if (!Available(PackageName))
        return Fail(TEXT("请选择可写位置和未使用的资产名。已有资产不会被覆盖。"));
    if (!Interior)
        Interior = LoadObject<UMaterialInterface>(nullptr, TEXT("/GroveInteraction/Presentation/Materials/M_Slate"));
    if (!IsValid(Interior))
        return Fail(TEXT("缺少切面材质。"));
    FScopedSlowTask Progress(Pieces + 2, FText::FromString(TEXT("预切交互网格")));
    if (!FApp::IsUnattended() && !Transient)
        Progress.MakeDialogDelayed(.35f, true);
    Progress.EnterProgressFrame();
    FSource Input;
    if (!Input.Read(Model, Report))
        return nullptr;
    auto &Surface = Input.Surface;
    const auto &Box = Input.Box;
    auto &Materials = Input.Materials;
    const int32 CapSlot = Materials.Num();
    Materials.Emplace(Interior, TEXT("GroveInterior"), TEXT("GroveInterior"));
    if (!ValidSolid(Surface))
        return Fail(TEXT("焊接接缝后仍有开放边或非流形面。请使用封闭实体，树叶卡片等薄片可继续用通用碎片。"));
    if (Volume(Surface) < 0)
        Surface.ReverseOrientation();
    const double Whole = Volume(Surface);
    if (!FMath::IsFinite(Whole) || Whole < UE_SMALL_NUMBER)
        return Fail(TEXT("体积无效，请检查网格方向。"));
    const auto Points = Sites(Surface, Box, Pieces, Seed);
    if (Points.Num() != Pieces)
        return Fail(TEXT("无法在模型内部找到足够的切分点，请减少碎块数。"));
    TArray<FVoronoiCellInfo> Cells;
    const double Margin = FMath::Max(1., Box.GetSize().GetMax() * .1);
    FVoronoiDiagram Diagram(Points, Box, Margin);
    Diagram.ComputeAllCellsSerial(Cells);
    FFractureRelief Field(FMath::Pow(Whole / Pieces, 1. / 3.), Box.ExpandBy(Margin), Seed, Relief);
    TArray<FDynamicMesh3> Partitions;
    const int32 Channels = Surface.Attributes()->NumUVLayers();
    if (Relief && !Field.Prepare(Cells, Points, CapSlot, Channels, Partitions, [&] { return Progress.ShouldCancel(); }))
        return Fail(Progress.ShouldCancel() ? TEXT("已取消。没有新建资产。") :
            TEXT("分区退化、自交或接缝不匹配，请降低起伏或更换种子。"));
    TArray<FPiece> Result;
    FSeamBaker Seams;
    if (SeamResolution && !Seams.Init(Box, SeamResolution))
        return Fail(TEXT("断纹采样范围无效。"));
    double Total = 0;
    for (int32 I = 0; I < Pieces; ++I)
    {
        if (Progress.ShouldCancel())
            return Fail(TEXT("已取消。没有新建资产。"));
        Progress.EnterProgressFrame(1.f, FText::FromString(FString::Printf(TEXT("切分并验证 %d / %d"), I + 1, Pieces)));
        FDynamicMesh3 Flat, Piece;
        FDynamicMesh3 &Cell = Relief ? Partitions[I] : Flat;
        if (!Cells.IsValidIndex(I) || !(Relief ? ValidSolid(Cell) : BuildCell(Cells[I], Points[I], CapSlot, Channels, Cell)))
            return Fail(FString::Printf(TEXT("第 %d 个分区退化、自交或接缝不匹配，请降低起伏或更换种子。"), I + 1));
        if (!Intersection(Surface, Cell, I + 1, Whole * 1.e-7, Piece))
            return Fail(FString::Printf(TEXT("第 %d 块未能封口。请换种子或先清理源网格。"), I + 1));
        auto &Part = Result.AddDefaulted_GetRef();
        Part.VolumeCm3 = TMeshQueries<FDynamicMesh3>::GetVolumeAreaCenter(Piece, Part.Centroid).X;
        if (!Contacts(Piece, Part))
            return Fail(FString::Printf(TEXT("第 %d 块的体积或重心无效。"), I + 1));
        Total += Part.VolumeCm3;
        if (!Input.Describe(Piece, Part, Report))
            return nullptr;
        if (SeamResolution && !Seams.Collect(Part.Description))
            return Fail(TEXT("断纹边界超出源模型范围。"));
    }
    const double Error = FMath::Abs(Total / Whole - 1.);
    if (!FMath::IsFinite(Error) || Error > .001)
        return Fail(TEXT("碎块总体积偏差超过千分之一，已放弃生成。请检查重叠面。"));
    if (Progress.ShouldCancel() || !Available(PackageName))
        return Fail(TEXT("已中止，未改动已有资产。"));
    Progress.EnterProgressFrame(1.f, FText::FromString(TEXT("构建碎块渲染数据")));
    const FMetadata Meta{CapSlot, Seed, Relief, Field.Pairs, Field.RegionCount(), Field.MaxError, Error};
    auto *Pattern = Input.Publish(Model, PackageName, Result, Meta, Report, SeamResolution ? &Seams : nullptr);
    if (!Pattern)
        return nullptr;
    Report = FText::FromString(FString::Printf(TEXT("%d 块 · 体积偏差 %.6f%% · 种子 %d · 起伏 %d · 断面对 %d · 局部修正 %d"),
                                               Pieces, Error * 100., Seed, Relief, Field.Pairs, Field.RegionCount()));
    return Pattern;
}

bool UGroveFractureTools::AddSeams(UGroveFracturePattern *Pattern, FText &Report, int32 SeamResolution)
{
    using namespace GroveFractureBuild;
    auto Fail = [&](const TCHAR *Why) { Report = FText::FromString(Why); return false; };
    if (!IsInGameThread() || !IsValid(Pattern) || Pattern->SeamField || Pattern->AssemblyShells ||
        Pattern->ExteriorSlots <= 0 || !Pattern->Fits(Pattern->Source))
        return Fail(TEXT("请提供未烘焙断纹的有效预切资产。"));
    TStrongObjectPtr<UGroveFracturePattern> Hold(Pattern);
    if (Pattern->Source->IsCompiling())
        FStaticMeshCompilingManager::Get().FinishCompilation({Pattern->Source.Get()});
    FSeamBaker Seams;
    if (!Seams.Init(Pattern->Source->GetBoundingBox(), SeamResolution))
        return Fail(TEXT("断纹分辨率应为 32 到 192，且源模型要有有效边界。"));
    for (const auto &Piece : Pattern->Fragments)
    {
        if (Piece.Mesh->IsCompiling())
            FStaticMeshCompilingManager::Get().FinishCompilation({Piece.Mesh.Get()});
        FMeshDescription Input;
        if (!Piece.Mesh->GetNumSourceModels() || !Piece.Mesh->CloneMeshDescription(0, Input) || !Seams.Collect(Input))
            return Fail(TEXT("请检查碎块的 LOD0 源数据与模型边界。"));
    }
    Pattern->Modify(false);
    if (!Seams.Attach(Pattern, Report))
        return false;
    if (!Pattern->HasAnyFlags(RF_Transient))
        Pattern->MarkPackageDirty();
    Report = FText::FromString(FString::Printf(TEXT("已烘焙 %d 条断边，最低覆盖 %.3f。"), Seams.EdgeCount, Seams.Minimum));
    return true;
}

namespace GroveFractureBuild
{
// A component number is stable for a given LOD0 even if the connectivity traversal order changes.
struct FShell
{
    int32 First = MAX_int32;
    FBox Box{ForceInit};
    TArray<int32> Triangles;

    bool AddMass(const FDynamicMesh3 &Surface, FPiece &Out) const
    {
        // Integrate in a nearby frame. An open surface (e.g. a latch) has no well-defined
        // volume and must be carried by a solid. Never patch its holes with visible faces.
        const FVector Origin = Box.GetCenter();
        double SixVolume = 0.;
        FVector Moment = FVector::ZeroVector;
        for (int32 Tri : Triangles)
        {
            const FIndex3i Adjacent = Surface.GetTriNeighbourTris(Tri);
            if (Adjacent.A < 0 || Adjacent.B < 0 || Adjacent.C < 0)
                return false;
            FVector A, B, C;
            Surface.GetTriVertices(Tri, A, B, C);
            A -= Origin;
            B -= Origin;
            C -= Origin;
            const double V = A.Dot(B.Cross(C));
            SixVolume += V;
            Moment += (A + B + C) * (.25 * V);
        }
        if (FMath::Abs(SixVolume) < UE_SMALL_NUMBER)
            return false;
        const double Mass = FMath::Abs(SixVolume) / 6.;
        Out.Centroid += (Origin + Moment / SixVolume) * Mass;
        Out.VolumeCm3 += Mass;
        return true;
    }
};

static TArray<FShell> Shells(const FDynamicMesh3 &Surface)
{
    FMeshConnectedComponents Connected(&Surface);
    Connected.FindConnectedTriangles();
    TArray<FShell> Result;
    for (auto &Component : Connected.Components)
    {
        auto &Shell = Result.AddDefaulted_GetRef();
        Shell.Triangles = MoveTemp(Component.Indices);
        for (int32 T : Shell.Triangles)
        {
            Shell.First = FMath::Min(Shell.First, T);
            FVector A, B, C;
            Surface.GetTriVertices(T, A, B, C);
            Shell.Box += A;
            Shell.Box += B;
            Shell.Box += C;
        }
    }
    Result.Sort([](const FShell &A, const FShell &B) { return A.First < B.First; });
    return Result;
}
} // namespace GroveFractureBuild

TArray<FSoftObjectPath> UGroveFractureTools::FindPatterns(UStaticMesh *Model)
{
    if (!IsInGameThread() || !IsValid(Model) || !Model->IsAsset())
        return {};
    auto &Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    FARFilter Filter;
    Registry.GetReferencers(Model->GetOutermost()->GetFName(), Filter.PackageNames);
    TSet<FSoftObjectPath> Paths;
    // Never issue an unfiltered class query for a model with no dependents.
    if (!Filter.PackageNames.IsEmpty())
    {
        Filter.ClassPaths.Add(UGroveFracturePattern::StaticClass()->GetClassPathName());
        Filter.bRecursiveClasses = true;
        TArray<FAssetData> Assets;
        Registry.GetAssets(Filter, Assets);
        for (const auto &Asset : Assets)
            Paths.Add(Asset.GetSoftObjectPath());
    }
    // In-memory changes take precedence over the on-disk dependency graph.
    // This also covers a new bake before its first save.
    for (TObjectIterator<UGroveFracturePattern> It; It; ++It)
    {
        auto *Pattern = *It;
        if (!IsValid(Pattern) || !Pattern->IsAsset() || Pattern->HasAnyFlags(RF_Transient | RF_ClassDefaultObject) ||
            Pattern->GetOutermost()->HasAnyPackageFlags(PKG_PlayInEditor))
            continue;
        const FSoftObjectPath Path(Pattern);
        if (Pattern->Source == Model)
            Paths.Add(Path);
        else
            Paths.Remove(Path);
    }
    auto Result = Paths.Array();
    Result.Sort([](const FSoftObjectPath &A, const FSoftObjectPath &B) { return A.LexicalLess(B); });
    return Result;
}

TArray<FBox> UGroveFractureTools::AssemblyBounds(UStaticMesh *Model, FText &Report)
{
    using namespace GroveFractureBuild;
    TArray<FBox> Bounds;
    if (!IsInGameThread() || !IsValid(Model))
    {
        Report = FText::FromString(TEXT("请在编辑器主线程选择静态网格。"));
        return Bounds;
    }
    TStrongObjectPtr<UStaticMesh> HoldModel(Model);
    FSource Input;
    if (!Input.Read(Model, Report))
        return Bounds;
    for (const auto &Shell : Shells(Input.Surface))
        Bounds.Add(Shell.Box);
    Report = FText::FromString(FString::Printf(TEXT("LOD0 共 %d 个连通部件。"), Bounds.Num()));
    return Bounds;
}

TArray<int32> UGroveFractureTools::GroupAssembly(UStaticMesh *Model, int32 MaxPieces, FText &Report)
{
    using namespace GroveFractureBuild;
    auto Fail = [&](const TCHAR *Why) { Report = FText::FromString(Why); return TArray<int32>(); };
    if (!IsInGameThread() || !IsValid(Model))
        return Fail(TEXT("请在编辑器主线程选择静态网格。"));
    if (MaxPieces < 2 || MaxPieces > 48)
        return Fail(TEXT("分组上限应在 2 到 48 之间。"));
    TStrongObjectPtr<UStaticMesh> HoldModel(Model);
    FSource Input;
    if (!Input.Read(Model, Report))
        return {};
    const auto Parts = Shells(Input.Surface);
    // Bound the quadratic pair search at each merge. Larger CAD assemblies should supply an
    // explicit partition to BakeAssembly, where cost is proportional to the shell count.
    if (Parts.Num() > 256)
        return Fail(TEXT("连通部件超过 256 个。请分批处理，或通过 Bake Assembly 指定分组。"));
    struct FCluster
    {
        FVector Center, Size;
        TArray<int32> Members;
    };
    TArray<FCluster> Clusters;
    TArray<int32> Accessories;
    for (int32 Id = 0; Id < Parts.Num(); ++Id)
    {
        const auto &Part = Parts[Id];
        FPiece Temp;
        if (Part.AddMass(Input.Surface, Temp))
            Clusters.Add(FCluster{Part.Box.GetCenter(), Part.Box.GetSize(), {Id}});
        else
            Accessories.Add(Id);
    }
    if (Clusters.Num() < 2)
        return Fail(TEXT("至少需要两个分离的封闭部件。单个实体请用「预切并应用」。"));
    while (Clusters.Num() > MaxPieces)
    {
        int32 A = 0, B = 1;
        double Best = TNumericLimits<double>::Max();
        for (int32 I = 0; I < Clusters.Num(); ++I)
            for (int32 J = I + 1; J < Clusters.Num(); ++J)
            {
                const auto &P = Clusters[I], &Q = Clusters[J];
                const double N = P.Members.Num(), M = Q.Members.Num();
                const double Score = (FVector::DistSquared(P.Center, Q.Center) +
                                      .36 * FVector::DistSquared(P.Size, Q.Size)) * N * M / (N + M);
                if (Score < Best)
                {
                    Best = Score;
                    A = I;
                    B = J;
                }
            }
        auto &Into = Clusters[A], &Other = Clusters[B];
        const double Alpha = double(Other.Members.Num()) / (Into.Members.Num() + Other.Members.Num());
        Into.Center = FMath::Lerp(Into.Center, Other.Center, Alpha);
        Into.Size = FMath::Lerp(Into.Size, Other.Size, Alpha);
        Into.Members.Append(Other.Members);
        Clusters.RemoveAt(B, 1, EAllowShrinking::No);
    }
    TArray<int32> Result;
    Result.SetNumZeroed(Parts.Num());
    for (int32 G = 0; G < Clusters.Num(); ++G)
        for (int32 Id : Clusters[G].Members)
            Result[Id] = G;
    for (int32 Id : Accessories)
    {
        double Best = TNumericLimits<double>::Max();
        const FVector Center = Parts[Id].Box.GetCenter();
        for (int32 G = 0; G < Clusters.Num(); ++G)
            for (int32 Solid : Clusters[G].Members)
            {
                const FBox &Box = Parts[Solid].Box;
                const double Distance = Box.ComputeSquaredDistanceToPoint(Center) +
                                        .035 * FVector::DistSquared(Center, Box.GetCenter());
                if (Distance < Best)
                {
                    Best = Distance;
                    Result[Id] = G;
                }
            }
    }
    Report = FText::FromString(FString::Printf(TEXT("%d 个部件，建议分为 %d 组。"), Parts.Num(), Clusters.Num()));
    return Result;
}

UGroveFracturePattern *UGroveFractureTools::BakeAssembly(UStaticMesh *Model, const FString &PackageName,
    const TArray<int32> &Groups, FText &Report, const TArray<float> &RelativeDensities)
{
    using namespace GroveFractureBuild;
    using namespace UE::Geometry;
    auto Fail = [&](const FString &Why) -> UGroveFracturePattern * {
        Report = FText::FromString(Why);
        return nullptr;
    };
    if (!IsInGameThread() || !IsValid(Model))
        return Fail(TEXT("请在编辑器主线程选择静态网格。"));
    TStrongObjectPtr<UStaticMesh> HoldModel(Model);
    if (!Available(PackageName))
        return Fail(TEXT("请选择可写位置和未使用的资产名。已有资产不会被覆盖。"));
    int32 Count = 0;
    for (int32 G : Groups)
    {
        if (G < 0 || G >= 48)
            return Fail(TEXT("组号应在 0 到 47 之间。"));
        Count = FMath::Max(Count, G + 1);
    }
    if (Count < 2 || Count > Groups.Num())
        return Fail(TEXT("至少拆为两组。组号从零开始连续编号。"));
    if ((!RelativeDensities.IsEmpty() && RelativeDensities.Num() != Count) ||
        RelativeDensities.ContainsByPredicate([](float D) { return !FMath::IsFinite(D) || D < .05f || D > 20.f; }))
        return Fail(TEXT("可不填相对密度，或为每一组各填一个 0.05 到 20 之间的值。"));
    FScopedSlowTask Progress(Count + 2, FText::FromString(TEXT("按原有接缝拆分装配件")));
    if (!FApp::IsUnattended() && !PackageName.IsEmpty())
        Progress.MakeDialogDelayed(.35f, true);
    Progress.EnterProgressFrame();
    FSource Input;
    if (!Input.Read(Model, Report))
        return nullptr;
    auto &Surface = Input.Surface;
    const auto Components = Shells(Surface);
    if (Groups.Num() != Components.Num())
        return Fail(FString::Printf(TEXT("LOD0 有 %d 个连通部件，请按 Assembly Bounds 的顺序逐一指定组号。"),
                                    Components.Num()));
    FMetadata Meta;
    Meta.Shells = Components.Num();
    Meta.Exterior = Input.Materials.Num();
    TArray<FPiece> Result;
    Result.SetNum(Count);
    TArray<int32> PerTriangle;
    PerTriangle.Init(INDEX_NONE, Surface.MaxTriangleID());
    for (int32 I = 0; I < Components.Num(); ++I)
    {
        const auto &Shell = Components[I];
        if (!Shell.AddMass(Surface, Result[Groups[I]]))
            ++Meta.Open;
        for (int32 Tri : Shell.Triangles)
            PerTriangle[Tri] = Groups[I];
    }
    TArray<TUniquePtr<FDynamicMesh3>> Pieces;
    if (!FDynamicMeshEditor::SplitMesh(&Surface, Pieces, false, [&](int32 Tri) { return PerTriangle[Tri]; },
                                       INDEX_NONE, nullptr, true) || Pieces.Num() != Count)
        return Fail(TEXT("无法拆分，请检查组号是否连续，每组至少包含一个实体。"));
    int32 Triangles = 0;
    for (int32 G = 0; G < Count; ++G)
    {
        if (Progress.ShouldCancel())
            return Fail(TEXT("已取消。没有新建资产。"));
        Progress.EnterProgressFrame();
        auto &Part = Result[G];
        if (Part.VolumeCm3 <= UE_SMALL_NUMBER)
            return Fail(FString::Printf(TEXT("组 %d 没有封闭实体，请附到带体积的组上。"), G));
        Part.Centroid /= Part.VolumeCm3;
        if (!RelativeDensities.IsEmpty())
            Part.Density = RelativeDensities[G];
        if (!Pieces[G] || !Contacts(*Pieces[G], Part))
            return Fail(FString::Printf(TEXT("组 %d 的体积或重心无效。"), G));
        if (!Input.Describe(*Pieces[G], Part, Report))
            return nullptr;
        Triangles += Part.Description.Triangles().Num();
    }
    if (Triangles != Surface.TriangleCount())
        return Fail(TEXT("拆分前后面数不一致，未生成资产。"));
    if (Progress.ShouldCancel() || !Available(PackageName))
        return Fail(TEXT("已中止，未改动已有资产。"));
    Progress.EnterProgressFrame();
    auto *Pattern = Input.Publish(Model, PackageName, Result, Meta, Report);
    if (Pattern)
        Report = FText::FromString(FString::Printf(TEXT("%d 个连通部件 · %d 组 · %d 个无体积附件 · 保留 %d 个三角面"),
                                                  Meta.Shells, Count, Meta.Open, Triangles));
    return Pattern;
}
