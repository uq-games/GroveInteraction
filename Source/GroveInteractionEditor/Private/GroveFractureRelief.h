#pragma once

#include "CoreMinimal.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAABBTree3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Voronoi/Voronoi.h"

namespace GroveFractureBuild
{
using namespace UE::Geometry;

// The two cells on a break must generate exactly the same surface with opposite winding.
// Sample one object-space displacement field on identical face fans. Edges are subdivided
// once per level per cell, including at junctions shared by three or more pieces.
struct FFractureRelief
{
    struct FFacet
    {
        FVector P[3];
    };

    FFractureRelief(double Scale, const FBox &Box, int32 Seed, int32 Amount)
        : Length(Scale), Centre(Box.GetCenter()), Extent(Box.GetExtent()), Height(Scale * .00079 * double(Amount))
    {
        FRandomStream Stream(Seed);
        Offset = Stream.VRand() * 23.;
    }

    FVector Warp(FVector P) const
    {
        const FVector Q = (P - Centre) / Length + Offset;
        // Ridges and smaller off-axis perturbations. Keep coordinates local for imported meshes
        // whose modelling pivot is far away. No cell ID, normal or face index enters this field.
        auto Fold = [](double X, double Y, double Z) {
            const double Band = FMath::Sin(4.6 * X + 2.1 * Y - 1.7 * Z);
            return .74 * Band + .36 * FMath::Abs(FMath::Sin(9.1 * Z + 3.3 * X - 5.2 * Y)) -
                   .18 + .17 * FMath::Sin(13.3 * Y - 5.8 * X + 2.4 * Z);
        };
        // Anchor the exterior of the padded volume. A sliver near a box corner
        // must not be bent back onto its neighbours outside the input solid.
        const double Depth = (Extent - (P - Centre).GetAbs()).GetMin();
        const double Snap = FMath::Max(1.e-9, Extent.GetMax() * 1.e-10);
        if (Depth < Snap)
        {
            // Voronoi's floating point output can differ by a few ulps on the same wall.
            // Make its coordinate bit-identical: otherwise the cross product of two almost
            // parallel wall normals is a spurious SAT axis even for widely separated triangles.
            for (int32 I = 0; I < 3; ++I)
                if (FMath::Abs(P[I] - Centre[I]) >= Extent[I] - Snap)
                    P[I] = Centre[I] + (P[I] >= Centre[I] ? Extent[I] : -Extent[I]);
            return P;
        }
        double Weight = FMath::SmoothStep(0., .19 * Length, Depth);
        for (const FBox &Pinned : Damping)
        {
            // Apply any correction to the *field*, never a single triangle or a single cell.
            const double Distance = FMath::Sqrt(Pinned.ComputeSquaredDistanceToPoint(P));
            Weight = FMath::Min(Weight, FMath::SmoothStep(0., .46 * Length, Distance));
        }
        return P + (Height * Weight) * FVector(Fold(Q.Y, Q.Z, Q.X), Fold(Q.Z, Q.X, Q.Y), Fold(Q.X, Q.Y, Q.Z));
    }

    bool Pair(int32 Cell, int32 Other, TArray<FFacet> &&Facets)
    {
        if (Other < 0)
            return true; // Outside the padded box.
        if (Cell < Other)
        {
            const FIntPoint Key(Cell, Other);
            if (Pending.Contains(Key))
                return false;
            Pending.Add(Key, MoveTemp(Facets));
            return true;
        }
        TArray<FFacet> Opposite;
        if (!Pending.RemoveAndCopyValue(FIntPoint(Other, Cell), Opposite) || Facets.Num() != Opposite.Num())
            return false;
        constexpr double Tolerance = .0001; // cm, before intersection with the source surface
        for (const auto &Facet : Facets)
        {
            const int32 Match = Opposite.IndexOfByPredicate([&](const FFacet &B) {
                for (int32 J = 0; J < 3; ++J)
                {
                    if (!Facet.P[0].Equals(B.P[J], Tolerance))
                        continue;
                    const double Error = FMath::Max3(FVector::Distance(Facet.P[0], B.P[J]),
                        FVector::Distance(Facet.P[1], B.P[(J + 2) % 3]),
                        FVector::Distance(Facet.P[2], B.P[(J + 1) % 3]));
                    if (Error <= Tolerance)
                    {
                        MaxError = FMath::Max(MaxError, Error);
                        return true;
                    }
                }
                return false;
            });
            if (Match == INDEX_NONE)
                return false;
            Opposite.RemoveAtSwap(Match, 1, EAllowShrinking::No);
        }
        ++Pairs;
        return true;
    }

    // The fast triangle filter may use only edge cross products for nearly coplanar
    // pairs, even when their supporting normals differ solely by floating point error.
    // An in-plane separating axis proves disjointness. Test the projections locally
    // to preserve accuracy for large pivots. Ambiguous pairs are rejected.
    static bool HasSeparatingAxis(const FTriangle3d &A, const FTriangle3d &B)
    {
        const FVector N = (A.V[1] - A.V[0]).Cross(A.V[2] - A.V[0]);
        for (int32 I = 0; I < 3; ++I)
        {
            const FVector Axis = N.Cross(A.V[(I + 1) % 3] - A.V[I]).GetSafeNormal();
            const double Last = Axis.Dot(A.V[(I + 2) % 3] - A.V[I]);
            const double X = Axis.Dot(B.V[0] - A.V[I]), Y = Axis.Dot(B.V[1] - A.V[I]), Z = Axis.Dot(B.V[2] - A.V[I]);
            if (FMath::Min3(X, Y, Z) > FMath::Max(Last, 0.) + 1.e-8 ||
                FMath::Max3(X, Y, Z) < FMath::Min(Last, 0.) - 1.e-8)
                return true;
        }
        return false;
    }

    static bool Folded(const FDynamicMesh3 &Mesh, TArray<FBox> *Trouble = nullptr)
    {
        FDynamicMeshAABBTree3 BVH(&Mesh);
        if (!BVH.TestSelfIntersection())
            return false;
        bool Hit = false;
        BVH.FindAllSelfIntersections(true, {}, [&](FIntrTriangle3Triangle3d &Intr) {
            const auto &A = Intr.GetTriangle0(), &B = Intr.GetTriangle1();
            if ((!Hit || (Trouble && Trouble->Num() < 64)) && FIntrTriangle3Triangle3d::Intersects(A, B) &&
                !HasSeparatingAxis(A, B) && !HasSeparatingAxis(B, A))
            {
                Hit = true;
                if (Trouble)
                {
                    FBox Box(ForceInit);
                    for (int32 J = 0; J < 3; ++J)
                    {
                        Box += A.V[J];
                        Box += B.V[J];
                    }
                    Trouble->Add(Box);
                }
            }
            return false; // Only the predicate is needed. Do not construct intersection curves.
        });
        return Hit;
    }

    bool Tessellate(int32 Index, const FVoronoiCellInfo &Cell, FVector Site, int32 Slot, int32 Channels,
                    FDynamicMesh3 &Out)
    {
        Out.EnableTriangleGroups();
        Out.EnableAttributes();
        auto *Layers = Out.Attributes();
        Layers->SetNumUVLayers(FMath::Max(Channels, 1));
        Layers->EnableMaterialID();
        TArray<FVector> Raw;
        TMap<FIntPoint, int32> Midpoints;
        auto Add = [&](FVector P) {
            Raw.Add(P);
            return Out.AppendVertex(Warp(P));
        };
        for (const auto &Point : Cell.Vertices)
        {
            if (Point.ContainsNaN())
                return false;
            Add(Point);
        }
        auto Mid = [&](int32 A, int32 B) {
            const FIntPoint Edge(FMath::Min(A, B), FMath::Max(A, B));
            if (const auto *Existing = Midpoints.Find(Edge))
                return *Existing;
            const int32 V = Add((Raw[A] + Raw[B]) * .5);
            Midpoints.Add(Edge, V);
            return V;
        };

        int32 Face = 0, K = 0;
        while (K < Cell.Faces.Num())
        {
            const int32 Count = Cell.Faces[K++];
            if (Count < 3 || Count > Cell.Faces.Num() - K || !Cell.Neighbors.IsValidIndex(Face))
                return false;
            FVector Sum = FVector::ZeroVector;
            for (int32 I = 0; I < Count; ++I)
            {
                if (!Cell.Vertices.IsValidIndex(Cell.Faces[K + I]))
                    return false;
                Sum += Raw[Cell.Faces[K + I]];
            }
            const int32 CentreID = Add(Sum / double(Count));
            const int32 Group = Out.AllocateTriangleGroup();
            TArray<FFacet> Facets;
            FVector U = FVector::ZeroVector, V = FVector::ZeroVector;
            auto Emit = [&](auto &&Self, int32 A, int32 B, int32 C, int32 Level) -> bool {
                if (Level > 0)
                {
                    const int32 AB = Mid(A, B), BC = Mid(B, C), CA = Mid(C, A);
                    return Self(Self, A, AB, CA, Level - 1) && Self(Self, AB, B, BC, Level - 1) &&
                           Self(Self, CA, BC, C, Level - 1) && Self(Self, AB, BC, CA, Level - 1);
                }
                const FIndex3i Triangle(A, B, C);
                const int32 ID = Out.AppendTriangle(Triangle, Group);
                if (ID < 0)
                    return false;
                Facets.Add(FFacet{{Out.GetVertex(A), Out.GetVertex(B), Out.GetVertex(C)}});
                Layers->GetMaterialID()->SetValue(ID, Slot);
                const FVector3f Normal(Out.GetTriNormal(ID));
                FIndex3i Corners;
                for (int32 I = 0; I < 3; ++I)
                    Corners[I] = Layers->PrimaryNormals()->AppendElement(Normal);
                Layers->PrimaryNormals()->SetTriangle(ID, Corners);
                for (int32 L = 0; L < Layers->NumUVLayers(); ++L)
                {
                    auto *UV = Layers->GetUVLayer(L);
                    for (int32 I = 0; I < 3; ++I)
                    {
                        const FVector P = Raw[Triangle[I]] * .01;
                        Corners[I] = UV->AppendElement(FVector2f(P.Dot(U), P.Dot(V)));
                    }
                    UV->SetTriangle(ID, Corners);
                }
                return true;
            };
            for (int32 I = 0; I < Count; ++I)
            {
                int32 B = Cell.Faces[K + I], C = Cell.Faces[K + (I + 1) % Count];
                const FVector A = Raw[CentreID];
                FVector Normal = (Raw[C] - A).Cross(Raw[B] - A);
                if (Normal.Dot(A - Site) < 0)
                {
                    Swap(B, C);
                    Normal = -Normal;
                }
                if (I == 0)
                    Normal.GetSafeNormal().FindBestAxisVectors(U, V);
                if (!Emit(Emit, CentreID, B, C, 2))
                    return false;
            }
            if (!Pair(Index, Cell.Neighbors[Face++], MoveTemp(Facets)))
            {
                UE_LOG(LogTemp, Display, TEXT("GIS_RELIEF_MISMATCH cell=%d face=%d"), Index, Face - 1);
                return false;
            }
            K += Count;
        }
        if (Face != Cell.Neighbors.Num() || !Out.IsClosed())
            return false;
        return true;
    }

    int32 Pairs = 0;
    double MaxError = 0;
    TMap<FIntPoint, TArray<FFacet>> Pending;
    int32 RegionCount() const { return Damping.Num(); }

    // All partitions have to agree on the same deformation. If a very thin wedge
    // folds, attenuate only its neighbourhood, then rebuild and verify *both* sides.
    // Work and memory are bounded, and all four rounds precede the first boolean.
    bool Prepare(TConstArrayView<FVoronoiCellInfo> Cells, TConstArrayView<FVector> Sites,
                 int32 Slot, int32 Channels, TArray<FDynamicMesh3> &Out, TFunctionRef<bool()> Cancelled)
    {
        if (Cells.Num() != Sites.Num())
            return false;
        for (int32 Round = 0; Round < 4; ++Round)
        {
            Pending.Reset();
            Pairs = 0;
            MaxError = 0;
            TArray<FBox> Trouble;
            Out.Reset();
            Out.Reserve(Cells.Num());
            bool Fold = false;
            for (int32 I = 0; I < Cells.Num(); ++I)
            {
                FDynamicMesh3 &Cell = Out.AddDefaulted_GetRef();
                if (Cancelled() || !Tessellate(I, Cells[I], Sites[I], Slot, Channels, Cell))
                    return false;
                Fold |= Folded(Cell, &Trouble);
            }
            if (!Fold)
                return Pending.IsEmpty() && Pairs >= Sites.Num() - 1;
            if (Trouble.IsEmpty() || Round == 3)
                return false;
            for (auto Box : Trouble)
            {
                // Cover the original coordinates of both triangles, including their maximum offset.
                Box = Box.ExpandBy(1.4 * Height);
                if (Damping.Num() < 64 && !Damping.ContainsByPredicate([&](const FBox &B) { return B.IsInside(Box); }))
                    Damping.Add(Box);
            }
            UE_LOG(LogTemp, Display, TEXT("GIS_RELIEF_RETRY pass=%d regions=%d"), Round + 1, Damping.Num());
        }
        return false;
    }
private:
    TArray<FBox> Damping;
    double Length;
    FVector Centre;
    FVector Extent;
    double Height;
    FVector Offset;
};
} // namespace GroveFractureBuild
