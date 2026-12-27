#pragma once

#include "CoreMinimal.h"
#include "InstanceDataTypes.h"
#include "UObject/ObjectKey.h"
#include "GroveFrostRenderer.generated.h"

class UStaticMeshComponent;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UTexture2D;
class UGroveFrostRenderer;

struct FGroveFrostKey
{
    FObjectKey Model;
    FObjectKey Material;
    FObjectKey Pattern;
    FIntVector Cell;

    bool operator==(const FGroveFrostKey &B) const
    {
        return Model == B.Model && Material == B.Material && Pattern == B.Pattern && Cell == B.Cell;
    }
    friend uint32 GetTypeHash(const FGroveFrostKey &K)
    {
        return HashCombineFast(HashCombineFast(GetTypeHash(K.Model), GetTypeHash(K.Cell)),
                               HashCombineFast(GetTypeHash(K.Material), GetTypeHash(K.Pattern)));
    }
};

struct FGroveFrostPage
{
    TWeakObjectPtr<UInstancedStaticMeshComponent> Mesh;
    TWeakObjectPtr<UMaterialInstanceDynamic> Material;
    double Advanced = -1.;
    float Phase = 0.f;
    bool Timed = false;
};

// The engine's persistent ID survives dense index changes on removal.
// No UObject is owned by this handle. The registry is local to its game world.
struct FGroveFrostSlot
{
    static constexpr int32 Coverage = 15;
    static constexpr int32 Width = 18;
    static constexpr double Interval = 128.;
    TSharedPtr<FGroveFrostPage> Page;
    FGroveFrostKey Key;
    FPrimitiveInstanceId Id;
    TWeakObjectPtr<UInstancedStaticMeshComponent> Mesh;
    TWeakObjectPtr<UGroveFrostRenderer> Registry;
    FTransform Transform = FTransform::Identity;
    float Last[Width] = {};
    double At = 0;
    bool HasData = false;

    int32 Index() const;
    void Release();
    bool Write(float (&Data)[Width], double Now, int32 &ClockWrites);
};

UCLASS(Transient)
class UGroveFrostRenderer final : public UObject
{
    GENERATED_BODY()
  public:
    bool Bind(TSharedPtr<FGroveFrostSlot> &Slot, UStaticMeshComponent &Target,
              UMaterialInterface *Material, UTexture2D *Pattern);
    void Retire(const FGroveFrostKey &Key, UInstancedStaticMeshComponent *Component);
    void Clear();
    int32 Count() const { return Owned.Num(); }

  private:
    UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Owned;
    TMap<FGroveFrostKey, TSharedPtr<FGroveFrostPage>> Groups;
};
