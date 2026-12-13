#include "Interaction/Interaction.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

DEFINE_LOG_CATEGORY_STATIC(LogGroveInteraction, Log, All);

namespace GroveTags
{
UE_DEFINE_GAMEPLAY_TAG(FireImpact, "Grove.Input.FireImpact");
UE_DEFINE_GAMEPLAY_TAG(Water, "Grove.Input.Water");
UE_DEFINE_GAMEPLAY_TAG(Ice, "Grove.Input.Ice");
UE_DEFINE_GAMEPLAY_TAG(Landed, "Grove.Input.Landed");
UE_DEFINE_GAMEPLAY_TAG(Heat, "Grove.Input.Heat");
UE_DEFINE_GAMEPLAY_TAG(Frozen, "Grove.State.Frozen");
UE_DEFINE_GAMEPLAY_TAG(Falling, "Grove.State.Falling");
UE_DEFINE_GAMEPLAY_TAG(Zone, "Grove.State.Zone");
UE_DEFINE_GAMEPLAY_TAG(Restoring, "Grove.State.Restoring");
UE_DEFINE_GAMEPLAY_TAG(Durability, "Grove.Attribute.Durability");
UE_DEFINE_GAMEPLAY_TAG(Temperature, "Grove.Attribute.Temperature");
UE_DEFINE_GAMEPLAY_TAG(Fire, "Grove.Input.Fire");
UE_DEFINE_GAMEPLAY_TAG(Impact, "Grove.Input.Impact");
UE_DEFINE_GAMEPLAY_TAG(BurnEnded, "Grove.Input.BurnEnded");
UE_DEFINE_GAMEPLAY_TAG(Burning, "Grove.State.Burning");
UE_DEFINE_GAMEPLAY_TAG(Fallen, "Grove.State.Fallen");
UE_DEFINE_GAMEPLAY_TAG(Broken, "Grove.State.Broken");
} // namespace GroveTags

bool UInteractionSubsystem::DoesSupportWorldType(EWorldType::Type Type) const
{
    return Type == EWorldType::Game || Type == EWorldType::PIE;
}

TStatId UInteractionSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UInteractionSubsystem, STATGROUP_Tickables);
}

void UInteractionSubsystem::Deinitialize()
{
    CanAdvance.Unbind();
    Active.Empty();
    Components.Empty();
    SurfaceOwners.Empty();
    History.Empty();
    Endpoints.Empty();
    Queue.Empty();
    Timers.Empty();
    Head = 0;
    Super::Deinitialize();
}

bool UInteractionSubsystem::Running() const
{
    return IsInitialized() && (!CanAdvance.IsBound() || CanAdvance.Execute());
}

int32 UInteractionSubsystem::Register(USceneComponent *Position, EInteractionGroup Group,
                                      FInteractionReceiver Receiver)
{
    if (!IsValid(Position) || Position->GetWorld() != GetWorld() || !Receiver.IsBound())
        return 0;
    Endpoints.Add(++LastHandle, FEndpoint{Position, Group, MoveTemp(Receiver)});
    return LastHandle;
}

void UInteractionSubsystem::Unregister(int32 Handle)
{
    Endpoints.Remove(Handle);
    Components.Remove(Handle);
    for (int32 i = Head; i < Queue.Num(); ++i)
        if (Queue[i].Event.Source == Handle)
            Queue[i].Event.Target = 0;
    Timers.RemoveAll([Handle](const FMessage &M) { return M.Event.Target == Handle || M.Event.Source == Handle; });
    // Queued messages will miss this handle. A reset always allocates a fresh one.
}

FInteractionPath UInteractionSubsystem::NewChain()
{
    auto Path = MakeShared<FInteractionChain>();
    Path->World = GetWorld();
    Path->Id = ++LastChain;
    return Path;
}

void UInteractionSubsystem::Send(int32 Source, int32 Target, FGameplayTag Tag, float Strength, FVector Direction,
                                 FInteractionPath Path, float Delay, const FInteractionEvent *Geometry)
{
    if (!Running() || !Endpoints.Contains(Target) || !Tag.IsValid() || !FMath::IsFinite(Strength) || Strength <= 0 ||
        Direction.ContainsNaN() || !FMath::IsFinite(Delay))
        return;
    if (!Path)
        Path = NewChain();
    if (Path->World != GetWorld() || Pending() >= 16384 || Path->Limits->Events >= 8192)
    {
        ++Dropped;
        return;
    }
    bool bVisited = false;
    Path->Seen.Add(TPair<int32, FGameplayTag>(Target, Tag), &bVisited);
    if (bVisited)
        return;
    auto &M = (Delay > 0 ? Timers : Queue).AddDefaulted_GetRef();
    ++Path->Limits->Events;
    Peak = FMath::Max(Peak, Pending());
    M.Due = Clock + Delay;
    M.Event.EventId = ++LastEvent;
    M.Event.ParentId = Path->Parent.EventId;
    M.Event.Pulse = Path->Pulse;
    M.Event.Context = Geometry ? Geometry->Context : Path->Parent.Context;
    if (auto *Point = Endpoints.FindChecked(Target).Position.Get())
        M.Event.Hit = M.Event.Start = Point->GetComponentLocation();
    if (Geometry)
    {
        M.Event.HasContact=Geometry->HasContact;
        M.Event.Normal=Geometry->Normal;
        M.Event.Hit = Geometry->Hit;
        M.Event.Start = Geometry->Start;
    }
    M.Event.Source = Source;
    M.Event.Target = Target;
    M.Event.Direction = Direction;
    M.Event.Strength = Strength;
    M.Event.Type = Tag;
    M.Event.ChainId = Path->Id;
    M.Path = MoveTemp(Path);
    if (Delay <= 0 && !bDispatching)
        Drain();
}

void UInteractionSubsystem::Sweep(int32 Source, EInteractionGroup Mask, FVector Start, FVector End, float Radius,
                                  FGameplayTag Tag, float Strength, FVector Direction, FInteractionPath Path,
                                  const FInteractionEvent *Geometry)
{
    if (!Running() || Radius <= 0 || !FMath::IsFinite(Radius))
        return;
    if (!Path)
        Path = NewChain();
    if (Start.ContainsNaN() || End.ContainsNaN())
        return;
    FInteractionEvent Shape;
    Shape.Start = Start;
    Shape.Hit = End;
    Shape.Context = Geometry ? Geometry->Context : Path->Parent.Context;
    Start.Z = End.Z = 0;
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(GIS_SpatialQuery);
        // Freeze membership for this pulse. Receivers can unregister or issue new sweeps.
        TGuardValue<bool> Guard(bDispatching, true);
        for (const auto &Pair : Endpoints)
        {
            if (Pair.Key == Source || !(uint8(Pair.Value.Group) & uint8(Mask)))
                continue;
            const auto *Body = Pair.Value.Position.Get();
            if (!Body)
                continue;
            FVector Point = Body->GetComponentLocation();
            Point.Z = 0;
            const FVector Near = Start.Equals(End) ? Start : FMath::ClosestPointOnSegment(Point, Start, End);
            if (FVector::DistSquared(Point, Near) > FMath::Square(double(Radius)))
                continue;
            Send(Source, Pair.Key, Tag, Strength, Direction.IsNearlyZero() ? Point - Near : Direction, Path, 0,
                 &Shape);
        }
    }
    if (!bDispatching)
        Drain();
}

void UInteractionSubsystem::Drain()
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GIS_Drain);
    TGuardValue<bool> Guard(bDispatching, true);
    if (BudgetFrame != GFrameCounter)
    {
        BudgetFrame = GFrameCounter;
        Remaining = MaxEventsPerFrame;
    }
    while (Head < Queue.Num() && Remaining > 0 && Running())
    {
        --Remaining;
        // Both containers can grow or shrink inside a native or Blueprint callback.
        FMessage M = MoveTemp(Queue[Head++]);
        const auto *Endpoint = Endpoints.Find(M.Event.Target);
        if (!Endpoint || !Endpoint->Position.IsValid() || !Endpoint->Receiver.IsBound())
            continue;
        FInteractionReceiver Receiver = Endpoint->Receiver;
        UE_LOG(LogGroveInteraction, Verbose, TEXT("chain=%lld %d -> %d [%s] %s strength=%.1f"), M.Event.ChainId,
               M.Event.Source, M.Event.Target, *Endpoint->Position->GetName(), *M.Event.Type.ToString(),
               M.Event.Strength);
        ++Delivered;
        if (Tracing)
        {
            if (History.Num() >= 1024)
                History.RemoveAt(0, 128, EAllowShrinking::No);
            int32 Depth = 0;
            for (int32 i = History.Num() - 1; i >= 0 && M.Event.ParentId; --i)
                if (History[i].Event.EventId == M.Event.ParentId)
                {
                    Depth = History[i].Depth + 1;
                    break;
                }
            History.Add({M.Event,
                         Endpoint->Position->GetComponentLocation(),
                         GetNameSafe(Endpoint->Position->GetOwner()),
                         {},
                         Depth});
        }
        TGuardValue<FInteractionEvent> Scope(M.Path->Parent, M.Event);
        Receiver.Execute(M.Event, M.Path);
    }
    if (Head == Queue.Num())
    {
        Queue.Reset();
        Head = 0;
    }
    else if (Head >= 1024 && Head >= Queue.Num() / 2)
    {
        Queue.RemoveAt(0, Head, EAllowShrinking::No);
        Head = 0;
    }
}

void UInteractionSubsystem::Tick(float Dt)
{
    if (!Running())
        return;
    Clock += Dt;
    if (!Active.IsEmpty())
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(GIS_Active);
        TGuardValue<bool> Guard(bDispatching, true);
        // New actions enter next frame. Never retain a pointer into Active during a callback.
        for (int32 i = Active.Num() - 1; i >= 0; --i)
        {
            auto *C = Active[i].Get();
            if (!C || !C->Advance(Dt))
                Active.RemoveAtSwap(i, 1, EAllowShrinking::No);
        }
    }
    Timers.RemoveAll([this](const FMessage &M) {
        if (M.Due > Clock)
            return false;
        Queue.Add(M);
        return true;
    });
    if (!bDispatching && Head < Queue.Num())
        Drain();
}

void UInteractionSubsystem::Watch(UInteractionComponent *C)
{
    Active.AddUnique(C);
}

FInteractionPath UInteractionSubsystem::NextPulse(const FInteractionPath &Path, const FInteractionEvent &Parent)
{
    auto P = MakeShared<FInteractionChain>();
    P->World = GetWorld();
    P->Id = Path->Id;
    P->Limits = Path->Limits;
    P->Pulse = ++P->Limits->Pulses;
    P->Parent = Parent;
    return P;
}

AActor *UInteractionSubsystem::ResolveActor(int32 Id) const
{
    auto *E = Endpoints.Find(Id);
    return E && E->Position.IsValid() ? E->Position->GetOwner() : nullptr;
}

void UInteractionSubsystem::Note(const FInteractionEvent &E, const FString &Result)
{
    if (!Tracing)
        return;
    for (int32 i = History.Num() - 1; i >= 0; --i)
        if (History[i].Event.EventId == E.EventId)
        {
            History[i].Result += TEXT("  ") + Result;
            return;
        }
}
