#pragma once

#include "Interaction/PresentationPlayer.h"

// Allocated only by model-specific fracture clips. Scene objects are held by the player, never by this path.
struct FGrovePiecePath
{
    FGrovePiecePath(UGroveFracturePattern *Source, int32 PieceIndex, float ExplosionStrength = 0.f)
        : Pattern(Source), Index(PieceIndex), Blast(ExplosionStrength) {}
    static void Plan(TArrayView<FGroveClip> Pieces, UStaticMeshComponent *Target);
    static bool BindImpact(FGroveClip &Cue, TConstArrayView<FGroveClip> Clips);
    bool BindSurface(UStaticMeshComponent &Part);
    void UpdateSurface(UStaticMeshComponent &Part, const FGroveClip &Clip);
    UStaticMesh *Prepare(FGroveClip &Clip, UStaticMeshComponent *Target);
    FTransform Pose(const FGroveClip &Clip, const FTransform &Current) const;
    double ContactTime(const FGroveClip &Clip) const;
    FVector ContactPoint() const { return FirstGround; }
    FVector ContactNormal() const { return Normal; }
    double ContactWeight() const { return Footprint; }
    int32 ExteriorSlots() const { return Pattern.IsValid() ? Pattern->ExteriorSlots : 0; }
    TWeakObjectPtr<UMaterialInstanceDynamic> Coating;

  private:
    friend struct FGroveContactShade;
    void Launch(FGroveClip &Clip, const UStaticMeshComponent &Target, const FGroveFragment &Data, double MeanVolume = 0);
    void FindTerrain(const FGroveClip &Clip, const UStaticMeshComponent &Target);
    static void FindNeighbors(TConstArrayView<FGroveClip> Pieces, const UStaticMeshComponent &Target,
                              TArray<struct FGroveObstacle> &Neighbors);
    static void Relax(TArrayView<FGroveClip> Pieces, TConstArrayView<struct FGroveFootprint> Hulls,
                      TConstArrayView<struct FGroveObstacle> Neighbors, int32 Passes);
    double RestFace(const FGroveFragment &Data, const FVector &Normal, FQuat &Align) const;
    TWeakObjectPtr<UGroveFracturePattern> Pattern;
    int32 Index;
    float Blast;
    int32 HeatSlot = INDEX_NONE;
    FVector4f LastSurface{0, 0, 0, 0};
    FTransform Home;
    FVector Pivot{}, Axis{}, Travel{};
    FQuat Settle = FQuat::Identity;
    FVector Plane = FVector::ZeroVector, Normal = FVector::UpVector;
    TWeakObjectPtr<class UPrimitiveComponent> GroundSource;
    bool Planned = false, UseFit = false;
    FVector Touch{}, Skip{};
    FVector FirstGround{};
    double Response = 1, Gravity = 980;
    double Footprint = 0, InverseMass = 1;
    double SupportLift = 0;
    double Angle = 0, Size = 1, Flight = 0, Delay = 0;
};
