#pragma once

#include "Engine/VolumeTexture.h"
#include "Interaction/Presentation.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"

namespace GroveFractureBuild
{
// Rasterise only edges shared by an exterior triangle and an interior triangle. Purely internal
// junctions, UV islands and the tessellation of a rough face must not become visible cracks.
struct FSeamBaker
{
    static constexpr double Band = 3.5;
    FBox Bounds{ForceInit};
    FIntVector Dim{0};
    double Voxel = 0.;
    TArray<uint8> Values;
    int32 EdgeCount = 0;
    float Minimum = 1.f;

    bool Init(const FBox &Model, int32 Resolution)
    {
        if (Resolution < 32 || Resolution > 192 || !Model.IsValid || Model.GetSize().ContainsNaN())
            return false;
        Voxel = Model.GetSize().GetMax() / (Resolution - 4);
        if (Voxel <= UE_SMALL_NUMBER)
            return false;
        FVector Half;
        for (int32 I = 0; I < 3; ++I)
        {
            const int32 Need = FMath::CeilToInt(Model.GetSize()[I] / Voxel) + 3;
            Dim[I] = FMath::Clamp((Need + 3) & ~3, 8, Resolution);
            Half[I] = .5 * Voxel * Dim[I];
        }
        Bounds = FBox(Model.GetCenter() - Half, Model.GetCenter() + Half);
        Values.SetNumZeroed(Dim.X * Dim.Y * Dim.Z);
        return true;
    }

    int32 At(int32 X, int32 Y, int32 Z) const { return X + Dim.X * (Y + Dim.Y * Z); }

    void Segment(FVector A, FVector B)
    {
        // Texel centres occur at (i+.5)/size in the material. Traverse small section boxes
        // along long diagonal edges instead of touching the interior of the volume.
        const FVector Delta = B - A;
        const double LengthSq = Delta.SizeSquared();
        if (LengthSq < UE_SMALL_NUMBER)
            return;
        const int32 Steps = FMath::Max(1, FMath::CeilToInt(FMath::Sqrt(LengthSq) / 6.));
        for (int32 I = 0; I < Steps; ++I)
        {
            const FVector P = A + Delta * (double(I) / Steps);
            const FVector Q = A + Delta * (double(I+1) / Steps);
            FIntVector Low, High;
            for (int32 K = 0; K < 3; ++K)
            {
                Low[K] = FMath::Max(0, FMath::CeilToInt(FMath::Min(P[K], Q[K]) - Band));
                High[K] = FMath::Min(Dim[K] - 1, FMath::FloorToInt(FMath::Max(P[K], Q[K]) + Band));
            }
            for (int32 Z = Low.Z; Z <= High.Z; ++Z)
                for (int32 Y = Low.Y; Y <= High.Y; ++Y)
                    for (int32 X = Low.X; X <= High.X; ++X)
                    {
                        const FVector D = FVector(X,Y,Z) - A;
                        const FVector Offset = D - Delta * FMath::Clamp(D.Dot(Delta) / LengthSq, 0., 1.);
                        const double R2 = Offset.SizeSquared();
                        if (R2 >= Band * Band)
                            continue;
                        auto &Pixel = Values[At(X,Y,Z)];
                        Pixel = FMath::Max(Pixel, uint8(FMath::RoundToInt((1. - FMath::Sqrt(R2) / Band) * 255.)));
                    }
        }
        ++EdgeCount;
        // Bound the actual line response after trilinear filtering, including the midspan of long edges.
        for (const double T : {0., .25, .5, .75, 1.})
        {
            const FVector Sample = A + Delta * T;
            const FIntVector Base(FMath::FloorToInt(Sample.X), FMath::FloorToInt(Sample.Y), FMath::FloorToInt(Sample.Z));
            const FVector F = Sample - FVector(Base);
            double Coverage = 0.;
            for (int32 Z = 0; Z < 2; ++Z)
                for (int32 Y = 0; Y < 2; ++Y)
                    for (int32 X = 0; X < 2; ++X)
                        Coverage += (X ? F.X : 1.-F.X) * (Y ? F.Y : 1.-F.Y) * (Z ? F.Z : 1.-F.Z) *
                                    Values[At(Base.X+X, Base.Y+Y, Base.Z+Z)] / 255.;
            Minimum = FMath::Min(Minimum, float(Coverage));
        }
    }

    bool Collect(const FMeshDescription &Part)
    {
        const auto Names = FStaticMeshConstAttributes(Part).GetPolygonGroupMaterialSlotNames();
        static const FName Cap(TEXT("GroveInterior"));
        for (const auto Edge : Part.Edges().GetElementIDs())
        {
            const auto Faces = Part.GetEdgeConnectedTriangleIDs(Edge);
            if (Faces.Num() != 2)
                continue;
            const bool L = Names[Part.GetTrianglePolygonGroup(Faces[0])] == Cap;
            const bool R = Names[Part.GetTrianglePolygonGroup(Faces[1])] == Cap;
            if (L == R)
                continue;
            const auto Ids = Part.GetEdgeVertices(Edge);
            const FVector A = (FVector(Part.GetVertexPosition(Ids[0])) - Bounds.Min) / Voxel - FVector(.5);
            const FVector B = (FVector(Part.GetVertexPosition(Ids[1])) - Bounds.Min) / Voxel - FVector(.5);
            const FBox Safe(FVector(.01), FVector(Dim) - FVector(1.01));
            if (A.ContainsNaN() || B.ContainsNaN() || !Safe.IsInsideOrOn(A) || !Safe.IsInsideOrOn(B))
                return false;
            Segment(A, B);
        }
        return true;
    }

    bool Attach(UGroveFracturePattern *Pattern, FText &Report)
    {
        if (!EdgeCount || Minimum < .70f)
        {
            Report = FText::FromString(TEXT("没有可见断边或边缘采样不连续。可关闭断纹烘焙后重试。"));
            return false;
        }
        const EObjectFlags Flags = Pattern->HasAnyFlags(RF_Transient) ? RF_Transient : RF_Transactional;
        auto *Texture = NewObject<UVolumeTexture>(Pattern, NAME_None, Flags);
        Texture->SRGB = false;
        Texture->CompressionSettings = TC_Grayscale;
        Texture->MipGenSettings = TMGS_NoMipmaps;
        Texture->NeverStream = true;
        Texture->AddressMode = TA_Clamp;
        Texture->Filter = TF_Bilinear;
        if (!Texture->UpdateSourceFromFunction([&](int32 X, int32 Y, int32 Z, void *Out) {
                *static_cast<uint8 *>(Out) = Values[At(X,Y,Z)];
            }, Dim.X, Dim.Y, Dim.Z, TSF_G8))
        {
            Report = FText::FromString(TEXT("断纹体积纹理生成失败。"));
            return false;
        }
        Texture->PostEditChange();
        Pattern->SeamField = Texture;
        Pattern->SeamBounds = Bounds;
        Pattern->SeamGrid = Dim;
        Pattern->SeamEdges = EdgeCount;
        Pattern->MinSeamCoverage = Minimum;
        return true;
    }
};
} // namespace GroveFractureBuild
