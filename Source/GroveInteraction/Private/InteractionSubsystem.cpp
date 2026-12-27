#include "Interaction/Interaction.h"
#include "GroveFrostRenderer.h"
#include "Components/SceneComponent.h"
#include "GroveContactShade.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

DEFINE_LOG_CATEGORY_STATIC(LogGroveInteraction, Log, All);

namespace
{
TAutoConsoleVariable<int32> SpatialIndex(TEXT("gis.SpatialIndex"), 1,
    TEXT("Use the per-world XY grid for local sweeps. 0 runs the linear reference query."));

FIntPoint GridCell(const FVector &P)
{
    // Clamp before converting. Very long segments and world-sized radii take the linear path.
    auto Coord = [](double Axis) {
        return FMath::FloorToInt32(FMath::Clamp(Axis / 256.0, -1.e9, 1.e9));
    };
    return FIntPoint(Coord(P.X), Coord(P.Y));
}
}

namespace GroveTags
{
UE_DEFINE_GAMEPLAY_TAG(FireImpact, "Grove.Input.FireImpact");
UE_DEFINE_GAMEPLAY_TAG(Water, "Grove.Input.Water");
UE_DEFINE_GAMEPLAY_TAG(WaterGround, "Grove.Input.WaterGround");
UE_DEFINE_GAMEPLAY_TAG(Ice, "Grove.Input.Ice");
UE_DEFINE_GAMEPLAY_TAG(Landed, "Grove.Input.Landed");
UE_DEFINE_GAMEPLAY_TAG(Heat, "Grove.Input.Heat");
UE_DEFINE_GAMEPLAY_TAG(Frozen, "Grove.State.Frozen");
UE_DEFINE_GAMEPLAY_TAG(Brittle, "Grove.State.Brittle");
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
    FGroveContactShade::Maintain(*this, true);
    CanAdvance.Unbind();
    Active.Empty();
    Watching.Empty();
    Components.Empty();
    if (IsValid(FrostRenderer))
        FrostRenderer->Clear();
    FrostRenderer = nullptr;
    SurfaceOwners.Empty();
    VisualCounts.Empty();
    ContactShades = 0;
    BoughEmitters = 0;
    History.Empty();
    for (auto &Pair : Endpoints)
        if (auto *Body = Pair.Value.Position.Get(); Body && Pair.Value.Moved.IsValid())
            Body->TransformUpdated.Remove(Pair.Value.Moved);
    Grid.Empty();
    Untracked = 0;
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
    const int32 Id = ++LastHandle;
    auto &Item = Endpoints.Add(Id);
    Item.Position = Position;
    Item.Group = Group;
    Item.Receiver = MoveTemp(Receiver);
    if (Position->IsRegistered())
        TrackPosition(Id, Item, Position);
    else
        ++Untracked; // Unregistered components do not broadcast TransformUpdated.
    return Id;
}

void UInteractionSubsystem::TrackPosition(int32 Handle, FEndpoint &Entry, USceneComponent *Body)
{
    Entry.Cell = GridCell(Body->GetComponentLocation());
    Grid.FindOrAdd(Entry.Cell).Add(Handle);
    Entry.Moved = Body->TransformUpdated.AddWeakLambda(
        this, [this, Handle](USceneComponent *Moved, EUpdateTransformFlags, ETeleportType) {
            MoveEndpoint(Handle, Moved);
        });
}

bool UInteractionSubsystem::RefreshPosition(int32 Handle)
{
    auto *Entry = Endpoints.Find(Handle);
    auto *Body = Entry ? Entry->Position.Get() : nullptr;
    if (!Body || Body->GetWorld() != GetWorld())
        return false;
    if (Body->IsRegistered())
    {
        if (Entry->Moved.IsValid())
            MoveEndpoint(Handle, Body);
        else
        {
            --Untracked;
            TrackPosition(Handle, *Entry, Body);
        }
    }
    else if (Entry->Moved.IsValid())
    {
        Body->TransformUpdated.Remove(Entry->Moved);
        Entry->Moved.Reset();
        RemoveFromCell(Entry->Cell, Handle);
        ++Untracked;
    }
    return true;
}

void UInteractionSubsystem::RemoveFromCell(FIntPoint Cell, int32 Handle)
{
    if (auto *Bucket = Grid.Find(Cell))
    {
        Bucket->RemoveSingleSwap(Handle, EAllowShrinking::No);
        if (Bucket->IsEmpty())
            Grid.Remove(Cell);
    }
}

void UInteractionSubsystem::MoveEndpoint(int32 Handle, const USceneComponent *Position)
{
    auto *Entry = Endpoints.Find(Handle);
    if (!Entry)
        return;
    const auto Next = GridCell(Position->GetComponentLocation());
    if (Next != Entry->Cell)
    {
        RemoveFromCell(Entry->Cell, Handle);
        Entry->Cell = Next;
        Grid.FindOrAdd(Next).Add(Handle);
    }
}

bool UInteractionSubsystem::GatherCandidates(FVector Start, FVector End, float Radius,
                                              TArray<FSetElementId, TInlineAllocator<64>> &Ids)
{
    if (Endpoints.Num() < 64 || Untracked || SpatialIndex.GetValueOnGameThread() <= 0)
        return false;
    const auto Lo = GridCell(Start.ComponentMin(End) - FVector(Radius));
    const auto Hi = GridCell(Start.ComponentMax(End) + FVector(Radius));
    const int64 Cells = (int64(Hi.X) - Lo.X + 1) * (int64(Hi.Y) - Lo.Y + 1);
    if (Cells > FMath::Min(4096, Endpoints.Num() / 4))
        return false;
    // World rebasing can bypass the per-component movement notification.
    if (GridOrigin != GetWorld()->OriginLocation)
    {
        GridOrigin = GetWorld()->OriginLocation;
        for (const auto &Pair : Endpoints)
            if (const auto *Body = Pair.Value.Position.Get())
                MoveEndpoint(Pair.Key, Body);
    }
    for (int32 X = Lo.X; X <= Hi.X; ++X)
        for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
            if (const auto *Bucket = Grid.Find(FIntPoint(X, Y)))
            {
                if (Ids.Num() + Bucket->Num() > Endpoints.Num() / 3)
                    return false;
                for (int32 Handle : *Bucket)
                    Ids.Add(Endpoints.FindId(Handle));
            }
    // Preserve the original iteration order, including holes reused after an unregister.
    // IDs live only until the next map mutation. No receiver runs while collecting this pulse.
    Ids.Sort([](FSetElementId A, FSetElementId B) { return A.AsInteger() < B.AsInteger(); });
    return true;
}

void UInteractionSubsystem::NearbyFractures(const FVector &Point, double Radius, const AActor *Ignore,
                                            TArray<UInteractionComponent *> &Out)
{
    Out.Reset();
    if (!GetWorld() || Point.ContainsNaN() || !FMath::IsFinite(Radius) || Radius <= 0.)
        return;
    // Keep just the closest sources. Ties retain the same endpoint order on both paths.
    TArray<double, TInlineAllocator<16>> Distances;
    auto Visit = [&](const auto &Pair) {
        auto *Body = Pair.Value.Position.Get();
        if (!Body || Body->GetOwner() == Ignore)
            return;
        const double D = FVector::DistSquaredXY(Point, Body->GetComponentLocation());
        if (D > FMath::Square(Radius) || (Distances.Num() == 16 && D >= Distances.Last()))
            return;
        auto *Slot = Components.Find(Pair.Key);
        auto *C = Slot ? Slot->Get() : nullptr;
        if (!C || !C->IsRegistered() || !IsValid(C->Fracture.Get()) || !IsValid(C->GetOwner()))
            return;
        if (Distances.Num() == 16)
        {
            Distances.Pop(EAllowShrinking::No);
            Out.Pop(EAllowShrinking::No);
        }
        int32 At = Distances.Num();
        while (At && Distances[At - 1] > D)
            --At;
        Distances.Insert(D, At);
        Out.Insert(C, At);
    };
    TArray<FSetElementId, TInlineAllocator<64>> Ids;
    if (GatherCandidates(Point, Point, Radius, Ids))
    {
        for (auto Id : Ids)
            Visit(Endpoints.Get(Id));
    }
    else
    {
        for (const auto &Pair : Endpoints)
            Visit(Pair);
    }
}

void UInteractionSubsystem::Unregister(int32 Handle)
{
    if (auto *Item = Endpoints.Find(Handle))
    {
        if (Item->Moved.IsValid())
        {
            if (auto *Body = Item->Position.Get())
                Body->TransformUpdated.Remove(Item->Moved);
            RemoveFromCell(Item->Cell, Handle);
        }
        else
            --Untracked;
        Endpoints.Remove(Handle);
    }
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
        const bool PointQuery = Start.Equals(End);
        auto Visit = [&](const auto &Pair) {
            ++SweepStats.Candidates;
            if (Pair.Key == Source || !(uint8(Pair.Value.Group) & uint8(Mask)))
                return;
            const auto *Body = Pair.Value.Position.Get();
            if (!Body)
                return;
            FVector Point = Body->GetComponentLocation();
            Point.Z = 0;
            const FVector Near = PointQuery ? Start : FMath::ClosestPointOnSegment(Point, Start, End);
            if (FVector::DistSquared(Point, Near) > FMath::Square(double(Radius)))
                return;
            ++SweepStats.Matches;
            Send(Source, Pair.Key, Tag, Strength, Direction.IsNearlyZero() ? Point - Near : Direction, Path, 0,
                 &Shape);
        };
        TArray<FSetElementId, TInlineAllocator<64>> Ids;
        if (GatherCandidates(Start, End, Radius, Ids))
        {
            ++SweepStats.Indexed;
            for (auto Id : Ids)
                Visit(Endpoints.Get(Id));
        }
        else
        {
            ++SweepStats.Linear;
            for (const auto &Pair : Endpoints)
                Visit(Pair);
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
    if (!RestingContacts.IsEmpty())
        FGroveContactShade::Maintain(*this);
    if (!Active.IsEmpty())
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(GIS_Active);
        TGuardValue<bool> Guard(bDispatching, true);
        // New actions enter next frame. Never retain a pointer into Active during a callback.
        for (int32 i = Active.Num() - 1; i >= 0; --i)
        {
            const auto Weak = Active[i];
            auto *C = Weak.Get();
            if (!C || !C->Advance(Dt))
            {
                Watching.Remove(Weak);
                Active.RemoveAtSwap(i, 1, EAllowShrinking::No);
            }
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
    bool AlreadyWatching = false;
    Watching.Add(C, &AlreadyWatching);
    if (!AlreadyWatching)
        Active.Add(C);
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
