#include "Interaction/Presentation.h"
#include "Interaction/Interaction.h"
#include "Serialization/CustomVersion.h"

namespace
{
const FGuid AppearanceId(0x51af463b, 0x82bc440a, 0xbdbcf678, 0x3715df94);
FCustomVersionRegistration AppearanceVersion(AppearanceId, 1, TEXT("GroveAppearance"));
} // namespace
void UInteractionBehavior::Serialize(FArchive &Ar)
{
#if WITH_EDITOR
    if (Ar.IsLoading() && !HasAnyFlags(RF_ClassDefaultObject) && !Ar.IsTransacting() &&
        GetOuter() && GetOuter()->IsA<UInteractionDefinition>())
        SetFlags(RF_Transactional);
#endif
    Ar.UsingCustomVersion(AppearanceId);
    Super::Serialize(Ar);
    if (Ar.IsLoading() && Ar.IsPersistent() && Ar.CustomVer(AppearanceId) < 1 && !HasAnyFlags(RF_ClassDefaultObject))
        Presentation = EGrovePresentation::Legacy;
}
FString GroveLook::Type(const UInteractionBehavior *B)
{
    if (!B)
        return {};
    if (B->IsA<UFreezeBehavior>())
        return TEXT("Freeze");
    if (B->IsA<UBurnBehavior>())
        return TEXT("Burn");
    if (B->IsA<UExplodeBehavior>())
        return TEXT("Explode");
    if (B->IsA<UBreakBehavior>())
        return TEXT("Break");
    if (B->IsA<UCollapseBehavior>())
        return TEXT("Collapse");
    if (B->IsA<UImpactBehavior>())
        return TEXT("Impact");
    if (B->IsA<UAreaEffectBehavior>())
        return TEXT("AreaEffect");
    if (B->IsA<UPushBehavior>())
        return TEXT("Push");
    if (B->IsA<UExtinguishBehavior>())
        return TEXT("Extinguish");
    if (B->IsA<URegenerateBehavior>())
        return TEXT("Regenerate");
    return {};
}
FString GroveLook::ProfilePath(const FString &Name)
{
    return TEXT("/GroveInteraction/Presentation/Profiles/DA_IP_") + Name;
}
FString GroveLook::PresetPath(const FString &Name)
{
    return TEXT("/GroveInteraction/Presets/DA_") + Name;
}
UInteractionPresentationDefinition *GroveLook::Profile(const UInteractionBehavior *B)
{
    if (!B || B->Presentation == EGrovePresentation::Silent || B->Presentation == EGrovePresentation::Legacy)
        return nullptr;
    if (B->Style || B->Presentation == EGrovePresentation::Custom)
        return B->Style;
    auto N = Type(B);
    return N.IsEmpty() ? nullptr
                       : LoadObject<UInteractionPresentationDefinition>(nullptr, *ProfilePath(N), nullptr, LOAD_NoWarn);
}
FString UInteractionPresentationDefinition::Diagnose() const
{
    TSet<FName> Ids;
    if (Tracks.IsEmpty())
        return TEXT("没有轨道，请指定表现资产");
    for (auto &T : Tracks)
    {
        if (T.TrackId.IsNone() || Ids.Contains(T.TrackId))
            return T.TrackId.ToString() + TEXT(" 轨道名称缺失或重复");
        Ids.Add(T.TrackId);
        using M = EGroveModule;
        if (!FMath::IsFinite(T.Scale) || T.Scale < 0 || T.Count < 1 || T.Count > 64 || !FMath::IsFinite(T.Duration) ||
            T.Duration <= 0 || !FMath::IsFinite(T.Start) || T.Start < 0 || T.Offset.ContainsNaN() ||
            (T.Module == M::Niagara && !T.System) || (T.Module == M::Audio && !T.Sound) ||
            ((T.Module == M::Cluster || T.Module == M::Debris || T.Module == M::Ground) && !T.Mesh) ||
            ((T.Module == M::Surface || T.Module == M::Ground || T.Module == M::Reveal) && !T.Material))
            return T.TrackId.ToString() + TEXT(" 请检查资源类型、数值或时间窗");
    }
    return {};
}
